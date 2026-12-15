#include <ZenRenderLang/Compiler.h>
#include <ZenRenderLang/Reload.h>
#include <ZenRender/RDG/RDGDebugSnapshot.h>
#include <ZenRender/Renderer/Renderer.h>
#include <ZenRHI/RHICommandListExecutor.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace
{
using namespace zen;
using namespace zen::rc;
using namespace zen::zrl;

constexpr uint32_t kElementCount = 64u;
constexpr uint32_t kSeedBase     = 100u;
constexpr uint32_t kSentinelWord = 0xBAD0F00Du;

// Consumer-owned custom host type registered under stable ID "ConsumerSeed".
struct ConsumerSeed
{
    uint32_t                  base{kSeedBase};
    uint32_t                  stride{1u};
    RHIResourcePtr<RHIBuffer> stagingBuffer;
};

// Consumer-owned native RenderFeature registered under "ConsumerSeedBuffer".
class ConsumerSeedFeature final : public RenderFeature
{
public:
    static RenderFeatureType Type()
    {
        RenderFeatureType type;
        type.name = NameID("ConsumerSeedBuffer");
        type.inputs.push_back(RenderPort::Host<ConsumerSeed>(NameID("seed")));
        type.outputs.push_back(RenderPort::Buffer(NameID("values")));
        type.create = [](std::span<const RenderParameter>) -> UniquePtr<RenderFeature> {
            return MakeUnique<ConsumerSeedFeature>();
        };
        return type;
    }

    bool Build(RenderBuild& build) override
    {
        bool                ok     = false;
        const ConsumerSeed* seed   = build.Input<ConsumerSeed>(NameID("seed"));
        RDGResourceManager* resMgr = build.Graph().GetResourceManager();
        if (seed != nullptr && seed->stagingBuffer && resMgr != nullptr)
        {
            const RDGBuffer imported = resMgr->ImportHostWrittenBuffer(seed->stagingBuffer.Get());
            if (imported)
            {
                ok = build.Output(NameID("values"), imported);
            }
        }
        return ok;
    }
};

struct ConsumerArgs
{
    bool             cpuOnly{false};
    RHIExecutionMode mode{RHIExecutionMode::eThreaded};
    bool             asyncOn{true};
};

bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
}

const char* AsyncStatusName(AsyncComputeStatus status)
{
    const char* name = "unknown";
    switch (status)
    {
        case AsyncComputeStatus::eAvailable: name = "available"; break;
        case AsyncComputeStatus::eDisabled: name = "disabled"; break;
        case AsyncComputeStatus::eComputeUnavailable: name = "compute_unavailable"; break;
        case AsyncComputeStatus::eSharedGraphicsQueue: name = "shared_graphics_queue"; break;
        case AsyncComputeStatus::eDependenciesUnavailable: name = "dependencies_unavailable"; break;
    }
    return name;
}

const char* ValidationModeName(RHIValidationMode mode)
{
    const char* name = "off";
    switch (mode)
    {
        case RHIValidationMode::eOff: name = "off"; break;
        case RHIValidationMode::eRequested: name = "requested"; break;
        case RHIValidationMode::eRequired: name = "required"; break;
    }
    return name;
}

bool ParseArgs(int argc, char** argv, ConsumerArgs& out)
{
    bool ok = true;
    out     = ConsumerArgs{};
    for (int i = 1; ok && i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--cpu-only")
        {
            out.cpuOnly = true;
        }
        else if (arg == "--inline")
        {
            out.mode = RHIExecutionMode::eInline;
        }
        else if (arg == "--threaded")
        {
            out.mode = RHIExecutionMode::eThreaded;
        }
        else if (arg == "--async" && i + 1 < argc)
        {
            ++i;
            const std::string_view val(argv[i]);
            if (val == "on")
            {
                out.asyncOn = true;
            }
            else if (val == "off")
            {
                out.asyncOn = false;
            }
            else
            {
                ok = false;
            }
        }
        else
        {
            ok = false;
        }
    }
    return ok;
}

