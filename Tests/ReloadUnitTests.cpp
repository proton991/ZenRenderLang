#include "Profiles/HostProfiles.h"
#include "ZenRenderLang/Reload.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace
{
using namespace zen;
using namespace zen::rc;
using namespace zen::zrl;

bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
}

bool HasDiagnosticId(std::span<const Diagnostic> diagnostics, std::string_view id)
{
    bool found = false;
    for (const Diagnostic& diag : diagnostics)
    {
        if (diag.id == id)
        {
            found = true;
            break;
        }
    }
    return found;
}

bool WriteTextFile(const std::filesystem::path& path, std::string_view text)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    bool          ok = out.is_open();
    if (ok)
    {
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        ok = out.good();
    }
    return ok;
}

// Controlled SourceResolver that simulates a torn/concurrent write on the first read of a target file.
class TornWriteSourceResolver final : public SourceResolver
{
public:
    void SetFile(std::string_view path, std::string text)
    {
        m_memory.AddFile(path, std::move(text));
    }

    void ArmTornImport(std::string_view canonicalPath, std::string firstReadText, std::string secondReadText)
    {
        m_tornTarget     = m_memory.CanonicalizePath(canonicalPath);
        m_firstReadText  = std::move(firstReadText);
        m_secondReadText = std::move(secondReadText);
        m_tornReads.store(0u);
    }

    void DisarmTornImport()
    {
        m_tornTarget.clear();
        m_tornReads.store(0u);
    }

    std::string CanonicalizePath(std::string_view path) const override
    {
        return m_memory.CanonicalizePath(path);
    }

    SourceResolveResult ReadFile(std::string_view path, size_t maxBytes) const override
    {
        SourceResolveResult result = m_memory.ReadFile(path, maxBytes);
        if (result.status == SourceResolveStatus::eOk && !m_tornTarget.empty() && result.canonicalPath == m_tornTarget)
        {
            const uint32_t count = m_tornReads.fetch_add(1u);
            result.text          = (count == 0u) ? m_firstReadText : m_secondReadText;
        }
        return result;
    }

    SourceResolveResult ResolveImport(std::string_view             declaringFile,
                                      std::string_view             importPath,
                                      std::span<const std::string> importRoots,
                                      size_t                       maxBytes) const override
    {
        SourceResolveResult result = m_memory.ResolveImport(declaringFile, importPath, importRoots, maxBytes);
        if (result.status == SourceResolveStatus::eOk && !m_tornTarget.empty() && result.canonicalPath == m_tornTarget)
        {
            const uint32_t count = m_tornReads.fetch_add(1u);
            result.text          = (count == 0u) ? m_firstReadText : m_secondReadText;
        }
        return result;
    }

private:
    MemorySourceResolver          m_memory;
    std::string                   m_tornTarget;
    std::string                   m_firstReadText;
    std::string                   m_secondReadText;
    mutable std::atomic<uint32_t> m_tornReads{0u};
};

struct ReloadTestEnv
{
    RenderFeatureRegistry registry;
    CompileOptions        options;
};

ReloadTestEnv MakeComputeReloadEnv(uint64_t programRevision, uint64_t contractRevision, bool includeExtraBinding)
{
    ReloadTestEnv env;
    env.registry.RegisterHost<RHIResourcePtr<RHIBuffer>>("ReadbackBuffer");

    ProgramContract prog;
    prog.name = "TestKernel";
    prog.stages.SetFlag(RHIShaderStageFlagBits::eCompute);
    prog.dispatchDomain      = DispatchDomain::e1D;
    prog.workgroupSize       = {64u, 1u, 1u};
    prog.boundsChecked       = true;
    prog.elementCountBinding = "Count";
    prog.revision            = programRevision;

    ProgramBindingContract outBind;
    outBind.name            = "OutBuf";
    outBind.kind            = ProgramBindingKind::eStorageBuffer;
    outBind.readable        = false;
    outBind.writable        = true;
    outBind.elementByteSize = 4u;
    prog.bindings.push_back(std::move(outBind));

    ProgramBindingContract countBind;
    countBind.name            = "Count";
    countBind.kind            = ProgramBindingKind::eValue;
    countBind.readable        = true;
    countBind.writable        = false;
    countBind.valueByteSize   = 4u;
    countBind.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(countBind));

    if (includeExtraBinding)
    {
        ProgramBindingContract gainBind;
        gainBind.name            = "Gain";
        gainBind.kind            = ProgramBindingKind::eValue;
        gainBind.readable        = true;
        gainBind.writable        = false;
        gainBind.valueByteSize   = 4u;
        gainBind.valueScalarKind = ProgramValueScalarKind::eUInt32;
        prog.bindings.push_back(std::move(gainBind));
    }

    env.options.host.programs.push_back(std::move(prog));
    env.options.host.requireProgramContracts = true;
    env.options.host.contractRevision        = contractRevision;
    env.options.host.serviceIdentity         = "reload.unit.test";
    env.options.host.allowHistoryReuse       = true;
    return env;
}

