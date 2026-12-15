#include "Profiles/HostProfiles.h"
#include "ZenRenderLang/Compiler.h"
#include <ZenRender/RDG/RDGDebugSnapshot.h>
#include <ZenRender/Renderer/Renderer.h>
#include <ZenRHI/RHICommandListExecutor.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace
{
using namespace zen;
using namespace zen::rc;
using Image                    = RHIResourcePtr<RHITexture>;
using Buffer                   = RHIResourcePtr<RHIBuffer>;

constexpr uint32_t kExtent     = 32u;
constexpr uint32_t kPixelCount = kExtent * kExtent;
constexpr uint64_t kByteCount  = static_cast<uint64_t>(kPixelCount) * 4u;
using RgbaPixels               = std::array<uint8_t, kPixelCount * 4u>;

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

const char* NodeTypeName(RDGNodeType type)
{
    const char* name = "None";
    switch (type)
    {
        case RDGNodeType::eNone: name = "None"; break;
        case RDGNodeType::eGraphicsPass: name = "Graphics"; break;
        case RDGNodeType::eComputePass: name = "Compute"; break;
        case RDGNodeType::eTransferPass: name = "Transfer"; break;
        case RDGNodeType::eRayTracingPass: name = "RayTracing"; break;
        case RDGNodeType::eMax: name = "Max"; break;
    }
    return name;
}

const char* AccessModeName(RHIAccessMode mode)
{
    const char* name = "None";
    switch (mode)
    {
        case RHIAccessMode::eNone: name = "None"; break;
        case RHIAccessMode::eRead: name = "Read"; break;
        case RHIAccessMode::eReadWrite: name = "ReadWrite"; break;
        default: name = "Other"; break;
    }
    return name;
}

const char* ExecutionModeName(RDGDebugExecutionMode mode)
{
    const char* name = "Graphics";
    switch (mode)
    {
        case RDGDebugExecutionMode::Graphics: name = "Graphics"; break;
        case RDGDebugExecutionMode::Grouped: name = "Grouped"; break;
        case RDGDebugExecutionMode::Transfer: name = "Transfer"; break;
    }
    return name;
}

bool ReadTextFile(const std::string& path, std::string& outText)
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

void LogRdgSnapshot(const char* label, const RDGDebugSnapshot& capture)
{
    std::printf("[RDG:%s] graph=%s frame=%llu mode=%s accepted=%s queued=%s passes=%zu groups=%zu deps=%zu\n", label,
                capture.graph.c_str(), static_cast<unsigned long long>(capture.frame), ExecutionModeName(capture.mode),
                capture.accepted ? "true" : "false", capture.queued ? "true" : "false", capture.passes.size(),
                capture.groups.size(), capture.dependencies.size());

    for (const RDGSubmissionGroup& group : capture.groups)
    {
        std::printf("  group[%u] queue=%s passes=%zu preds=%zu\n", group.id, RHIQueueName(group.queue), group.passes.size(),
                    group.predecessors.size());
    }

    for (const RDGDebugPass& pass : capture.passes)
    {
        std::printf("  pass[%d] name=%s feature=%s view=%llu type=%s live=%s queue=%s group=%u retention=%s "
                    "accesses=%zu versions=%zu\n",
                    pass.id, pass.name.c_str(), pass.featureInstance.c_str(), static_cast<unsigned long long>(pass.view),
                    NodeTypeName(pass.type), pass.live ? "true" : "false", RHIQueueName(pass.queue), pass.group,
                    RetentionName(pass.retention), pass.accesses.size(), pass.versions.size());
        for (const RDGAccess& acc : pass.accesses)
        {
            std::printf("    access res=%d mode=%s explicit=%s texUsage=%u\n", static_cast<int>(acc.resourceId),
                        AccessModeName(acc.accessMode), acc.explicitVersion ? "true" : "false",
                        static_cast<unsigned>(acc.textureUsage));
        }
        for (const RDGVersionAccess& ver : pass.versions)
        {
            std::printf("    version res=%d ver=%d writes=%s\n", static_cast<int>(ver.resourceId), ver.version,
                        ver.writes ? "true" : "false");
        }
    }
}

// Separate test-only GPU clear helper to stamp an untouched sentinel color on `extra` before a bypass run.
bool ClearTextureSentinel(RHICommandListExecutor& executor, RDGContext& context, RHITexture* texture, const Color& color)
{
    bool ok = false;
    if (texture != nullptr)
    {
        IRHICommandContext* cmdCtx = executor.GetCommandContext(RHICommandContextType::eGraphics);
        RHICommandListPtr   list(RHICommandList::Create(cmdCtx));
        if (list)
        {
            RHITextureTransition toDst{};
            toDst.pTexture         = texture;
            toDst.oldUsage         = RHITextureUsage::eNone;
            toDst.newUsage         = RHITextureUsage::eTransferDst;
            toDst.oldAccessMode    = RHIAccessMode::eNone;
            toDst.newAccessMode    = RHIAccessMode::eReadWrite;
            toDst.subResourceRange = RHITextureSubresourceRange::Color();
            list->AddTransitions(RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTopOfPipe),
                                 RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTransfer), {}, {},
                                 std::span<RHITextureTransition>(&toDst, 1));
            list->ClearTexture(texture, color, RHITextureSubresourceRange::Color());

            const RHICommandContextType queue = RHICommandContextType::eGraphics;
            RHISubmissionStatePtr       state =
                MakeRefCountPtr<RHISubmissionState>(std::span<const RHICommandContextType>(&queue, 1));
            RHISubmissionGroup group{};
            group.commands              = list.get();
            const RHIBatchResult batch  = executor.SubmitGroups(std::span<const RHISubmissionGroup>(&group, 1), state);
            const uint64_t       serial = batch.requiredSerials.Get(RHICommandContextType::eGraphics);
            ok                          = batch.submission == RHISubmissionResult::eSuccess
                                       && static_cast<bool>(executor.WaitForCompletion(RHICommandContextType::eGraphics, serial));
            context.InvalidateExternalState(texture);
        }
    }
    return ok;
}