bool ReadTextFile(const std::filesystem::path& path, std::string& outText)
{
    bool          ok = false;
    std::ifstream in(path, std::ios::binary);
    outText.clear();
    if (in.is_open())
    {
        std::ostringstream oss;
        oss << in.rdbuf();
        outText = oss.str();
        ok      = true;
    }
    return ok;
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

bool CopyInstalledZrlToWorkDir(const std::filesystem::path& workDir,
                               std::filesystem::path&       outRootFile,
                               std::filesystem::path&       outImportFile)
{
    std::error_code ec;
    std::filesystem::remove_all(workDir, ec);
    std::filesystem::create_directories(workDir / "Effects", ec);

    const std::filesystem::path srcRoot(std::string(CONSUMER_ZRL_DIR) + "/MainPipeline.zrl");
    const std::filesystem::path srcImp(std::string(CONSUMER_ZRL_DIR) + "/Effects/TransformEffect.zrl");
    outRootFile   = workDir / "MainPipeline.zrl";
    outImportFile = workDir / "Effects" / "TransformEffect.zrl";

    std::string rootText;
    std::string impText;
    return ReadTextFile(srcRoot, rootText) && ReadTextFile(srcImp, impText) && WriteTextFile(outRootFile, rootText)
        && WriteTextFile(outImportFile, impText);
}

bool BuildConsumerRegistry(RenderFeatureRegistry& outRegistry)
{
    return outRegistry.RegisterHost<ConsumerSeed>(NameID("ConsumerSeed"))
        && outRegistry.RegisterHost<RHIResourcePtr<RHIBuffer>>(NameID("ConsumerReadback"))
        && outRegistry.Register(ConsumerSeedFeature::Type());
}

ProgramContract MakeOfflineTransformContract(bool version2)
{
    ProgramContract prog;
    prog.name = "ConsumerTransform";
    prog.stages.SetFlag(RHIShaderStageFlagBits::eCompute);
    prog.dispatchDomain      = DispatchDomain::e1D;
    prog.workgroupSize       = {64u, 1u, 1u};
    prog.boundsChecked       = true;
    prog.elementCountBinding = "Params";
    prog.revision            = version2 ? 2u : 1u;

    ProgramBindingContract inBind;
    inBind.name            = "InputValues";
    inBind.kind            = ProgramBindingKind::eStorageBuffer;
    inBind.readable        = true;
    inBind.writable        = false;
    inBind.elementByteSize = 4u;
    prog.bindings.push_back(std::move(inBind));

    ProgramBindingContract outBind;
    outBind.name            = "OutputValues";
    outBind.kind            = ProgramBindingKind::eStorageBuffer;
    outBind.readable        = false;
    outBind.writable        = true;
    outBind.elementByteSize = 4u;
    prog.bindings.push_back(std::move(outBind));

    ProgramBindingContract countBind;
    countBind.name            = "Params";
    countBind.kind            = ProgramBindingKind::eValue;
    countBind.readable        = true;
    countBind.writable        = false;
    countBind.valueByteSize   = 4u;
    countBind.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(countBind));

    ProgramBindingContract offsetBind;
    offsetBind.name            = "OffsetParams";
    offsetBind.kind            = ProgramBindingKind::eValue;
    offsetBind.readable        = true;
    offsetBind.writable        = false;
    offsetBind.valueByteSize   = 4u;
    offsetBind.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(offsetBind));

    if (version2)
    {
        ProgramBindingContract scaleBind;
        scaleBind.name            = "ScaleParams";
        scaleBind.kind            = ProgramBindingKind::eValue;
        scaleBind.readable        = true;
        scaleBind.writable        = false;
        scaleBind.valueByteSize   = 4u;
        scaleBind.valueScalarKind = ProgramValueScalarKind::eUInt32;
        prog.bindings.push_back(std::move(scaleBind));
    }

    return prog;
}

std::string MakeTransformEffectSource(uint32_t addOffset, bool includeScaleBinding, uint32_t multiplier)
{
    std::string src = "feature TransformAndReadback\n"
                      "{\n"
                      "    input  source:   buffer;\n"
                      "    input  readback: ConsumerReadback;\n"
                      "    input  count:    uint32;\n"
                      "    output outData:  buffer;\n\n"
                      "    setting addOffset: uint32 = ";
    src.append(std::to_string(addOffset));
    src.append(" range 0 .. 10000;\n\n"
               "    transient transformed: buffer\n"
               "    {\n"
               "        size:  count * 4;\n"
               "        usage: [StorageBuffer, TransferSrcBuffer];\n"
               "    };\n\n"
               "    import dst = buffer(readback, contents: undefined);\n\n"
               "    version transformedWritten = next(transformed);\n"
               "    version dstWritten         = next(dst);\n\n"
               "    pass RunTransform: compute\n"
               "    {\n"
               "        program: \"ConsumerTransform\";\n"
               "        bind storage_buffer(\"InputValues\")  = source;\n"
               "        bind storage_buffer(\"OutputValues\") = transformedWritten full_write;\n"
               "        bind value(\"Params\")                = count;\n"
               "        bind value(\"OffsetParams\")          = setting.addOffset;\n");
    if (includeScaleBinding)
    {
        src.append("        bind value(\"ScaleParams\")           = ");
        src.append(std::to_string(multiplier));
        src.append(";\n");
    }
    src.append("        dispatch(ceil_div(count, 64), 1, 1) workgroup(64, 1, 1);\n"
               "    }\n\n"
               "    pass CopyReadback: transfer\n"
               "    {\n"
               "        copy_buffer(transformedWritten -> dstWritten,\n"
               "                    src_offset: 0,\n"
               "                    dst_offset: 0,\n"
               "                    size:       count * 4);\n"
               "    }\n\n"
               "    output outData = dstWritten;\n"
               "}\n");
    return src;
}