std::string MakeHelperSource(std::string_view featureName, uint32_t countValue, bool bindGain)
{
    std::string src;
    src.append("feature ");
    src.append(featureName);
    src.append("\n{\n"
               "    input  readback: ReadbackBuffer;\n"
               "    output outData:  buffer;\n"
               "    setting count: uint32 = ");
    src.append(std::to_string(countValue));
    src.append(" range 1 .. 1024;\n"
               "    transient work: buffer { size: setting.count * 4; usage: [StorageBuffer, TransferSrcBuffer]; };\n"
               "    import dst = buffer(readback, contents: undefined);\n"
               "    version workWritten = next(work);\n"
               "    version dstWritten  = next(dst);\n"
               "    pass RunKernel: compute\n"
               "    {\n"
               "        program: \"TestKernel\";\n"
               "        bind storage_buffer(\"OutBuf\") = workWritten full_write;\n"
               "        bind value(\"Count\") = setting.count;\n");
    if (bindGain)
    {
        src.append("        bind value(\"Gain\") = 3;\n");
    }
    src.append("        dispatch(ceil_div(setting.count, 64), 1, 1) workgroup(64, 1, 1);\n"
               "    }\n"
               "    pass CopyOut: transfer\n"
               "    {\n"
               "        copy_buffer(workWritten -> dstWritten, src_offset: 0, dst_offset: 0, size: setting.count * 4);\n"
               "    }\n"
               "    output outData = dstWritten;\n"
               "}\n");
    return src;
}

std::string MakeRootSource(std::string_view importPath, std::string_view featureName)
{
    std::string src = "import \"";
    src.append(importPath);
    src.append("\";\n"
               "pipeline ReloadDemo\n"
               "{\n"
               "    input readback: ReadbackBuffer;\n"
               "    step Effect: ");
    src.append(featureName);
    src.append(" { readback = readback; }\n"
               "    result Effect.outData;\n"
               "}\n");
    return src;
}

bool TestOwnedSnapshotsAndPartialWrites()
{
    const std::filesystem::path tempDir  = std::filesystem::path(ZRL_TEST_TMP_DIR) / "m7_reload_snapshots";
    const std::filesystem::path rootFile = tempDir / "Main.zrl";
    const std::filesystem::path impFile  = tempDir / "Effects" / "Helper.zrl";
    std::error_code             ec;
    std::filesystem::remove_all(tempDir, ec);

    const ReloadTestEnv env      = MakeComputeReloadEnv(1u, 1u, false);
    const std::string   rootText = MakeRootSource("Effects/Helper.zrl", "HelperV1");
    const std::string   impText1 = MakeHelperSource("HelperV1", 64u, false);

    bool ok                      = Expect(WriteTextFile(rootFile, rootText) && WriteTextFile(impFile, impText1),
                                          "Wrote initial root and imported files to temp directory");

    // 1. Capture owned snapshot from disk, then DELETE files on disk and prove independent build still succeeds!
    const SourceSnapshot snap1 = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), env.options, true);
    ok                         = ok
                              && Expect(snap1.IsValid() && !snap1.HasUnstableWrite() && snap1.Files().size() == 2u,
                                        "Captured valid owned snapshot of root + imported file");

    std::filesystem::remove_all(tempDir, ec);
    ReloadCoordinator  coordinator;
    ReloadBuildRequest req1                             = coordinator.BeginRequest(snap1, env.registry, {}, env.options);
    ReloadCandidate    cand1                            = BuildReloadCandidate(req1);
    ok                                                  = ok
                                                       && Expect(cand1.compileResult.Succeeded() && cand1.compileResult.dependencyDigests.size() == 2u
                                                                     && cand1.compileResult.authoredFeatures.size() == 1u
                                                                     && cand1.compileResult.authoredFeatures[0] == "HelperV1",
                                                                 "Independent candidate build succeeds from owned snapshot after disk files are deleted");

    const ReloadSubmitResult sub1                       = coordinator.SubmitCandidate(std::move(cand1));
    ok                                                  = ok
                                                       && Expect(sub1.status == ReloadSubmitStatus::eQueuedForInstall && sub1.revision == 1u,
                                                                 "Submitted rev 1 for frame-boundary install");

    uint32_t                               installCount = 0u;
    const ReloadCoordinator::ApplyCallback acceptApply =
        [&installCount](const RenderPipeline& pipeline, std::span<const NameID>, std::string&, RenderDiagnostic&) -> bool {
        ++installCount;
        return !pipeline.steps.empty();
    };
    const ReloadInstallResult inst1 = coordinator.InstallWithCustomApplier(acceptApply);
    ok                              = ok
                                   && Expect(inst1.status == ReloadInstallStatus::eInstalled && inst1.installedRevision == 1u
                                                 && coordinator.ActiveRevision() == 1u && installCount == 1u,
                                             "Installed rev 1 at frame boundary");

    // 2. Rewrite identical files -> HasInputsChanged must be false; editing imported file makes it true.
    ok =
        ok && Expect(WriteTextFile(rootFile, rootText) && WriteTextFile(impFile, impText1), "Restored identical files on disk");
    const SourceSnapshot snapSame = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), env.options, true);
    ok                            = ok
                                 && Expect(!coordinator.HasInputsChanged(snapSame, env.registry, {}, env.options),
                                           "Unchanged root + import reports HasInputsChanged == false");

    // 3. Partial (truncated) write to imported file on disk -> fails cleanly, retains active rev 1 graph & registry.
    ok                               = ok
                                    && Expect(WriteTextFile(impFile, "feature HelperV1 { input readback: ReadbackBuffer; pass Broken: "),
                                              "Wrote truncated partial imported file");
    const SourceSnapshot snapPartial = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), env.options, true);
    ok                               = ok
                                    && Expect(snapPartial.IsValid() && coordinator.HasInputsChanged(snapPartial, env.registry, {}, env.options),
                                              "Partial write changes snapshot hash and triggers reload check");
    ReloadBuildRequest       req2    = coordinator.BeginRequest(snapPartial, env.registry, {}, env.options);
    ReloadCandidate          cand2   = BuildReloadCandidate(req2);
    const ReloadSubmitResult sub2    = coordinator.SubmitCandidate(std::move(cand2));
    ok                               = ok
                                    && Expect(sub2.status == ReloadSubmitStatus::eCompileFailed && !sub2.diagnostics.empty()
                                                  && coordinator.ActiveRevision() == 1u && !coordinator.HasPendingCandidate()
                                                  && coordinator.CopyActivePipeline().registry.Find(NameID("HelperV1")) != nullptr,
                                              "Partial write fails compilation and retains active rev 1 pipeline and authored registry");

    // 4. Concurrent torn write detected by verifyStableRead -> emits ZRL0015 and fails closed.
    TornWriteSourceResolver tornResolver;
    tornResolver.SetFile("main.zrl", rootText);
    tornResolver.SetFile("Effects/Helper.zrl", impText1);
    tornResolver.ArmTornImport("Effects/Helper.zrl", "feature HelperV1 { input", impText1);

    CompileOptions tornOpts        = env.options;
    tornOpts.resolver              = &tornResolver;
    const SourceSnapshot snapTorn  = SourceSnapshot::CaptureFromFile("main.zrl", tornOpts, true);
    ok                             = ok
                                  && Expect(!snapTorn.IsValid() && snapTorn.HasUnstableWrite() && snapTorn.UnstableFilePath() == "Effects/Helper.zrl",
                                            "verifyStableRead detects concurrent torn write on imported file");
    ReloadBuildRequest       req3  = coordinator.BeginRequest(snapTorn, env.registry, {}, tornOpts);
    ReloadCandidate          cand3 = BuildReloadCandidate(req3);
    const ReloadSubmitResult sub3  = coordinator.SubmitCandidate(std::move(cand3));
    ok                             = ok
                                  && Expect(sub3.status == ReloadSubmitStatus::eCompileFailed && HasDiagnosticId(sub3.diagnostics, "ZRL0015")
                                                && coordinator.ActiveRevision() == 1u,
                                            "Torn write emits ZRL0015 and retains active rev 1");

    // Once torn write finishes (stable), recovery succeeds.
    tornResolver.DisarmTornImport();
    tornResolver.SetFile("Effects/Helper.zrl", MakeHelperSource("HelperV1", 128u, false));
    const SourceSnapshot snapRecovered = SourceSnapshot::CaptureFromFile("main.zrl", tornOpts, true);
    ok                                 = ok
                                      && Expect(snapRecovered.IsValid() && !snapRecovered.HasUnstableWrite(),
                                                "Next stable snapshot succeeds after torn write finishes");
    ReloadBuildRequest        req4     = coordinator.BeginRequest(snapRecovered, env.registry, {}, tornOpts);
    ReloadCandidate           cand4    = BuildReloadCandidate(req4);
    const ReloadSubmitResult  sub4     = coordinator.SubmitCandidate(std::move(cand4));
    const ReloadInstallResult inst4    = coordinator.InstallWithCustomApplier(acceptApply);
    ok                                 = ok
                                      && Expect(sub4.status == ReloadSubmitStatus::eQueuedForInstall && inst4.status == ReloadInstallStatus::eInstalled
                                                    && coordinator.ActiveRevision() == 4u,
                                                "Recovered stable revision installs cleanly");

    std::filesystem::remove_all(tempDir, ec);
    return ok;
}