// Separate test-only readback executed strictly AFTER renderer submission completion.
bool ReadbackTexture32x32(RHICommandListExecutor& executor,
                          RDGContext&             context,
                          RHITexture*             texture,
                          RHITextureUsage         currentUsage,
                          RHIAccessMode           currentAccess,
                          RgbaPixels&             outPixels)
{
    bool ok = false;
    outPixels.fill(0u);

    RHIBufferCreateInfo bufDesc{};
    bufDesc.allocateType = RHIBufferAllocateType::eCPURead;
    bufDesc.size         = kByteCount;
    bufDesc.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);
    const Buffer staging = Buffer::Adopt(executor.CreateBuffer(bufDesc));

    if (texture != nullptr && staging)
    {
        IRHICommandContext* cmdCtx = executor.GetCommandContext(RHICommandContextType::eGraphics);
        RHICommandListPtr   list(RHICommandList::Create(cmdCtx));
        if (list)
        {
            if (currentUsage != RHITextureUsage::eTransferSrc)
            {
                RHITextureTransition toSrc{};
                toSrc.pTexture         = texture;
                toSrc.oldUsage         = currentUsage;
                toSrc.newUsage         = RHITextureUsage::eTransferSrc;
                toSrc.oldAccessMode    = currentAccess;
                toSrc.newAccessMode    = RHIAccessMode::eRead;
                toSrc.subResourceRange = RHITextureSubresourceRange::Color();
                list->AddTransitions(RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTransfer),
                                     RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTransfer), {}, {},
                                     std::span<RHITextureTransition>(&toSrc, 1));
            }

            RHIBufferTextureCopyRegion region{};
            region.bufferOffset = 0u;
            region.textureSubresources.aspect.SetFlag(RHITextureAspectFlagBits::eColor);
            region.textureOffset = {0, 0, 0};
            region.textureSize   = {static_cast<int32_t>(kExtent), static_cast<int32_t>(kExtent), 1};
            list->CopyTextureToBuffer(texture, staging.Get(), std::span<RHIBufferTextureCopyRegion>(&region, 1));

            const RHICommandContextType queue = RHICommandContextType::eGraphics;
            RHISubmissionStatePtr       state =
                MakeRefCountPtr<RHISubmissionState>(std::span<const RHICommandContextType>(&queue, 1));
            RHISubmissionGroup group{};
            group.commands              = list.get();
            const RHIBatchResult batch  = executor.SubmitGroups(std::span<const RHISubmissionGroup>(&group, 1), state);
            const uint64_t       serial = batch.requiredSerials.Get(RHICommandContextType::eGraphics);
            if (batch.submission == RHISubmissionResult::eSuccess
                && static_cast<bool>(executor.WaitForCompletion(RHICommandContextType::eGraphics, serial)))
            {
                const uint8_t* mapped = staging->Map();
                if (mapped != nullptr)
                {
                    std::memcpy(outPixels.data(), mapped, outPixels.size());
                    staging->Unmap();
                    ok = true;
                }
            }
            context.InvalidateExternalState(texture);
        }
    }
    return ok;
}