RHIResourcePtr<RHIShader> LoadComputeShader(RHICommandListExecutor& executor, const std::string& spvPath, std::string_view name)
{
    RHIResourcePtr<RHIShader> shader;
    std::ifstream             input(spvPath, std::ios::binary | std::ios::ate);
    const std::streamoff      size = input ? static_cast<std::streamoff>(input.tellg()) : 0;
    if (size > 0 && size <= 1024 * 1024 && (size % static_cast<std::streamoff>(sizeof(uint32_t))) == 0)
    {
        HeapVector<uint8_t> bytes(static_cast<size_t>(size));
        input.seekg(0);
        if (input.read(reinterpret_cast<char*>(bytes.data()), size))
        {
            RHIShaderCreateInfo info{};
            info.name  = std::string(name);
            info.spirv = MakeRefCountPtr<RHIShaderGroupSPIRV>();
            info.spirv->AppendStageSPIRV(RHIShaderStage::eCompute, {bytes.data(), bytes.size()});
            info.stageFlags.SetFlag(RHIShaderStageFlagBits::eCompute);
            shader = RHIResourcePtr<RHIShader>::Adopt(executor.CreateShader(info));
        }
    }
    return shader;
}

bool RenderAndVerify(RHICommandListExecutor&    executor,
                     RDGContext&                context,
                     Renderer&                  renderer,
                     uint64_t                   frameNumber,
                     ConsumerSeed&              seed,
                     RHIResourcePtr<RHIBuffer>& readback,
                     uint32_t                   expectedMultiplier,
                     uint32_t                   expectedOffset,
                     const char*                label)
{
    bool ok      = false;

    uint8_t* ptr = readback->Map();
    if (ptr != nullptr)
    {
        for (uint32_t i = 0u; i < kElementCount; ++i)
        {
            std::memcpy(ptr + static_cast<size_t>(i) * sizeof(uint32_t), &kSentinelWord, sizeof(uint32_t));
        }
        readback->Unmap();
    }

    uint32_t                countVal = kElementCount;
    HeapVector<RenderInput> inputs;
    inputs.push_back(RenderInput::Bind(NameID("seed"), seed));
    inputs.push_back(RenderInput::Bind(NameID("readback"), readback));
    inputs.push_back(RenderInput::Bind(NameID("count"), countVal));

    RDGDebugSnapshot capture;
    context.SetFrameNumber(frameNumber);
    executor.BeginFrame();
    const RDGSubmission submitted =
        renderer.Render(1u, std::span<const RenderInput>(inputs.data(), inputs.size()), nullptr, {.capture = &capture});
    executor.EndFrame();

    if (submitted.IsSubmitted() && context.WaitForCompletion(submitted))
    {
        const uint8_t* mapped = readback->Map();
        if (mapped != nullptr)
        {
            ok                 = true;
            uint32_t firstRead = 0u;
            uint32_t lastRead  = 0u;
            for (uint32_t i = 0u; i < kElementCount; ++i)
            {
                uint32_t got = 0u;
                std::memcpy(&got, mapped + static_cast<size_t>(i) * sizeof(uint32_t), sizeof(uint32_t));
                const uint32_t expected = (kSeedBase + i) * expectedMultiplier + expectedOffset;
                if (i == 0u)
                {
                    firstRead = got;
                }
                if (i + 1u == kElementCount)
                {
                    lastRead = got;
                }
                if (got != expected)
                {
                    std::fprintf(stderr, "[%s] Readback mismatch at %u: got %u, expected %u\n", label, i, got, expected);
                    ok = false;
                    break;
                }
            }
            readback->Unmap();
            std::printf("[%s] frame=%llu passes=%zu first=%u last=%u expectedFirst=%u expectedLast=%u\n", label,
                        static_cast<unsigned long long>(frameNumber), capture.passes.size(), firstRead, lastRead,
                        kSeedBase * expectedMultiplier + expectedOffset,
                        (kSeedBase + kElementCount - 1u) * expectedMultiplier + expectedOffset);
        }
    }
    else
    {
        std::fprintf(stderr, "[%s] Render failed: %s\n", label, renderer.GetError().c_str());
    }

    return ok;
}