bool TestStaleDiscardAfterNewerFailureAndConcurrency()
{
    const ReloadTestEnv env = MakeComputeReloadEnv(1u, 1u, false);
    ReloadCoordinator   coordinator;

    const std::string rootText = MakeRootSource("Effects/Helper.zrl", "HelperV1");
    const SourceInput impV1{"Effects/Helper.zrl", MakeHelperSource("HelperV1", 64u, false)};
    const SourceInput impV2{"Effects/Helper.zrl", MakeHelperSource("HelperV1", 96u, false)};
    const SourceInput impBroken{"Effects/Helper.zrl", "feature HelperV1 { syntax error !!!"};
    const SourceInput impV4{"Effects/Helper.zrl", MakeHelperSource("HelperV1", 160u, false)};
    const SourceInput impV5{"Effects/Helper.zrl", MakeHelperSource("HelperV1", 192u, false)};

    const ReloadCoordinator::ApplyCallback acceptApply = [](const RenderPipeline&, std::span<const NameID>, std::string&,
                                                            RenderDiagnostic&) -> bool {
        return true;
    };

    // Install rev 1 as initial active pipeline.
    const SourceSnapshot      s1   = SourceSnapshot::CreateFromMemory({"Main.zrl", rootText}, {&impV1, 1u});
    const ReloadBuildRequest  r1   = coordinator.BeginRequest(s1, env.registry, {}, env.options);
    ReloadCandidate           c1   = BuildReloadCandidate(r1);
    const ReloadSubmitResult  sub1 = coordinator.SubmitCandidate(std::move(c1));
    const ReloadInstallResult i1   = coordinator.InstallWithCustomApplier(acceptApply);
    bool ok = Expect(sub1.status == ReloadSubmitStatus::eQueuedForInstall && i1.status == ReloadInstallStatus::eInstalled
                         && coordinator.ActiveRevision() == 1u,
                     "Installed initial rev 1");

    // Multithreaded race: rev 2 (valid, slow) starts BEFORE rev 3 (broken, fast).
    // Rev 3 completes and FAILS first; rev 2 completes and SUCCEEDS later -> rev 2 MUST be discarded as stale!
    const SourceSnapshot     s2 = SourceSnapshot::CreateFromMemory({"Main.zrl", rootText}, {&impV2, 1u});
    const ReloadBuildRequest r2 = coordinator.BeginRequest(s2, env.registry, {}, env.options);
    const SourceSnapshot     s3 = SourceSnapshot::CreateFromMemory({"Main.zrl", rootText}, {&impBroken, 1u});
    const ReloadBuildRequest r3 = coordinator.BeginRequest(s3, env.registry, {}, env.options);

    std::promise<void> rev2Built;
    std::promise<void> allowRev2Submit;
    std::future<void>  allowRev2Future = allowRev2Submit.get_future();
    ReloadSubmitResult sub2Result;

    std::thread workerRev2([&coordinator, &r2, &rev2Built, &allowRev2Future, &sub2Result]() {
        ReloadCandidate built = BuildReloadCandidate(r2);
        rev2Built.set_value();
        allowRev2Future.wait();
        sub2Result = coordinator.SubmitCandidate(std::move(built));
    });

    // Wait until rev 2 has finished compiling validly on its worker thread, then run rev 3 (failing) and submit first.
    rev2Built.get_future().wait();
    ReloadCandidate          c3   = BuildReloadCandidate(r3);
    const ReloadSubmitResult sub3 = coordinator.SubmitCandidate(std::move(c3));

    // Now let stale valid rev 2 submit.
    allowRev2Submit.set_value();
    workerRev2.join();

    const ReloadInstallResult afterStale = coordinator.InstallWithCustomApplier(acceptApply);
    ok                                   = ok
                                        && Expect(sub3.status == ReloadSubmitStatus::eCompileFailed && coordinator.LastFailedRevision() == 3u,
                                                  "Newer rev 3 fails compilation as expected")
                                        && Expect(sub2Result.status == ReloadSubmitStatus::eDiscardedStale,
                                                  "Stale valid rev 2 is DISCARDED even after newer rev 3 failed")
                                        && Expect(afterStale.status == ReloadInstallStatus::eNoPendingCandidate && coordinator.ActiveRevision() == 1u,
                                                  "Frame boundary has no pending candidate and active rev 1 remains intact");

    // Concurrent valid builds: rev 4 (slow) and rev 5 (fast); rev 5 submits first, rev 4 arrives late and is discarded.
    const SourceSnapshot     s4 = SourceSnapshot::CreateFromMemory({"Main.zrl", rootText}, {&impV4, 1u});
    const ReloadBuildRequest r4 = coordinator.BeginRequest(s4, env.registry, {}, env.options);
    const SourceSnapshot     s5 = SourceSnapshot::CreateFromMemory({"Main.zrl", rootText}, {&impV5, 1u});
    const ReloadBuildRequest r5 = coordinator.BeginRequest(s5, env.registry, {}, env.options);

    std::promise<void> allowRev4Submit;
    std::future<void>  allowRev4Future = allowRev4Submit.get_future();
    ReloadSubmitResult sub4Result;

    std::thread workerRev4([&coordinator, &r4, &allowRev4Future, &sub4Result]() {
        ReloadCandidate built = BuildReloadCandidate(r4);
        allowRev4Future.wait();
        sub4Result = coordinator.SubmitCandidate(std::move(built));
    });

    ReloadCandidate          c5   = BuildReloadCandidate(r5);
    const ReloadSubmitResult sub5 = coordinator.SubmitCandidate(std::move(c5));

    allowRev4Submit.set_value();
    workerRev4.join();

    const ReloadInstallResult i5 = coordinator.InstallWithCustomApplier(acceptApply);
    ok                           = ok
                                && Expect(sub5.status == ReloadSubmitStatus::eQueuedForInstall
                                              && sub4Result.status == ReloadSubmitStatus::eDiscardedStale,
                                          "Newest valid rev 5 queues while slower older rev 4 is discarded")
                                && Expect(i5.status == ReloadInstallStatus::eInstalled && i5.installedRevision == 5u
                                              && coordinator.ActiveRevision() == 5u,
                                          "Safe frame boundary installs only newest valid rev 5");

    return ok;
}