bool VerifyAllPixelsEqual(const RgbaPixels& pixels, const std::array<uint8_t, 4>& expected, const char* label)
{
    uint32_t mismatchCount = 0u;
    uint32_t firstBadIndex = 0u;
    for (uint32_t i = 0u; i < kPixelCount; ++i)
    {
        const size_t base = static_cast<size_t>(i) * 4u;
        if (pixels[base] != expected[0] || pixels[base + 1u] != expected[1] || pixels[base + 2u] != expected[2]
            || pixels[base + 3u] != expected[3])
        {
            if (mismatchCount == 0u)
            {
                firstBadIndex = i;
            }
            ++mismatchCount;
        }
    }

    const size_t centerBase = static_cast<size_t>((kExtent / 2u) * kExtent + (kExtent / 2u)) * 4u;
    const size_t lastBase   = static_cast<size_t>(kPixelCount - 1u) * 4u;
    std::printf("[Pixels:%s] %ux%u (%u px) expected=(%u,%u,%u,%u) first=(%u,%u,%u,%u) center=(%u,%u,%u,%u) "
                "last=(%u,%u,%u,%u) mismatches=%u\n",
                label, kExtent, kExtent, kPixelCount, expected[0], expected[1], expected[2], expected[3], pixels[0], pixels[1],
                pixels[2], pixels[3], pixels[centerBase], pixels[centerBase + 1u], pixels[centerBase + 2u],
                pixels[centerBase + 3u], pixels[lastBase], pixels[lastBase + 1u], pixels[lastBase + 2u], pixels[lastBase + 3u],
                mismatchCount);

    if (mismatchCount > 0u)
    {
        const size_t badBase = static_cast<size_t>(firstBadIndex) * 4u;
        std::fprintf(stderr, "FAILED: Pixel mismatch in %s at pixel %u: got (%u,%u,%u,%u)\n", label, firstBadIndex,
                     pixels[badBase], pixels[badBase + 1u], pixels[badBase + 2u], pixels[badBase + 3u]);
    }
    return mismatchCount == 0u;
}