bool RunCpuOnlySequence()
{
    const std::filesystem::path workDir = std::filesystem::path(CONSUMER_WORK_DIR) / "cpu";
    std::filesystem::path       rootFile;
    std::filesystem::path       impFile;
    RenderFeatureRegistry       registry;
    bool ok = Expect(CopyInstalledZrlToWorkDir(workDir, rootFile, impFile), "Copied installed ZRL files to CPU work dir")
           && Expect(BuildConsumerRegistry(registry), "Registered consumer host types and native feature");

    CompileOptions optsV1;
    optsV1.host.programs.push_back(MakeOfflineTransformContract(false));
    optsV1.host.requireProgramContracts = true;
    optsV1.host.contractRevision        = 1u;

    CompileOptions optsV2;
    optsV2.host.programs.push_back(MakeOfflineTransformContract(true));
    optsV2.host.requireProgramContracts = true;
    optsV2.host.contractRevision        = 2u;

    ReloadCoordinator                      coordinator;
    const ReloadCoordinator::ApplyCallback acceptApply = [](const RenderPipeline&, std::span<const NameID>, std::string&,
                                                            RenderDiagnostic&) -> bool {
        return true;
    };

    // 1. Initial valid compile & install from installed ZRL + import.
    if (ok)
    {
        const SourceSnapshot      s1  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
        const ReloadBuildRequest  r1  = coordinator.BeginRequest(s1, registry, {}, optsV1);
        const ReloadSubmitResult  sb1 = coordinator.SubmitCandidate(BuildReloadCandidate(r1));
        const ReloadInstallResult i1  = coordinator.InstallWithCustomApplier(acceptApply);
        ok                            = ok
                                     && Expect(s1.IsValid() && sb1.status == ReloadSubmitStatus::eQueuedForInstall
                                                   && i1.status == ReloadInstallStatus::eInstalled && coordinator.ActiveRevision() == 1u,
                                               "CPU initial compile and install of installed ZRL + import succeeded");
    }

    // 2. Broken import retains active rev 1.
    if (ok)
    {
        ok = ok && Expect(WriteTextFile(impFile, "feature TransformAndReadback { input broken:"), "Wrote broken imported file");
        const SourceSnapshot     s2  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
        const ReloadBuildRequest r2  = coordinator.BeginRequest(s2, registry, {}, optsV1);
        const ReloadSubmitResult sb2 = coordinator.SubmitCandidate(BuildReloadCandidate(r2));
        ok                           = ok
                                    && Expect(sb2.status == ReloadSubmitStatus::eCompileFailed && !sb2.diagnostics.empty()
                                                  && coordinator.ActiveRevision() == 1u,
                                              "CPU broken import fails cleanly and retains rev 1");
    }

    // 3. Stale valid rev 3 discarded even after newer broken rev 4 fails.
    if (ok)
    {
        ok = ok && Expect(WriteTextFile(impFile, MakeTransformEffectSource(20u, false, 1u)), "Wrote valid rev 3 import");
        const SourceSnapshot     s3 = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
        const ReloadBuildRequest r3 = coordinator.BeginRequest(s3, registry, {}, optsV1);

        ok = ok && Expect(WriteTextFile(impFile, "feature TransformAndReadback { syntax error"), "Wrote broken rev 4 import");
        const SourceSnapshot     s4  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
        const ReloadBuildRequest r4  = coordinator.BeginRequest(s4, registry, {}, optsV1);

        ReloadCandidate          c3  = BuildReloadCandidate(r3);
        const ReloadSubmitResult sb4 = coordinator.SubmitCandidate(BuildReloadCandidate(r4));
        const ReloadSubmitResult sb3 = coordinator.SubmitCandidate(std::move(c3));
        ok                           = ok
                                    && Expect(sb4.status == ReloadSubmitStatus::eCompileFailed && sb3.status == ReloadSubmitStatus::eDiscardedStale
                                                  && !coordinator.HasPendingCandidate() && coordinator.ActiveRevision() == 1u,
                                              "CPU stale valid rev 3 discarded after newer broken rev 4 failed");
    }

    // 4. Recovery & changed shader program contract.
    if (ok)
    {
        ok = ok && Expect(WriteTextFile(impFile, MakeTransformEffectSource(50u, false, 1u)), "Recovered imported file");
        const SourceSnapshot      s5  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
        const ReloadBuildRequest  r5  = coordinator.BeginRequest(s5, registry, {}, optsV1);
        const ReloadSubmitResult  sb5 = coordinator.SubmitCandidate(BuildReloadCandidate(r5));
        const ReloadInstallResult i5  = coordinator.InstallWithCustomApplier(acceptApply);
        ok                            = ok
                                     && Expect(sb5.status == ReloadSubmitStatus::eQueuedForInstall && i5.status == ReloadInstallStatus::eInstalled
                                                   && coordinator.ActiveRevision() == 5u,
                                               "CPU recovered imported file installs rev 5");

        // Program contract changes to v2: old source fails, updated source succeeds.
        ok = ok && Expect(coordinator.NotifyHostContractChanged(optsV2.host), "CPU notified host contract changed to v2");
        const ReloadBuildRequest r6  = coordinator.BeginRequest(s5, registry, {}, optsV2);
        const ReloadSubmitResult sb6 = coordinator.SubmitCandidate(BuildReloadCandidate(r6));
        ok                           = ok
                                    && Expect(sb6.status == ReloadSubmitStatus::eCompileFailed && coordinator.ActiveRevision() == 5u,
                                              "CPU old source fails under changed program contract v2");

        ok = ok && Expect(WriteTextFile(impFile, MakeTransformEffectSource(50u, true, 3u)), "Updated source for contract v2");
        const SourceSnapshot      s7  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV2, true);
        const ReloadBuildRequest  r7  = coordinator.BeginRequest(s7, registry, {}, optsV2);
        const ReloadSubmitResult  sb7 = coordinator.SubmitCandidate(BuildReloadCandidate(r7));
        const ReloadInstallResult i7  = coordinator.InstallWithCustomApplier(acceptApply);
        ok                            = ok
                                     && Expect(sb7.status == ReloadSubmitStatus::eQueuedForInstall && i7.status == ReloadInstallStatus::eInstalled
                                                   && coordinator.ActiveRevision() == 7u,
                                               "CPU updated source installs cleanly under changed program contract v2");
    }

    std::error_code ec;
    std::filesystem::remove_all(workDir, ec);
    return ok;
}