bool TestHostAndShaderContractsAndConfigureFailure()
{
    const ReloadTestEnv envV1 = MakeComputeReloadEnv(1u, 1u, false);
    const ReloadTestEnv envV2 = MakeComputeReloadEnv(2u, 2u, true);

    const std::string rootV1  = MakeRootSource("Effects/Helper.zrl", "HelperV1");
    const SourceInput impV1{"Effects/Helper.zrl", MakeHelperSource("HelperV1", 64u, false)};
    const SourceInput impV2{"Effects/Helper.zrl", MakeHelperSource("HelperV1", 64u, true)};

    const SourceSnapshot snapV1 = SourceSnapshot::CreateFromMemory({"Main.zrl", rootV1}, {&impV1, 1u});
    const SourceSnapshot snapV2 = SourceSnapshot::CreateFromMemory({"Main.zrl", rootV1}, {&impV2, 1u});

    const ReloadFingerprint fp1 = ComputeReloadFingerprint(snapV1, envV1.registry, {}, envV1.options);
    const ReloadFingerprint fp2 = ComputeReloadFingerprint(snapV1, envV2.registry, {}, envV2.options);
    bool                    ok  = Expect(fp1.hostContractHash != fp2.hostContractHash && fp1 != fp2,
                                         "Changing shader ProgramContract revision/bindings changes ReloadFingerprint");

    // Also verify changing only ProgramContract::revision (same bindings) changes hostContractHash.
    const ReloadTestEnv envRevBump = MakeComputeReloadEnv(99u, 1u, false);
    ok                             = ok
                                  && Expect(ComputeHostContractHash(envV1.options.host) != ComputeHostContractHash(envRevBump.options.host),
                                            "Bumping ProgramContract::revision alone changes ComputeHostContractHash");

    // Verify capabilities change triggers fingerprint change.
    const NameID            capA("AsyncFeature");
    const ReloadFingerprint fpCap = ComputeReloadFingerprint(snapV1, envV1.registry, {&capA, 1u}, envV1.options);
    ok                            = ok
                                 && Expect(fp1.capabilitiesHash != fpCap.capabilitiesHash, "Changing availableCapabilities changes ReloadFingerprint");

    ReloadCoordinator                      coordinator;
    const ReloadCoordinator::ApplyCallback acceptApply = [](const RenderPipeline&, std::span<const NameID>, std::string&,
                                                            RenderDiagnostic&) -> bool {
        return true;
    };

    // Install rev 1 under contract v1.
    const ReloadBuildRequest  r1 = coordinator.BeginRequest(snapV1, envV1.registry, {}, envV1.options);
    const ReloadSubmitResult  s1 = coordinator.SubmitCandidate(BuildReloadCandidate(r1));
    const ReloadInstallResult i1 = coordinator.InstallWithCustomApplier(acceptApply);
    ok                           = ok
                                && Expect(s1.status == ReloadSubmitStatus::eQueuedForInstall && i1.status == ReloadInstallStatus::eInstalled
                                              && coordinator.ActiveRevision() == 1u,
                                          "Installed rev 1 under contract v1");

    // Start rev 2 under contract v1, then host notifies contract switched to v2 BEFORE rev 2 completes!
    const ReloadBuildRequest r2 = coordinator.BeginRequest(snapV1, envV1.registry, {}, envV1.options);
    ReloadCandidate          c2 = BuildReloadCandidate(r2);
    coordinator.NotifyHostContractChanged(envV2.options.host);
    const ReloadSubmitResult s2 = coordinator.SubmitCandidate(std::move(c2));
    ok                          = ok
                               && Expect(s2.status == ReloadSubmitStatus::eDiscardedContractMismatch && !coordinator.HasPendingCandidate()
                                             && coordinator.ActiveRevision() == 1u,
                                         "Candidate built against stale shader/host contract is discarded on NotifyHostContractChanged");

    // Old ZRL compiled against new contract v2 (missing Gain binding) fails cleanly; active rev 1 retained.
    const ReloadBuildRequest r3 = coordinator.BeginRequest(snapV1, envV2.registry, {}, envV2.options);
    const ReloadSubmitResult s3 = coordinator.SubmitCandidate(BuildReloadCandidate(r3));
    ok                          = ok
                               && Expect(s3.status == ReloadSubmitStatus::eCompileFailed && !s3.diagnostics.empty()
                                             && coordinator.ActiveRevision() == 1u,
                                         "Old source missing new shader binding fails cleanly under contract v2");

    // Updated ZRL compiles validly under contract v2, then simulate Renderer::Configure failure at boundary.
    const ReloadBuildRequest               r4          = coordinator.BeginRequest(snapV2, envV2.registry, {}, envV2.options);
    const ReloadSubmitResult               s4          = coordinator.SubmitCandidate(BuildReloadCandidate(r4));
    const ReloadCoordinator::ApplyCallback rejectApply = [](const RenderPipeline&, std::span<const NameID>, std::string& outErr,
                                                            RenderDiagnostic& outDiag) -> bool {
        outErr          = "Simulated Renderer::Configure failure";
        outDiag.message = "Simulated runtime capability failure";
        return false;
    };
    const ReloadInstallResult i4Fail = coordinator.InstallWithCustomApplier(rejectApply);
    ok                               = ok
                                    && Expect(s4.status == ReloadSubmitStatus::eQueuedForInstall && i4Fail.status == ReloadInstallStatus::eConfigureFailed
                                                  && i4Fail.errorMessage == "Simulated Renderer::Configure failure" && coordinator.ActiveRevision() == 1u
                                                  && coordinator.LastFailedRevision() == 4u
                                                  && coordinator.CopyActivePipeline().registry.Find(NameID("HelperV1")) != nullptr,
                                              "Configure failure at boundary retains active rev 1 graph and registry");

    // Next valid request (rev 5) under contract v2 installs cleanly.
    const ReloadBuildRequest  r5 = coordinator.BeginRequest(snapV2, envV2.registry, {}, envV2.options);
    const ReloadSubmitResult  s5 = coordinator.SubmitCandidate(BuildReloadCandidate(r5));
    const ReloadInstallResult i5 = coordinator.InstallWithCustomApplier(acceptApply);
    ok                           = ok
                                && Expect(s5.status == ReloadSubmitStatus::eQueuedForInstall && i5.status == ReloadInstallStatus::eInstalled
                                              && coordinator.ActiveRevision() == 5u
                                              && coordinator.ActiveFingerprint().hostContractHash == ComputeHostContractHash(envV2.options.host),
                                          "Valid candidate under new shader contract v2 installs cleanly");

    return ok;
}