bool RunAndVerifyView(RHICommandListExecutor&       executor,
                      RDGContext&                   context,
                      Renderer&                     renderer,
                      uint64_t                      frameNumber,
                      uint64_t                      viewId,
                      bool                          enabled,
                      const Color&                  tint,
                      const std::array<uint8_t, 4>& expectedRgba,
                      const char*                   label,
                      bool                          checkBypassedExtraUntouched)
{
    RHITextureCreateInfo desc{};
    desc.type   = RHITextureType::e2D;
    desc.format = DataFormat::eR8G8B8A8UNORM;
    desc.width = desc.height = kExtent;
    desc.usageFlags.SetFlags(RHITextureUsageFlagBits::eTransferSrc, RHITextureUsageFlagBits::eTransferDst);

    const Image source = Image::Adopt(executor.CreateTexture(desc));
    const Image target = Image::Adopt(executor.CreateTexture(desc));
    const Image extra  = Image::Adopt(executor.CreateTexture(desc));
    bool        ok     = Expect(static_cast<bool>(source) && static_cast<bool>(target) && static_cast<bool>(extra),
                                "Created 32x32 offscreen RGBA8 textures");

    const std::array<uint8_t, 4> sentinelBlue = {0u, 0u, 255u, 255u};
    if (ok && !enabled && checkBypassedExtraUntouched)
    {
        ok = Expect(ClearTextureSentinel(executor, context, extra.Get(), Color{0.0f, 0.0f, 1.0f, 1.0f}),
                    "Stamped sentinel blue onto bypassed extra texture before render");
    }

    if (ok)
    {
        RHITexture*       rawSource = source.Get();
        const RenderInput inputs[]{RenderInput::Bind("source", rawSource), RenderInput::Bind("tint", tint),
                                   RenderInput::Bind("target", target), RenderInput::Bind("extra", extra),
                                   RenderInput::Bind("enabled", enabled)};

        RDGDebugSnapshot capture;
        context.SetFrameNumber(frameNumber);
        executor.BeginFrame();
        const RDGSubmission submitted = renderer.Render(viewId, inputs, nullptr, {.capture = &capture});
        executor.EndFrame();

        const bool   actualThreaded = executor.GetRuntime().thread.IsThreaded();
        const size_t expectedPasses = enabled ? 3u : 2u;
        const char*  expectedFinal  = enabled ? "Second" : "First";
        ok = Expect(submitted.IsSubmitted() && context.WaitForCompletion(submitted), "Renderer submission completed on GPU")
          && Expect(capture.frame == frameNumber, "Captured RDG frame matches requested frame ID")
          && Expect(capture.queued == actualThreaded, "Captured RDG queued flag matches actual executor threading mode")
          && Expect(capture.passes.size() == expectedPasses, "Captured RDG pass count matches enabled/bypass expectation")
          && Expect(!capture.passes.empty() && capture.passes.back().view == viewId, "Captured final pass matches view ID")
          && Expect(!capture.passes.empty() && capture.passes.back().featureInstance == expectedFinal,
                    "Captured final producer matches expected feature instance");

        LogRdgSnapshot(label, capture);

        if (ok)
        {
            RHITexture* const selectedDest = enabled ? extra.Get() : target.Get();
            RgbaPixels        pixels{};
            ok = Expect(ReadbackTexture32x32(executor, context, selectedDest, RHITextureUsage::eTransferDst,
                                             RHIAccessMode::eReadWrite, pixels),
                        "Completed separate test-only 32x32 GPU readback")
              && VerifyAllPixelsEqual(pixels, expectedRgba, label);

            if (ok && !enabled && checkBypassedExtraUntouched)
            {
                RgbaPixels extraPixels{};
                ok = Expect(ReadbackTexture32x32(executor, context, extra.Get(), RHITextureUsage::eTransferDst,
                                                 RHIAccessMode::eReadWrite, extraPixels),
                            "Read back untouched bypassed extra texture")
                  && VerifyAllPixelsEqual(extraPixels, sentinelBlue, "BypassExtraUntouched");
            }
        }
    }

    return ok;
}