bool RunGpuReloadSequence(RHIExecutionMode mode, bool asyncOn)
{
    bool ok = false;

    const std::filesystem::path workDir =
        std::filesystem::path(CONSUMER_WORK_DIR) / (mode == RHIExecutionMode::eInline ? "gpu_inline" : "gpu_threaded");
    std::filesystem::path rootFile;
    std::filesystem::path impFile;
    RenderFeatureRegistry registry;

    RHIDeviceDesc deviceDesc;
    deviceDesc.SetValidationMode(RHIValidationMode::eRequired);
    RHIResult<DynamicRHI*> backend = CreateRHIChecked(deviceDesc);
    if (!backend)
    {
        const RHIError& err = backend.GetError();
        std::fprintf(stderr, "FAILED: CreateRHIChecked (validation=required) failed at %s (%lld)\n",
                     err.operation != nullptr ? err.operation : "unknown", static_cast<long long>(err.nativeCode));
    }
    else
    {
        DynamicRHI*            rhi = backend.GetValue();
        RHICommandListExecutor executor(rhi, mode);
        const bool             wantThreaded   = mode == RHIExecutionMode::eThreaded;
        const bool             actualThreaded = executor.GetRuntime().thread.IsThreaded();
        RDGContextOptions      ctxOpts;
        ctxOpts.asyncCompute = asyncOn;
        RDGContext context(executor, ctxOpts);

        const RHIGPUInfo&        gpuInfo          = executor.QueryGPUInfo();
        const AsyncComputeStatus asyncStatus      = context.GetAsyncComputeStatus();
        const RHIValidationMode  actualValidation = rhi->GetDeviceDesc().ValidationMode();
        std::printf("[InstalledConsumer] backend=%.*s device=%s vendor=0x%04x deviceId=0x%04x api=0x%x driver=0x%x "
                    "validationRequested=%s validationActual=%s requestedMode=%s actualMode=%s "
                    "requestedAsync=%s actualAsync=%s\n",
                    static_cast<int>(executor.GetName().size()), executor.GetName().data(), gpuInfo.deviceName.data(),
                    gpuInfo.vendorID, gpuInfo.deviceID, gpuInfo.apiVersion, gpuInfo.driverVersionRaw,
                    ValidationModeName(deviceDesc.ValidationMode()), ValidationModeName(actualValidation),
                    wantThreaded ? "threaded" : "inline", actualThreaded ? "threaded" : "inline", asyncOn ? "on" : "off",
                    AsyncStatusName(asyncStatus));

        const std::string         shaderDir(CONSUMER_SHADER_DIR);
        RHIResourcePtr<RHIShader> shaderV1 =
            LoadComputeShader(executor, shaderDir + "/ConsumerTransformV1.comp.spv", "ConsumerTransform");
        RHIResourcePtr<RHIShader> shaderV2 =
            LoadComputeShader(executor, shaderDir + "/ConsumerTransformV2.comp.spv", "ConsumerTransform");

        ok = Expect(actualThreaded == wantThreaded, "Actual executor thread mode matches requested mode")
          && Expect(actualValidation == RHIValidationMode::eRequired, "Required Vulkan validation mode is active")
          && Expect(context.IsValid() && static_cast<bool>(shaderV1) && static_cast<bool>(shaderV2),
                    "Initialized Vulkan RDGContext and loaded consumer V1 & V2 shaders")
          && Expect(CopyInstalledZrlToWorkDir(workDir, rootFile, impFile), "Copied installed ZRL files to GPU work dir")
          && Expect(BuildConsumerRegistry(registry), "Registered consumer host types and native feature");

        // Prepare host-owned seed buffer (values 100..163) and CPU-readback destination buffer.
        const uint64_t      bufBytes = static_cast<uint64_t>(kElementCount) * sizeof(uint32_t);
        RHIBufferCreateInfo seedDesc{};
        seedDesc.allocateType = RHIBufferAllocateType::eCPUWriteGPURead;
        seedDesc.size         = bufBytes;
        seedDesc.usageFlags.SetFlags(RHIBufferUsageFlagBits::eStorageBuffer, RHIBufferUsageFlagBits::eTransferSrcBuffer);

        RHIBufferCreateInfo rbDesc{};
        rbDesc.allocateType = RHIBufferAllocateType::eCPURead;
        rbDesc.size         = bufBytes;
        rbDesc.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);

        ConsumerSeed seed;
        seed.stagingBuffer                 = RHIResourcePtr<RHIBuffer>::Adopt(executor.CreateBuffer(seedDesc));
        RHIResourcePtr<RHIBuffer> readback = RHIResourcePtr<RHIBuffer>::Adopt(executor.CreateBuffer(rbDesc));

        ok                                 = ok
                                          && Expect(static_cast<bool>(seed.stagingBuffer) && static_cast<bool>(readback),
                                                    "Created consumer seed and readback buffers");
        if (ok)
        {
            uint8_t* ptr = seed.stagingBuffer->Map();
            ok           = Expect(ptr != nullptr, "Mapped seed staging buffer");
            if (ok)
            {
                for (uint32_t i = 0u; i < kElementCount; ++i)
                {
                    const uint32_t value = kSeedBase + i;
                    std::memcpy(ptr + static_cast<size_t>(i) * sizeof(uint32_t), &value, sizeof(uint32_t));
                }
                seed.stagingBuffer->Unmap();
            }
        }

        // Build reflected shader contracts for V1 and V2 while keeping both shaders alive through retirement.
        ProgramConstraints constraintsV1;
        constraintsV1.dispatchDomain      = DispatchDomain::e1D;
        constraintsV1.boundsChecked       = true;
        constraintsV1.elementCountBinding = "Params";
        constraintsV1.revision            = 1u;
        constraintsV1.bindings.push_back({"InputValues", ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
        constraintsV1.bindings.push_back({"OutputValues", ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
        constraintsV1.bindings.push_back({"Params", ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});
        constraintsV1.bindings.push_back({"OffsetParams", ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        ProgramConstraints constraintsV2 = constraintsV1;
        constraintsV2.revision           = 2u;
        constraintsV2.bindings.push_back({"ScaleParams", ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        ProgramContract contractV1;
        ProgramContract contractV2;
        ok = ok
          && Expect(ExtractProgramContractFromShader("ConsumerTransform", *shaderV1, constraintsV1, contractV1)
                        && ExtractProgramContractFromShader("ConsumerTransform", *shaderV2, constraintsV2, contractV2),
                    "Reflected consumer V1 and V2 ProgramContracts from installed SDK API");

        if (ok)
        {
            RHIShader* rawV1 = shaderV1.Get();
            RHIShader* rawV2 = shaderV2.Get();

            CompileOptions optsV1;
            optsV1.host.deviceLimits            = DeviceLimits::FromGPUInfo(gpuInfo);
            optsV1.host.requireProgramContracts = true;
            optsV1.host.contractRevision        = 1u;
            optsV1.host.queryGpuInfo            = [&gpuInfo]() -> const RHIGPUInfo* {
                return &gpuInfo;
            };
            optsV1.host.resolveShader = [rawV1](NameID name) -> RHIShader* {
                return name == NameID("ConsumerTransform") ? rawV1 : nullptr;
            };
            optsV1.host.programs.push_back(contractV1);

            CompileOptions optsV2;
            optsV2.host.deviceLimits            = DeviceLimits::FromGPUInfo(gpuInfo);
            optsV2.host.requireProgramContracts = true;
            optsV2.host.contractRevision        = 2u;
            optsV2.host.queryGpuInfo            = [&gpuInfo]() -> const RHIGPUInfo* {
                return &gpuInfo;
            };
            optsV2.host.resolveShader = [rawV2](NameID name) -> RHIShader* {
                return name == NameID("ConsumerTransform") ? rawV2 : nullptr;
            };
            optsV2.host.programs.push_back(contractV2);

            Renderer          renderer(context);
            ReloadCoordinator coordinator;
            uint64_t          frame = 1u;

            // Step 1: Initial compile from installed ZRL + import -> install rev 1 -> render & verify (100+i)+7.
            const SourceSnapshot      s1  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
            const ReloadBuildRequest  r1  = coordinator.BeginRequest(s1, registry, {}, optsV1);
            const ReloadSubmitResult  sb1 = coordinator.SubmitCandidate(BuildReloadCandidate(r1));
            const ReloadInstallResult i1  = coordinator.InstallAtFrameBoundary(renderer);
            ok                            = ok
                                         && Expect(sb1.status == ReloadSubmitStatus::eQueuedForInstall && i1.status == ReloadInstallStatus::eInstalled
                                                       && renderer.AddView(1u),
                                                   "Step 1: Installed initial rev 1 on Renderer")
                                         && Expect(RenderAndVerify(executor, context, renderer, frame++, seed, readback, 1u, 7u, "Rev1_Initial"),
                                                   "Step 1: GPU readback matches (100 + i) + 7");

            // Step 2: Break imported file (partial write) -> compile fails, rev 1 stays active & renders (100+i)+7.
            if (ok)
            {
                ok                            = ok
                                             && Expect(WriteTextFile(impFile, "feature TransformAndReadback { input source: buffer; pass Broken: "),
                                                       "Step 2: Wrote broken partial imported file");
                const SourceSnapshot      s2  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
                const ReloadBuildRequest  r2  = coordinator.BeginRequest(s2, registry, {}, optsV1);
                const ReloadSubmitResult  sb2 = coordinator.SubmitCandidate(BuildReloadCandidate(r2));
                const ReloadInstallResult i2  = coordinator.InstallAtFrameBoundary(renderer);
                ok                            = ok
                                             && Expect(sb2.status == ReloadSubmitStatus::eCompileFailed && !sb2.diagnostics.empty()
                                                           && i2.status == ReloadInstallStatus::eNoPendingCandidate && coordinator.ActiveRevision() == 1u,
                                                       "Step 2: Broken import fails cleanly and retains active rev 1")
                                             && Expect(RenderAndVerify(executor, context, renderer, frame++, seed, readback, 1u, 7u,
                                                                       "Rev1_AfterBrokenImport"),
                                                       "Step 2: GPU readback still matches rev 1 after broken import");
            }

            // Step 3: Stale valid rev 3 on worker thread discarded even after newer broken rev 4 fails!
            if (ok)
            {
                ok                          = ok
                                           && Expect(WriteTextFile(impFile, MakeTransformEffectSource(20u, false, 1u)),
                                                     "Step 3: Wrote valid rev 3 import");
                const SourceSnapshot     s3 = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
                const ReloadBuildRequest r3 = coordinator.BeginRequest(s3, registry, {}, optsV1);

                ok                          = ok
                                           && Expect(WriteTextFile(impFile, "feature TransformAndReadback { broken_rev4"),
                                                     "Step 3: Wrote broken rev 4 import");
                const SourceSnapshot     s4 = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
                const ReloadBuildRequest r4 = coordinator.BeginRequest(s4, registry, {}, optsV1);

                std::promise<void> rev3Compiled;
                std::promise<void> releaseRev3;
                std::future<void>  releaseRev3Future = releaseRev3.get_future();
                ReloadSubmitResult sb3;

                std::thread worker([&coordinator, &r3, &rev3Compiled, &releaseRev3Future, &sb3]() {
                    ReloadCandidate built = BuildReloadCandidate(r3);
                    rev3Compiled.set_value();
                    releaseRev3Future.wait();
                    sb3 = coordinator.SubmitCandidate(std::move(built));
                });

                rev3Compiled.get_future().wait();
                const ReloadSubmitResult sb4 = coordinator.SubmitCandidate(BuildReloadCandidate(r4));
                releaseRev3.set_value();
                worker.join();

                const ReloadInstallResult afterStale = coordinator.InstallAtFrameBoundary(renderer);
                ok                                   = ok
                                                    && Expect(sb4.status == ReloadSubmitStatus::eCompileFailed
                                                                  && sb3.status == ReloadSubmitStatus::eDiscardedStale
                                                                  && afterStale.status == ReloadInstallStatus::eNoPendingCandidate
                                                                  && coordinator.ActiveRevision() == 1u,
                                                              "Step 3: Stale valid rev 3 discarded after newer broken rev 4 failed")
                                                    && Expect(RenderAndVerify(executor, context, renderer, frame++, seed, readback, 1u, 7u,
                                                                              "Rev1_AfterStaleDiscard"),
                                                              "Step 3: GPU readback still matches rev 1 after stale discard");
            }

            // Step 4: Recover imported file (addOffset = 50) -> install rev 5 -> GPU readback matches (100+i)+50.
            if (ok)
            {
                ok                            = ok
                                             && Expect(WriteTextFile(impFile, MakeTransformEffectSource(50u, false, 1u)),
                                                       "Step 4: Recovered imported file with addOffset = 50");
                const SourceSnapshot      s5  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV1, true);
                const ReloadBuildRequest  r5  = coordinator.BeginRequest(s5, registry, {}, optsV1);
                const ReloadSubmitResult  sb5 = coordinator.SubmitCandidate(BuildReloadCandidate(r5));
                const ReloadInstallResult i5  = coordinator.InstallAtFrameBoundary(renderer);
                ok                            = ok
                                             && Expect(sb5.status == ReloadSubmitStatus::eQueuedForInstall && i5.status == ReloadInstallStatus::eInstalled
                                                           && coordinator.ActiveRevision() == 5u,
                                                       "Step 4: Installed recovered rev 5 at frame boundary")
                                             && Expect(RenderAndVerify(executor, context, renderer, frame++, seed, readback, 1u, 50u, "Rev5_Recovered"),
                                                       "Step 4: GPU readback matches recovered (100 + i) + 50");
            }

            // Step 5: Change shader program contract to V2 (requires ScaleParams) -> old source fails & retains rev 5;
            //         updated source compiles & installs rev 7 -> GPU readback matches (100+i)*3 + 50.
            if (ok)
            {
                const SourceSnapshot sOld = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV2, true);
                ok = ok && Expect(coordinator.NotifyHostContractChanged(optsV2.host), "Step 5a: Notified host contract V2");
                const ReloadBuildRequest r6   = coordinator.BeginRequest(sOld, registry, {}, optsV2);
                const ReloadSubmitResult sb6  = coordinator.SubmitCandidate(BuildReloadCandidate(r6));
                ok                            = ok
                                             && Expect(sb6.status == ReloadSubmitStatus::eCompileFailed && coordinator.ActiveRevision() == 5u,
                                                       "Step 5a: Old source missing ScaleParams fails under changed program contract V2")
                                             && Expect(RenderAndVerify(executor, context, renderer, frame++, seed, readback, 1u, 50u,
                                                                       "Rev5_RetainedAcrossContractFail"),
                                                       "Step 5a: Active rev 5 renders cleanly after contract mismatch failure");

                ok                            = ok
                                             && Expect(WriteTextFile(impFile, MakeTransformEffectSource(50u, true, 3u)),
                                                       "Step 5b: Updated imported effect to bind ScaleParams = 3");
                const SourceSnapshot      s7  = SourceSnapshot::CaptureFromFile(rootFile.generic_string(), optsV2, true);
                const ReloadBuildRequest  r7  = coordinator.BeginRequest(s7, registry, {}, optsV2);
                const ReloadSubmitResult  sb7 = coordinator.SubmitCandidate(BuildReloadCandidate(r7));
                const ReloadInstallResult i7  = coordinator.InstallAtFrameBoundary(renderer);
                ok                            = ok
                                             && Expect(sb7.status == ReloadSubmitStatus::eQueuedForInstall && i7.status == ReloadInstallStatus::eInstalled
                                                           && coordinator.ActiveRevision() == 7u,
                                                       "Step 5b: Installed rev 7 under changed program contract V2")
                                             && Expect(RenderAndVerify(executor, context, renderer, frame++, seed, readback, 3u, 50u, "Rev7_ContractV2"),
                                                       "Step 5b: GPU readback matches (100 + i) * 3 + 50");
            }

            renderer.Poll(true);
        }

        executor.WaitDeviceIdle();
    }

    std::error_code ec;
    std::filesystem::remove_all(workDir, ec);
    return ok;
}
} // namespace

int main(int argc, char** argv)
{
    int          exitCode = 2;
    ConsumerArgs args;
    if (!ParseArgs(argc, argv, args))
    {
        std::fprintf(stderr, "Usage: ZenRenderLangInstalledConsumer [--cpu-only | --inline | --threaded] [--async on | off]\n");
    }
    else if (args.cpuOnly)
    {
        exitCode = RunCpuOnlySequence() ? 0 : 1;
    }
    else
    {
        exitCode = RunGpuReloadSequence(args.mode, args.asyncOn) ? 0 : 1;
    }
    return exitCode;
}