bool TestCoordinatorIdentityDuplicatesSyntaxOnlyLimitsAndReentrancy()
{
    const ReloadTestEnv env   = MakeComputeReloadEnv(1u, 1u, false);
    const std::string   rootA = MakeRootSource("Effects/Helper.zrl", "HelperA");
    const std::string   rootB = MakeRootSource("Effects/Helper.zrl", "HelperB");
    const SourceInput   impA{"Effects/Helper.zrl", MakeHelperSource("HelperA", 64u, false)};
    const SourceInput   impB{"Effects/Helper.zrl", MakeHelperSource("HelperB", 96u, false)};
    const SourceInput   impBad{"Effects/Helper.zrl", "feature HelperA { syntax broken"};

    const SourceSnapshot snapA   = SourceSnapshot::CreateFromMemory({"Main.zrl", rootA}, {&impA, 1u});
    const SourceSnapshot snapB   = SourceSnapshot::CreateFromMemory({"Main.zrl", rootB}, {&impB, 1u});
    const SourceSnapshot snapBad = SourceSnapshot::CreateFromMemory({"Main.zrl", rootA}, {&impBad, 1u});

    // 1. Cross-coordinator rev 1 collision under identical host MUST be rejected without poisoning state.
    ReloadCoordinator        coordA;
    ReloadCoordinator        coordB;
    const ReloadBuildRequest reqA1    = coordA.BeginRequest(snapA, env.registry, {}, env.options);
    const ReloadBuildRequest reqB1    = coordB.BeginRequest(snapB, env.registry, {}, env.options);
    ReloadCandidate          candB1   = BuildReloadCandidate(reqB1);

    const ReloadSubmitResult crossSub = coordA.SubmitCandidate(std::move(candB1));
    bool ok = Expect(coordA.CoordinatorId() != coordB.CoordinatorId()
                         && crossSub.status == ReloadSubmitStatus::eRejectedInvalidRequest && !coordA.HasPendingCandidate()
                         && coordA.LatestCompletedRevision() == 0u,
                     "Foreign coordinator rev 1 candidate rejected without queuing or poisoning state");

    // 2. Empty coordinator with no issued request rejects future revision without poisoning LatestCompletedRevision.
    ReloadCoordinator coordEmpty;
    ReloadCandidate   forgedFuture    = BuildReloadCandidate(reqA1);
    forgedFuture.coordinatorId        = coordEmpty.CoordinatorId();
    forgedFuture.revision             = 5u;
    const ReloadSubmitResult emptySub = coordEmpty.SubmitCandidate(std::move(forgedFuture));
    ok                                = ok
                                     && Expect(emptySub.status == ReloadSubmitStatus::eRejectedInvalidRequest && coordEmpty.LatestCompletedRevision() == 0u
                                                   && !coordEmpty.HasPendingCandidate(),
                                               "Coordinator with no requests rejects future revision with zero state poisoning");

    // 3. Mismatched fingerprint on exact issued (coordinatorId, rev) rejected without settling request.
    ReloadCandidate tamperedFp         = BuildReloadCandidate(reqA1);
    tamperedFp.fingerprint.sourceHash ^= 0x1234ull;
    const ReloadSubmitResult fpSub     = coordA.SubmitCandidate(std::move(tamperedFp));
    ok                                 = ok
                                      && Expect(fpSub.status == ReloadSubmitStatus::eRejectedInvalidRequest && coordA.LatestCompletedRevision() == 0u
                                                    && !coordA.HasPendingCandidate(),
                                                "Candidate with mismatched fingerprint rejected without settling rev 1");

    // Now deliver genuine rev 1 twice: first queues, duplicate rejected without altering pending.
    const ReloadSubmitResult realSub1 = coordA.SubmitCandidate(BuildReloadCandidate(reqA1));
    const ReloadSubmitResult dupSub1  = coordA.SubmitCandidate(BuildReloadCandidate(reqA1));
    ok                                = ok
                                     && Expect(realSub1.status == ReloadSubmitStatus::eQueuedForInstall
                                                   && dupSub1.status == ReloadSubmitStatus::eRejectedDuplicate && coordA.HasPendingCandidate(),
                                               "Genuine rev 1 queues and duplicate delivery is rejected");

    // 4. Reentrancy during InstallWithCustomApplier is rejected cleanly (BeginRequest, Notify, Install, Submit).
    bool                                   reentrantChecksOk = false;
    const ReloadCoordinator::ApplyCallback reentrantApply = [&coordA, &snapB, &env, &reqA1,
                                                             &reentrantChecksOk](const RenderPipeline&, std::span<const NameID>,
                                                                                 std::string&, RenderDiagnostic&) -> bool {
        const ReloadBuildRequest  reReq    = coordA.BeginRequest(snapB, env.registry, {}, env.options);
        const bool                reNotify = coordA.NotifyHostContractChanged(env.options.host);
        const ReloadInstallResult reInst   = coordA.InstallWithCustomApplier({});
        const ReloadSubmitResult  reSubmit = coordA.SubmitCandidate(BuildReloadCandidate(reqA1));
        reentrantChecksOk = !reReq.IsValid() && !reNotify && reInst.status == ReloadInstallStatus::eReentrantCallRejected
                         && reSubmit.status == ReloadSubmitStatus::eRejectedDuplicate;
        return true;
    };
    const ReloadInstallResult inst1 = coordA.InstallWithCustomApplier(reentrantApply);
    ok                              = ok
                                   && Expect(inst1.status == ReloadInstallStatus::eInstalled && reentrantChecksOk && coordA.ActiveRevision() == 1u
                                                 && coordA.LatestRequestedRevision() == 1u,
                                             "Reentrant BeginRequest/Notify/Install/Submit during apply rejected safely");

    // Duplicate delivery after install also rejected.
    const ReloadSubmitResult postInstallDup = coordA.SubmitCandidate(BuildReloadCandidate(reqA1));
    ok                                      = ok
                                           && Expect(postInstallDup.status == ReloadSubmitStatus::eRejectedDuplicate, "Duplicate delivery after install rejected");

    // Duplicate delivery after failure also rejected without changing active/failed state.
    const ReloadBuildRequest reqBad = coordA.BeginRequest(snapBad, env.registry, {}, env.options);
    const ReloadSubmitResult fail1  = coordA.SubmitCandidate(BuildReloadCandidate(reqBad));
    const ReloadSubmitResult fail2  = coordA.SubmitCandidate(BuildReloadCandidate(reqBad));
    ok                              = ok
                                   && Expect(fail1.status == ReloadSubmitStatus::eCompileFailed && fail2.status == ReloadSubmitStatus::eRejectedDuplicate
                                                 && coordA.ActiveRevision() == 1u,
                                             "Duplicate delivery after failure rejected");

    // 5. syntaxOnly=true MUST never publish an empty candidate (both in BuildReloadCandidate and SubmitCandidate).
    CompileOptions syntaxOpts           = env.options;
    syntaxOpts.syntaxOnly               = true;
    const ReloadBuildRequest reqSyntax  = coordA.BeginRequest(snapA, env.registry, {}, syntaxOpts);
    ReloadCandidate          candSyntax = BuildReloadCandidate(reqSyntax);
    ok                                  = ok
                                       && Expect(!candSyntax.compileResult.Succeeded() && HasDiagnosticId(candSyntax.compileResult.diagnostics, "ZRL0016"),
                                                 "BuildReloadCandidate rejects syntaxOnly=true with ZRL0016");

    // Even a forged succeeded syntaxOnly CompileResult MUST be rejected by SubmitCandidate.
    ReloadCandidate forgedSyntax;
    forgedSyntax.coordinatorId            = reqSyntax.coordinatorId;
    forgedSyntax.revision                 = reqSyntax.revision;
    forgedSyntax.fingerprint              = reqSyntax.fingerprint;
    forgedSyntax.compileResult.status     = CompileStatus::eSuccess;
    forgedSyntax.compileResult.syntaxOnly = true;
    const ReloadSubmitResult syntaxSub    = coordA.SubmitCandidate(std::move(forgedSyntax));
    ok                                    = ok
                                         && Expect(syntaxSub.status == ReloadSubmitStatus::eCompileFailed && HasDiagnosticId(syntaxSub.diagnostics, "ZRL0016")
                                                       && !coordA.HasPendingCandidate(),
                                                   "SubmitCandidate refuses to queue a syntax-only CompileResult");

    // 6. HasInputsChanged MUST detect changes to options.limits (e.g. maxResourcesPerFeature = 0).
    const ReloadBuildRequest reqNorm              = coordA.BeginRequest(snapA, env.registry, {}, env.options);
    ok                                            = ok
                                                 && Expect(reqNorm.IsValid() && !coordA.HasInputsChanged(snapA, env.registry, {}, env.options),
                                                           "HasInputsChanged false when limits match");
    CompileOptions tightenedLimits                = env.options;
    tightenedLimits.limits.maxResourcesPerFeature = 0u;
    ok                                            = ok
                                                 && Expect(coordA.HasInputsChanged(snapA, env.registry, {}, tightenedLimits)
                                                               && ComputeCompileLimitsHash(env.options.limits) != ComputeCompileLimitsHash(tightenedLimits.limits),
                                                           "HasInputsChanged detects CompileLimits changes (maxResourcesPerFeature=0)");

    return ok;
}