bool RunTwoViewsGpuSuite(RHIExecutionMode requestedMode, bool requestedAsync)
{
    bool ok = false;

    RHIDeviceDesc deviceDesc;
    deviceDesc.SetValidationMode(RHIValidationMode::eRequested);
    RHIResult<DynamicRHI*> backend = CreateRHIChecked(deviceDesc);
    if (!backend)
    {
        const RHIError& err = backend.GetError();
        std::fprintf(stderr, "FAILED: CreateRHIChecked failed at %s (%lld)\n",
                     err.operation != nullptr ? err.operation : "unknown", static_cast<long long>(err.nativeCode));
    }
    else
    {
        RHICommandListExecutor executor(backend.GetValue(), requestedMode);
        RDGContextOptions      ctxOpts;
        ctxOpts.asyncCompute = requestedAsync;
        RDGContext context(executor, ctxOpts);

        const RHIGPUInfo&           gpuInfo        = executor.QueryGPUInfo();
        const RHIQueueCapabilities& queueCaps      = context.GetQueueCapabilities();
        const AsyncComputeStatus    asyncStatus    = context.GetAsyncComputeStatus();
        const bool                  wantThreaded   = requestedMode == RHIExecutionMode::eThreaded;
        const bool                  actualThreaded = executor.GetRuntime().thread.IsThreaded();

        std::printf("[GPU] backend=%.*s device=%s vendor=0x%04x deviceId=0x%04x api=0x%x driver=0x%x\n"
                    "[GPU] vulkanValidationRequested=%s deviceDescValidation=%s\n"
                    "[GPU] requestedMode=%s actualMode=%s requestedAsync=%s actualAsync=%s "
                    "(computeSupported=%s sharedGraphicsCompute=%s asyncDeps=%s) copyTexture=ZenRender::Features\n",
                    static_cast<int>(executor.GetName().size()), executor.GetName().data(), gpuInfo.deviceName.data(),
                    gpuInfo.vendorID, gpuInfo.deviceID, gpuInfo.apiVersion, gpuInfo.driverVersionRaw,
                    ValidationModeName(deviceDesc.ValidationMode()),
                    ValidationModeName(executor.GetDeviceDesc().ValidationMode()), wantThreaded ? "threaded" : "inline",
                    actualThreaded ? "threaded" : "inline", requestedAsync ? "on" : "off", AsyncStatusName(asyncStatus),
                    queueCaps.computeSupported ? "true" : "false",
                    queueCaps.AreQueuesShared(RHICommandContextType::eGraphics, RHICommandContextType::eAsyncCompute) ? "true"
                                                                                                                      : "false",
                    queueCaps.asyncSubmissionDependencies ? "true" : "false");

        ok = Expect(context.IsValid(), "RDGContext initialized validly")
          && Expect(actualThreaded == wantThreaded, "Actual executor threading mode matches requested mode");

        // 1. Compile Examples/Spec/01_gate_with_bypass.zrl from source and destroy source buffer immediately
        RenderFeatureRegistry   registry;
        std::string             regError;
        zen::zrl::CompileResult compiled;
        std::string             originalZrlText;
        const std::string       specPath = std::string(ZRL_SOURCE_DIR) + "/Examples/Spec/01_gate_with_bypass.zrl";
        ok = ok && Expect(zen::zrl::profiles::RegisterTwoViewsProfile(registry, regError), "Registered shared TwoViews profile")
          && Expect(ReadTextFile(specPath, originalZrlText), "Read 01_gate_with_bypass.zrl source");

        if (ok)
        {
            zen::zrl::Compiler compiler;
            {
                zen::zrl::SourceInput ephemeral{specPath, originalZrlText};
                compiled = compiler.Compile(ephemeral, registry);
                ephemeral.text.assign(ephemeral.text.size(), ' ');
                ephemeral.path.clear();
            }
            ok = Expect(compiled.Succeeded() && compiled.entryPipelineName == "TwoViews",
                        "Compiled TwoViews pipeline from ZRL source");
        }

        // 2. Configure Renderer with compiled candidate and run View 1 (enabled, red) and View 2 (bypass, green)
        if (ok)
        {
            Renderer renderer(context);
            ok = Expect(renderer.Configure(compiled.candidate) && renderer.AddView(1u) && renderer.AddView(2u),
                        "Configured Renderer and added views 1 and 2");

            ok = ok
              && RunAndVerifyView(executor, context, renderer, 1u, 1u, true, Color{1.0f, 0.0f, 0.0f, 1.0f},
                                  {255u, 0u, 0u, 255u}, "View1_PreEdit_Enabled_Red", false)
              && RunAndVerifyView(executor, context, renderer, 2u, 2u, false, Color{0.0f, 1.0f, 0.0f, 1.0f},
                                  {0u, 255u, 0u, 255u}, "View2_PreEdit_Bypass_Green", true);

            // 3. Bad edit: give Second.source a boolean input (enabled)
            if (ok)
            {
                std::string       badZrlText = originalZrlText;
                const std::string needle     = "source = First.color;";
                const size_t      pos        = badZrlText.find(needle);
                ok = Expect(pos != std::string::npos, "Located Second.source binding in TwoViews ZRL source");
                if (ok)
                {
                    badZrlText.replace(pos, needle.size(), "source = enabled;");
                    zen::zrl::Compiler            compiler;
                    const zen::zrl::CompileResult badCompile = compiler.Compile({specPath, badZrlText}, registry);
                    ok = Expect(!badCompile.Succeeded() && badCompile.diagnostics.size() == 1u
                                    && badCompile.diagnostics[0].featurePath == "Second"
                                    && badCompile.diagnostics[0].pin == "source"
                                    && badCompile.diagnostics[0].location.line == 28u,
                                "Bad ZRL edit diagnoses Second.source at exact source line 28");
                    if (!badCompile.diagnostics.empty())
                    {
                        const std::string formatted = zen::zrl::FormatDiagnostic(badCompile.diagnostics[0]);
                        std::printf("[BadEditZRL] %s\n", formatted.c_str());
                    }
                }

                // Also verify Renderer::Configure rejects mutated candidate and preserves live views
                RenderPipeline mutatedCandidate                     = compiled.candidate;
                mutatedCandidate.steps.back().inputs.front().source = {{}, "enabled"};
                const bool              configureRejected           = !renderer.Configure(mutatedCandidate);
                const RenderDiagnostic& rendererDiag                = renderer.GetDiagnostic();
                std::printf("[BadEditRenderer] %s.%s: %s\n", rendererDiag.instance.CStr(), rendererDiag.port.CStr(),
                            rendererDiag.message.c_str());
                ok = ok
                  && Expect(configureRejected && rendererDiag.instance == NameID("Second")
                                && rendererDiag.port == NameID("source"),
                            "Renderer::Configure rejects bad edit at Second.source and preserves active views");
            }

            // 4. Exercise BOTH views again after bad edit with fresh colors to confirm full recovery
            ok = ok
              && RunAndVerifyView(executor, context, renderer, 3u, 1u, true, Color{1.0f, 0.0f, 1.0f, 1.0f},
                                  {255u, 0u, 255u, 255u}, "View1_PostRecovery_Enabled_Magenta", false)
              && RunAndVerifyView(executor, context, renderer, 4u, 2u, false, Color{0.0f, 1.0f, 1.0f, 1.0f},
                                  {0u, 255u, 255u, 255u}, "View2_PostRecovery_Bypass_Cyan", true);
        }

        // 5. Export atomically, reload with a fresh registry, and execute reloaded binary on GPU
        if (ok)
        {
            const std::string tmpDir = std::string(ZRL_TEST_TMP_DIR) + "/m2_gpu_bin";
            std::error_code   ec;
            std::filesystem::create_directories(tmpDir, ec);
            const std::string binPath = tmpDir + "/two_views_"
                                      + std::string(requestedMode == RHIExecutionMode::eInline ? "inline" : "threaded") + "_"
                                      + std::string(requestedAsync ? "async_on" : "async_off") + ".zenpipeline";

            zen::zrl::Diagnostic  ioDiag;
            RenderFeatureRegistry freshRegistry;
            RenderPipeline        reloaded;
            ok = Expect(zen::zrl::SavePipelineAtomic(compiled.candidate, binPath, ioDiag),
                        "Atomically exported compiled TwoViews binary")
              && Expect(zen::zrl::profiles::RegisterTwoViewsProfile(freshRegistry, regError),
                        "Created fresh shared registry for binary reload")
              && Expect(zen::zrl::LoadPipelineBinary(binPath, freshRegistry, reloaded, ioDiag),
                        "Reloaded TwoViews binary via RenderPipeline::Load");

            if (ok)
            {
                Renderer reloadedRenderer(context);
                ok = Expect(reloadedRenderer.Configure(reloaded) && reloadedRenderer.AddView(10u),
                            "Configured fresh Renderer from reloaded .zenpipeline binary")
                  && RunAndVerifyView(executor, context, reloadedRenderer, 5u, 10u, true, Color{0.0f, 0.0f, 1.0f, 1.0f},
                                      {0u, 0u, 255u, 255u}, "View10_ReloadedBinary_Enabled_Blue", false);
            }

            std::filesystem::remove(binPath, ec);
        }

        executor.WaitDeviceIdle();
    }

    return ok;
}
} // namespace

int main(int argc, char** argv)
{
    RHIExecutionMode mode      = RHIExecutionMode::eThreaded;
    bool             asyncOn   = true;
    bool             argsValid = true;

    for (int i = 1; argsValid && i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--inline")
        {
            mode = RHIExecutionMode::eInline;
        }
        else if (arg == "--threaded")
        {
            mode = RHIExecutionMode::eThreaded;
        }
        else if (arg == "--async" && i + 1 < argc)
        {
            ++i;
            const std::string_view val(argv[i]);
            if (val == "on")
            {
                asyncOn = true;
            }
            else if (val == "off")
            {
                asyncOn = false;
            }
            else
            {
                argsValid = false;
            }
        }
        else
        {
            argsValid = false;
        }
    }

    bool passed = false;
    if (!argsValid)
    {
        std::fprintf(stderr, "Usage: ZenRenderLangTwoViewsGpuTests [--inline | --threaded] [--async on | off]\n");
    }
    else
    {
        passed = RunTwoViewsGpuSuite(mode, asyncOn);
    }
    return passed ? 0 : 1;
}