bool TestSnapshotBoundsConflictsAndPinnedImportRoots()
{
    const ReloadTestEnv env      = MakeComputeReloadEnv(1u, 1u, false);
    const std::string   rootText = MakeRootSource("Effects/Helper.zrl", "HelperV1");
    const std::string   impText  = MakeHelperSource("HelperV1", 64u, false);

    MemorySourceResolver mem;
    mem.AddFile("Main.zrl", rootText);
    mem.AddFile("Effects/Helper.zrl", impText);

    // 1. CaptureFromInput with maxTotalBytes=1 MUST reject oversized root with ZRL0003 (no unsigned underflow, 0 files copied).
    CompileOptions tinyTotalOpts          = env.options;
    tinyTotalOpts.resolver                = &mem;
    tinyTotalOpts.limits.maxTotalBytes    = 1u;
    const SourceSnapshot     snapTinyRoot = SourceSnapshot::CaptureFromInput({"Main.zrl", rootText}, tinyTotalOpts, false);
    ReloadCoordinator        coord;
    const ReloadBuildRequest reqTinyRoot  = coord.BeginRequest(snapTinyRoot, env.registry, {}, tinyTotalOpts);
    const ReloadCandidate    candTinyRoot = BuildReloadCandidate(reqTinyRoot);
    bool                     ok =
        Expect(!snapTinyRoot.IsValid() && snapTinyRoot.ErrorKind() == SourceSnapshotErrorKind::eTotalBytesExceeded
                   && snapTinyRoot.Files().empty(),
               "CaptureFromInput with maxTotalBytes=1 rejects oversized root without underflow or copying")
        && Expect(!candTinyRoot.compileResult.Succeeded() && HasDiagnosticId(candTinyRoot.compileResult.diagnostics, "ZRL0003"),
                  "Oversized root snapshot emits ZRL0003 budget diagnostic");

    // 2. Root fits maxTotalBytes, import exceeds remaining total -> ZRL0003 (never eNotFound!).
    CompileOptions tightImportTotalOpts       = env.options;
    tightImportTotalOpts.resolver             = &mem;
    tightImportTotalOpts.limits.maxTotalBytes = rootText.size() + 10u;
    const SourceSnapshot snapTightImp = SourceSnapshot::CaptureFromInput({"Main.zrl", rootText}, tightImportTotalOpts, false);
    const ReloadBuildRequest reqTightImp  = coord.BeginRequest(snapTightImp, env.registry, {}, tightImportTotalOpts);
    const ReloadCandidate    candTightImp = BuildReloadCandidate(reqTightImp);
    ok                                    = ok
                                         && Expect(!snapTightImp.IsValid() && snapTightImp.ErrorKind() == SourceSnapshotErrorKind::eTotalBytesExceeded
                                                       && snapTightImp.Files().size() == 1u && !candTightImp.compileResult.Succeeded()
                                                       && HasDiagnosticId(candTightImp.compileResult.diagnostics, "ZRL0003"),
                                                   "Import exceeding remaining maxTotalBytes emits ZRL0003 rather than eNotFound");

    // 3. maxImportedFiles=0 -> ZRL0005 budget diagnostic (never eNotFound!).
    CompileOptions zeroImportsOpts          = env.options;
    zeroImportsOpts.resolver                = &mem;
    zeroImportsOpts.limits.maxImportedFiles = 0u;
    const SourceSnapshot     snapZeroImp    = SourceSnapshot::CaptureFromInput({"Main.zrl", rootText}, zeroImportsOpts, false);
    const ReloadBuildRequest reqZeroImp     = coord.BeginRequest(snapZeroImp, env.registry, {}, zeroImportsOpts);
    const ReloadCandidate    candZeroImp    = BuildReloadCandidate(reqZeroImp);
    ok                                      = ok
                                           && Expect(!snapZeroImp.IsValid() && snapZeroImp.ErrorKind() == SourceSnapshotErrorKind::eImportedFilesExceeded
                                                         && !candZeroImp.compileResult.Succeeded()
                                                         && HasDiagnosticId(candZeroImp.compileResult.diagnostics, "ZRL0005"),
                                                     "maxImportedFiles=0 emits ZRL0005 budget diagnostic");

    // 4. maxNestingDepth=0 -> ZRL0008 budget diagnostic.
    CompileOptions zeroDepthOpts           = env.options;
    zeroDepthOpts.resolver                 = &mem;
    zeroDepthOpts.limits.maxNestingDepth   = 0u;
    const SourceSnapshot     snapZeroDepth = SourceSnapshot::CaptureFromInput({"Main.zrl", rootText}, zeroDepthOpts, false);
    const ReloadBuildRequest reqZeroDepth  = coord.BeginRequest(snapZeroDepth, env.registry, {}, zeroDepthOpts);
    const ReloadCandidate    candZeroDepth = BuildReloadCandidate(reqZeroDepth);
    ok                                     = ok
                                          && Expect(!snapZeroDepth.IsValid() && snapZeroDepth.ErrorKind() == SourceSnapshotErrorKind::eNestingDepthExceeded
                                                        && !candZeroDepth.compileResult.Succeeded()
                                                        && HasDiagnosticId(candZeroDepth.compileResult.diagnostics, "ZRL0008"),
                                                    "maxNestingDepth=0 emits ZRL0008 budget diagnostic");

    // 5. CreateFromMemory drops unreachable extra imports and detects conflicting canonical files.
    const SourceInput importsWithUnreachable[2]{
        {"Effects/Helper.zrl", impText},
        {"Effects/UnreachableHuge.zrl", std::string(4096u, ' ')},
    };
    const SourceSnapshot snapMemBounded =
        SourceSnapshot::CreateFromMemory({"Main.zrl", rootText}, {importsWithUnreachable, 2u});
    ok = ok
      && Expect(snapMemBounded.IsValid() && snapMemBounded.Files().size() == 2u,
                "CreateFromMemory retains only root and reachable imports (ignores unreachable extra files)");

    const SourceInput conflictingImports[2]{
        {"Effects/Helper.zrl", impText},
        {"Effects/./Helper.zrl", MakeHelperSource("HelperV1", 128u, false)},
    };
    const SourceSnapshot     snapConflict = SourceSnapshot::CreateFromMemory({"Main.zrl", rootText}, {conflictingImports, 2u});
    const ReloadBuildRequest reqConflict  = coord.BeginRequest(snapConflict, env.registry, {}, env.options);
    const ReloadCandidate    candConflict = BuildReloadCandidate(reqConflict);
    ok                                    = ok
                                         && Expect(!snapConflict.IsValid() && snapConflict.ErrorKind() == SourceSnapshotErrorKind::eConflictingCanonicalPath
                                                       && !candConflict.compileResult.Succeeded()
                                                       && HasDiagnosticId(candConflict.compileResult.diagnostics, "ZRL0017"),
                                                   "CreateFromMemory detects conflicting contents for the same canonical path with ZRL0017");

    // 6. Changing importRoots between snapshot capture and BuildReloadCandidate fails explicitly with ZRL0018.
    const std::string    rootDirA = "dirA";
    const SourceSnapshot snapPinned =
        SourceSnapshot::CreateFromMemory({"Main.zrl", rootText}, {importsWithUnreachable, 1u}, {&rootDirA, 1u});
    CompileOptions driftedOpts = env.options;
    driftedOpts.importRoots.push_back("dirB");
    const ReloadBuildRequest reqDrift  = coord.BeginRequest(snapPinned, env.registry, {}, driftedOpts);
    const ReloadCandidate    candDrift = BuildReloadCandidate(reqDrift);
    ok                                 = ok
                                      && Expect(!candDrift.compileResult.Succeeded() && HasDiagnosticId(candDrift.compileResult.diagnostics, "ZRL0018"),
                                                "Drifting importRoots between snapshot capture and compilation fails explicitly with ZRL0018");

    return ok;
}
} // namespace

int main()
{
    bool ok = TestOwnedSnapshotsAndPartialWrites();
    ok      = ok && TestStaleDiscardAfterNewerFailureAndConcurrency();
    ok      = ok && TestHostAndShaderContractsAndConfigureFailure();
    ok      = ok && TestCoordinatorIdentityDuplicatesSyntaxOnlyLimitsAndReentrancy();
    ok      = ok && TestSnapshotBoundsConflictsAndPinnedImportRoots();
    if (!ok)
    {
        std::fprintf(stderr, "Reload unit tests failed.\n");
    }
    return ok ? 0 : 1;
}
