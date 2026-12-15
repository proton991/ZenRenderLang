#include "ZenRenderLang/Compiler.h"
#include <ZenRender/Features/CopyTexture.h>
#include <ZenRender/RDG/RDGDebugSnapshot.h>
#include <ZenRender/Renderer/Renderer.h>
#include <ZenRHI/RHICommandListExecutor.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>

namespace
{
using namespace zen;
using namespace zen::rc;
using namespace zen::zrl;
using Image  = RHIResourcePtr<RHITexture>;
using Buffer = RHIResourcePtr<RHIBuffer>;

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

const char* RenderEventName(RenderEvent ev)
{
    const char* name = "Unknown";
    switch (ev)
    {
        case RenderEvent::eDiscarded: name = "eDiscarded"; break;
        case RenderEvent::eQueued: name = "eQueued"; break;
        case RenderEvent::eAccepted: name = "eAccepted"; break;
        case RenderEvent::eRejected: name = "eRejected"; break;
    }
    return name;
}

uint64_t HashBytesFnv1a(std::span<const uint8_t> bytes)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (const uint8_t b : bytes)
    {
        h ^= static_cast<uint64_t>(b);
        h *= 0x100000001b3ull;
    }
    return h;
}

RHIResourcePtr<RHIShader> LoadComputeShader(RHICommandListExecutor& executor,
                                            const std::string&      spvPath,
                                            std::string_view        name,
                                            uint64_t&               outHash)
{
    RHIResourcePtr<RHIShader> shader;
    outHash = 0u;
    std::ifstream        input(spvPath, std::ios::binary | std::ios::ate);
    const std::streamoff size = input ? static_cast<std::streamoff>(input.tellg()) : 0;
    if (size > 0 && size <= 1024 * 1024 && (size % static_cast<std::streamoff>(sizeof(uint32_t))) == 0)
    {
        HeapVector<uint8_t> bytes(static_cast<size_t>(size));
        input.seekg(0);
        if (input.read(reinterpret_cast<char*>(bytes.data()), size))
        {
            outHash = HashBytesFnv1a({bytes.data(), bytes.size()});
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

Image CreateRgba8Texture(RHICommandListExecutor& executor, uint32_t width, uint32_t height)
{
    RHITextureCreateInfo info{};
    info.type        = RHITextureType::e2D;
    info.format      = DataFormat::eR8G8B8A8UNORM;
    info.width       = width;
    info.height      = height;
    info.depth       = 1u;
    info.mipmaps     = 1u;
    info.arrayLayers = 1u;
    info.samples     = SampleCount::e1;
    info.usageFlags.SetFlags(RHITextureUsageFlagBits::eStorage, RHITextureUsageFlagBits::eTransferSrc,
                             RHITextureUsageFlagBits::eTransferDst, RHITextureUsageFlagBits::eSampled);
    return Image::Adopt(executor.CreateTexture(info));
}

bool ClearTextureSolid(RHICommandListExecutor& executor, RDGContext& context, RHITexture* tex, const Color& color)
{
    bool        ok = false;
    RenderGraph graph(context, "SeedClear");
    if (tex != nullptr && graph.Begin())
    {
        RDGResourceManager& resMgr  = *graph.GetResourceManager();
        const RDGTexture    base    = resMgr.ImportTexture(tex, RDGImportContents::eUndefined);
        const RDGTexture    written = resMgr.CreateVersion(base);
        graph.AddTransferPass("SeedClear").ClearTexture(written, color);
        if (graph.End())
        {
            const RDGSubmission sub = context.Submit(graph);
            ok                      = sub.IsSubmitted() && context.WaitForCompletion(sub);
        }
        graph.Reset();
    }
    static_cast<void>(executor);
    return ok;
}

bool ReadbackTextureRgba8(RHICommandListExecutor& executor,
                          RDGContext&             context,
                          RHITexture*             texture,
                          uint32_t                width,
                          uint32_t                height,
                          HeapVector<uint8_t>&    outPixels)
{
    bool           ok    = false;
    const uint64_t bytes = static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4u;
    outPixels.resize(static_cast<size_t>(bytes));

    RHIBufferCreateInfo stagingDesc{};
    stagingDesc.allocateType = RHIBufferAllocateType::eCPURead;
    stagingDesc.size         = bytes;
    stagingDesc.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);
    const Buffer staging = Buffer::Adopt(executor.CreateBuffer(stagingDesc));

    if (texture != nullptr && staging)
    {
        IRHICommandContext* cmdCtx = executor.GetCommandContext(RHICommandContextType::eGraphics);
        RHICommandListPtr   list(RHICommandList::Create(cmdCtx));
        if (list)
        {
            RHITextureTransition toSrc{};
            toSrc.pTexture         = texture;
            toSrc.oldUsage         = RHITextureUsage::eStorage;
            toSrc.newUsage         = RHITextureUsage::eTransferSrc;
            toSrc.oldAccessMode    = RHIAccessMode::eReadWrite;
            toSrc.newAccessMode    = RHIAccessMode::eRead;
            toSrc.subResourceRange = RHITextureSubresourceRange::Color();
            list->AddTransitions(RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eComputeShader),
                                 RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTransfer), {}, {},
                                 std::span<RHITextureTransition>(&toSrc, 1));

            RHIBufferTextureCopyRegion region{};
            region.bufferOffset = 0u;
            region.textureSubresources.aspect.SetFlag(RHITextureAspectFlagBits::eColor);
            region.textureSubresources.mipmap         = 0u;
            region.textureSubresources.baseArrayLayer = 0u;
            region.textureSubresources.layerCount     = 1u;
            region.textureOffset                      = {0, 0, 0};
            region.textureSize                        = {static_cast<int32_t>(width), static_cast<int32_t>(height), 1};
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
                    std::memcpy(outPixels.data(), mapped, static_cast<size_t>(bytes));
                    staging->Unmap();
                    ok = true;
                }
            }
            context.InvalidateExternalState(texture);
        }
    }
    return ok;
}

struct ExpectedHistoryState
{
    uint32_t            width{0u};
    uint32_t            height{0u};
    bool                valid{false};
    HeapVector<uint8_t> pixels;

    void Reset()
    {
        width  = 0u;
        height = 0u;
        valid  = false;
        pixels.clear();
    }

    HeapVector<uint8_t> Advance(uint32_t w, uint32_t h, bool cut, uint32_t stepDelta, uint32_t seedValue, uint32_t postBias)
    {
        const bool          usePrev = valid && !cut && width == w && height == h;
        HeapVector<uint8_t> nextHist(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0u);
        HeapVector<uint8_t> outDisplay(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0u);

        for (uint32_t y = 0u; y < h; ++y)
        {
            for (uint32_t x = 0u; x < w; ++x)
            {
                const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
                uint32_t     r   = 0u;
                uint32_t     g   = 0u;
                uint32_t     b   = 0u;
                uint32_t     a   = 0u;
                if (usePrev)
                {
                    const uint32_t prevR = pixels[idx + 0u];
                    const uint32_t prevG = pixels[idx + 1u];
                    const uint32_t prevB = pixels[idx + 2u];
                    r                    = (prevR + stepDelta) & 255u;
                    g                    = (prevG + 1u) & 255u;
                    b                    = (prevB * 3u + stepDelta + x + y) & 255u;
                    a                    = 255u;
                }
                else
                {
                    r = (seedValue + x) & 255u;
                    g = 1u;
                    b = (seedValue + y * 7u + stepDelta) & 255u;
                    a = 128u;
                }
                nextHist[idx + 0u]   = static_cast<uint8_t>(r);
                nextHist[idx + 1u]   = static_cast<uint8_t>(g);
                nextHist[idx + 2u]   = static_cast<uint8_t>(b);
                nextHist[idx + 3u]   = static_cast<uint8_t>(a);
                outDisplay[idx + 0u] = static_cast<uint8_t>((r + postBias) & 255u);
                outDisplay[idx + 1u] = static_cast<uint8_t>(g);
                outDisplay[idx + 2u] = static_cast<uint8_t>(b);
                outDisplay[idx + 3u] = static_cast<uint8_t>(a);
            }
        }

        width  = w;
        height = h;
        valid  = true;
        pixels = std::move(nextHist);
        return outDisplay;
    }
};

bool VerifyExactPixels(const char*                label,
                       uint64_t                   viewId,
                       const HeapVector<uint8_t>& observed,
                       const HeapVector<uint8_t>& expected,
                       uint32_t                   width,
                       uint32_t                   height)
{
    bool     ok         = (observed.size() == expected.size() && observed.size() == static_cast<size_t>(width) * height * 4u);
    uint32_t mismatches = 0u;
    uint32_t badX       = 0u;
    uint32_t badY       = 0u;
    if (ok)
    {
        for (uint32_t y = 0u; y < height; ++y)
        {
            for (uint32_t x = 0u; x < width; ++x)
            {
                const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
                if (observed[idx + 0u] != expected[idx + 0u] || observed[idx + 1u] != expected[idx + 1u]
                    || observed[idx + 2u] != expected[idx + 2u] || observed[idx + 3u] != expected[idx + 3u])
                {
                    if (mismatches == 0u)
                    {
                        badX = x;
                        badY = y;
                    }
                    ++mismatches;
                    ok = false;
                }
            }
        }
    }

    const uint8_t e0 = expected.size() >= 4u ? expected[0] : 0u;
    const uint8_t e1 = expected.size() >= 4u ? expected[1] : 0u;
    const uint8_t e2 = expected.size() >= 4u ? expected[2] : 0u;
    const uint8_t e3 = expected.size() >= 4u ? expected[3] : 0u;
    const uint8_t o0 = observed.size() >= 4u ? observed[0] : 0u;
    const uint8_t o1 = observed.size() >= 4u ? observed[1] : 0u;
    const uint8_t o2 = observed.size() >= 4u ? observed[2] : 0u;
    const uint8_t o3 = observed.size() >= 4u ? observed[3] : 0u;
    std::printf("[GPU:%s] view=%llu extent=%ux%u px(0,0) expected=(%u,%u,%u,%u) observed=(%u,%u,%u,%u) mismatches=%u\n", label,
                static_cast<unsigned long long>(viewId), width, height, e0, e1, e2, e3, o0, o1, o2, o3, mismatches);
    if (!ok && mismatches > 0u)
    {
        const size_t idx = (static_cast<size_t>(badY) * static_cast<size_t>(width) + static_cast<size_t>(badX)) * 4u;
        std::fprintf(stderr, "FAILED [%s]: first mismatch at (%u,%u) expected=(%u,%u,%u,%u) observed=(%u,%u,%u,%u)\n", label,
                     badX, badY, expected[idx + 0u], expected[idx + 1u], expected[idx + 2u], expected[idx + 3u],
                     observed[idx + 0u], observed[idx + 1u], observed[idx + 2u], observed[idx + 3u]);
    }
    return ok;
}

ProgramContract ExtractTemporalStepContract(const RHIShader& shader, uint64_t revision)
{
    ProgramConstraints c;
    c.dispatchDomain = DispatchDomain::e2D;
    c.boundsChecked  = true;
    c.revision       = revision;
    c.bindings.push_back({"PrevHistory", ProgramValueScalarKind::eAny, 4u, DataFormat::eR8G8B8A8UNORM});
    c.bindings.push_back({"NextHistory", ProgramValueScalarKind::eAny, 4u, DataFormat::eR8G8B8A8UNORM});
    c.bindings.push_back({"HistoryValidParam", ProgramValueScalarKind::eBool, 4u, DataFormat::eUndefined});
    c.bindings.push_back({"StepParam", ProgramValueScalarKind::eUInt32, 4u, DataFormat::eUndefined});
    c.bindings.push_back({"SeedParam", ProgramValueScalarKind::eUInt32, 4u, DataFormat::eUndefined});
    ProgramContract out;
    ExtractProgramContractFromShader("TemporalStep", shader, c, out);
    return out;
}

ProgramContract ExtractTemporalPostContract(const RHIShader& shader, uint64_t revision)
{
    ProgramConstraints c;
    c.dispatchDomain = DispatchDomain::e2D;
    c.boundsChecked  = true;
    c.revision       = revision;
    c.bindings.push_back({"InImage", ProgramValueScalarKind::eAny, 4u, DataFormat::eR8G8B8A8UNORM});
    c.bindings.push_back({"OutImage", ProgramValueScalarKind::eAny, 4u, DataFormat::eR8G8B8A8UNORM});
    c.bindings.push_back({"PostParam", ProgramValueScalarKind::eUInt32, 4u, DataFormat::eUndefined});
    ProgramContract out;
    ExtractProgramContractFromShader("TemporalPost", shader, c, out);
    return out;
}

std::string MakeDualInstanceTemporalZrl()
{
    return R"(
feature TemporalAccumFeature {
    input width: uint32;
    input height: uint32;
    input cut: bool;
    input stepDelta: uint32;
    input seedValue: uint32;
    output color: texture<R8G8B8A8UNORM>;

    history accum: texture {
        format: R8G8B8A8UNORM;
        extent: (width, height);
        usage: [Storage, TransferSrc, TransferDst];
        invalid: cut;
    };
    version accumNext = next(accum.next);

    pass Accumulate: compute {
        program: "TemporalStep";
        bind storage_image("PrevHistory") = accum.prev;
        bind storage_image("NextHistory") = accumNext full_write;
        bind value("HistoryValidParam") = accum.valid;
        bind value("StepParam") = stepDelta;
        bind value("SeedParam") = seedValue;
        dispatch(ceil_div(width, 8), ceil_div(height, 8), 1) workgroup(8, 8, 1);
    }

    output color = accumNext;
}

feature TemporalPostFeature {
    input source: texture<R8G8B8A8UNORM>;
    input target: image;
    setting bias: uint32 = 0 range 0..255;
    output color: texture<R8G8B8A8UNORM>;

    import dst = texture(target, contents: undefined);
    version dstW = next(dst);

    pass ApplyPost: compute {
        program: "TemporalPost";
        bind storage_image("InImage") = source;
        bind storage_image("OutImage") = dstW full_write;
        bind value("PostParam") = setting.bias;
        dispatch(ceil_div(dst.width, 8), ceil_div(dst.height, 8), 1) workgroup(8, 8, 1);
    }

    output color = dstW;
}

pipeline DualInstanceTemporal {
    input targetA: image;
    input targetB: image;
    input width: uint32;
    input height: uint32;
    input cutA: bool;
    input cutB: bool;
    input deltaA: uint32;
    input deltaB: uint32;
    input seedA: uint32;
    input seedB: uint32;

    step First: TemporalAccumFeature {
        width = width;
        height = height;
        cut = cutA;
        stepDelta = deltaA;
        seedValue = seedA;
    }

    step Second: TemporalAccumFeature {
        width = width;
        height = height;
        cut = cutB;
        stepDelta = deltaB;
        seedValue = seedB;
    }

    step PostA: TemporalPostFeature {
        source = First.color;
        target = targetA;
        setting bias = 0;
    }

    step PostB: TemporalPostFeature {
        source = Second.color;
        target = targetB;
        setting bias = 0;
    }

    result PostA.color;
    result PostB.color;
}
)";
}

std::string MakeEditableTemporalZrl(uint32_t postBias, bool reorderInputs, uint32_t extraDelta = 0u)
{
    const std::string inputsBlock = reorderInputs ? "input cut: bool;\n"
                                                    "input seedValue: uint32;\n"
                                                    "input stepDelta: uint32;\n"
                                                    "input enabled: bool;\n"
                                                    "input height: uint32;\n"
                                                    "input width: uint32;\n"
                                                    "input fallback: image;\n"
                                                    "input target: image;\n"
                                                  : "input target: image;\n"
                                                    "input fallback: image;\n"
                                                    "input width: uint32;\n"
                                                    "input height: uint32;\n"
                                                    "input enabled: bool;\n"
                                                    "input cut: bool;\n"
                                                    "input stepDelta: uint32;\n"
                                                    "input seedValue: uint32;\n";

    std::string src;
    src += "feature TemporalAccumFeature {\n";
    src += "    input width: uint32;\n";
    src += "    input height: uint32;\n";
    src += "    input cut: bool;\n";
    src += "    input stepDelta: uint32;\n";
    src += "    input seedValue: uint32;\n";
    src += "    output color: texture<R8G8B8A8UNORM>;\n";
    src += "    history accum: texture {\n";
    src += "        format: R8G8B8A8UNORM;\n";
    src += "        extent: (width, height);\n";
    src += "        usage: [Storage, TransferSrc, TransferDst];\n";
    src += "        invalid: cut;\n";
    src += "    };\n";
    src += "    version accumNext = next(accum.next);\n";
    src += "    pass Accumulate: compute {\n";
    src += "        program: \"TemporalStep\";\n";
    src += "        bind storage_image(\"PrevHistory\") = accum.prev;\n";
    src += "        bind storage_image(\"NextHistory\") = accumNext full_write;\n";
    src += "        bind value(\"HistoryValidParam\") = accum.valid;\n";
    src += (extraDelta == 0u) ? "        bind value(\"StepParam\") = stepDelta;\n"
                              : ("        bind value(\"StepParam\") = stepDelta + " + std::to_string(extraDelta) + ";\n");
    src += "        bind value(\"SeedParam\") = seedValue;\n";
    src += "        dispatch(ceil_div(width, 8), ceil_div(height, 8), 1) workgroup(8, 8, 1);\n";
    src += "    }\n";
    src += "    output color = accumNext;\n";
    src += "}\n";
    src += "feature TemporalPostFeature {\n";
    src += "    input source: texture<R8G8B8A8UNORM>;\n";
    src += "    input target: image;\n";
    src += "    setting bias: uint32 = " + std::to_string(postBias) + " range 0..255;\n";
    src += "    output color: texture<R8G8B8A8UNORM>;\n";
    src += "    import dst = texture(target, contents: undefined);\n";
    src += "    version dstW = next(dst);\n";
    src += "    pass ApplyPost: compute {\n";
    src += "        program: \"TemporalPost\";\n";
    src += "        bind storage_image(\"InImage\") = source;\n";
    src += "        bind storage_image(\"OutImage\") = dstW full_write;\n";
    src += "        bind value(\"PostParam\") = setting.bias;\n";
    src += "        dispatch(ceil_div(dst.width, 8), ceil_div(dst.height, 8), 1) workgroup(8, 8, 1);\n";
    src += "    }\n";
    src += "    output color = dstW;\n";
    src += "}\n";
    src += "pipeline TemporalAccumDemo {\n";
    src += inputsBlock;
    src += "    step FallbackRead: TextureInput { image = fallback; }\n";
    src += "    step Accum: TemporalAccumFeature when enabled {\n";
    src += "        width = width;\n";
    src += "        height = height;\n";
    src += "        cut = cut;\n";
    src += "        stepDelta = stepDelta;\n";
    src += "        seedValue = seedValue;\n";
    src += "        bypass { color = FallbackRead.color; }\n";
    src += "    }\n";
    src += "    step Post: TemporalPostFeature {\n";
    src += "        source = Accum.color;\n";
    src += "        target = target;\n";
    src += "        setting bias = " + std::to_string(postBias) + ";\n";
    src += "    }\n";
    src += "    result Post.color;\n";
    src += "}\n";
    return src;
}
struct TemporalGpuHostEnv
{
    RHICommandListExecutor&       executor;
    RDGContext&                   context;
    const RHIGPUInfo&             gpu;
    PersistentHistoryStore&       store;
    RHIResourcePtr<RHIShader>&    stepShader;
    RHIResourcePtr<RHIShader>&    postShader;
    HeapVector<HistoryEventInfo>& events;
};

void RecordGpuHistoryEvent(HeapVector<HistoryEventInfo>& events, const HistoryEventInfo& ev)
{
    std::printf("  [HistEvent] view=%llu inst=%s res=%s frame=%llu ev=%s valid=%s prev=%llu next=%llu reused=%s\n",
                static_cast<unsigned long long>(ev.viewId), ev.instancePath.CStr(), ev.resourceName.CStr(),
                static_cast<unsigned long long>(ev.frame), RenderEventName(ev.event), ev.historyValid ? "true" : "false",
                static_cast<unsigned long long>(ev.prevTextureId), static_cast<unsigned long long>(ev.nextTextureId),
                ev.reusedNextSlot ? "true" : "false");
    events.push_back(ev);
}

CompileOptions BuildTemporalGpuOptions(TemporalGpuHostEnv&  env,
                                       bool                 allowReuse,
                                       uint64_t             stepRev,
                                       HistoryExecutionMode mode,
                                       std::string_view     svcId)
{
    CompileOptions opts;
    opts.host.programs.push_back(ExtractTemporalStepContract(*env.stepShader, stepRev));
    opts.host.programs.push_back(ExtractTemporalPostContract(*env.postShader, 1u));
    opts.host.requireProgramContracts = true;
    opts.host.deviceLimits            = DeviceLimits::FromGPUInfo(env.gpu);
    opts.host.allowHistoryReuse       = allowReuse;
    opts.host.serviceIdentity         = std::string(svcId);
    opts.host.historyMode             = mode;
    RHIShader* const stepPtr          = env.stepShader.Get();
    RHIShader* const postPtr          = env.postShader.Get();
    opts.host.resolveShader           = [stepPtr, postPtr](NameID name) -> RHIShader* {
        return (name == "TemporalStep") ? stepPtr : ((name == "TemporalPost") ? postPtr : nullptr);
    };
    const RHIGPUInfo* const gpuPtr = &env.gpu;
    opts.host.queryGpuInfo         = [gpuPtr]() -> const RHIGPUInfo* {
        return gpuPtr;
    };
    HeapVector<HistoryEventInfo>* const eventsPtr = &env.events;
    opts.host.historyPolicy =
        env.store.MakePolicy(1u, [eventsPtr](const HistoryEventInfo& ev) { RecordGpuHistoryEvent(*eventsPtr, ev); });
    return opts;
}

bool RunTemporalGpuFrame(TemporalGpuHostEnv&   env,
                         Renderer&             renderer,
                         const char*           label,
                         uint64_t              view,
                         Image&                tgt,
                         Image&                fb,
                         uint32_t              w,
                         uint32_t              h,
                         bool                  en,
                         bool                  cut,
                         uint32_t              delta,
                         uint32_t              seed,
                         uint32_t              postBias,
                         ExpectedHistoryState* expState)
{
    const RenderInput   inputs[]{RenderInput::Bind("target", tgt),      RenderInput::Bind("fallback", fb),
                                 RenderInput::Bind("width", w),         RenderInput::Bind("height", h),
                                 RenderInput::Bind("enabled", en),      RenderInput::Bind("cut", cut),
                                 RenderInput::Bind("stepDelta", delta), RenderInput::Bind("seedValue", seed)};
    const RDGSubmission sub = renderer.Render(view, inputs);
    bool                res = Expect(sub.IsSubmitted() && renderer.Poll(true) && env.context.WaitForCompletion(sub), label);
    if (res && expState != nullptr)
    {
        const HeapVector<uint8_t> expected = expState->Advance(w, h, cut, delta, seed, postBias);
        HeapVector<uint8_t>       observed;
        res = Expect(ReadbackTextureRgba8(env.executor, env.context, tgt.Get(), w, h, observed), "Readback")
           && VerifyExactPixels(label, view, observed, expected, w, h);
    }
    return res;
}
} // namespace

int main(int argc, char** argv)
{
    RHIExecutionMode execMode     = RHIExecutionMode::eInline;
    bool             asyncCompute = false;
    bool             argsOk       = true;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--inline")
        {
            execMode = RHIExecutionMode::eInline;
        }
        else if (arg == "--threaded")
        {
            execMode = RHIExecutionMode::eThreaded;
        }
        else if (arg == "--async" && i + 1 < argc)
        {
            const std::string_view val(argv[++i]);
            asyncCompute = (val == "on" || val == "1" || val == "true");
        }
        else
        {
            argsOk = false;
        }
    }

    bool ok = Expect(argsOk, "CLI args parsed");
    if (ok)
    {
        RHIDeviceDesc deviceDesc;
        deviceDesc.SetValidationMode(RHIValidationMode::eRequested);
        RHIResult<DynamicRHI*> backend = CreateRHIChecked(deviceDesc);
        ok                             = ok && Expect(static_cast<bool>(backend), "Create Vulkan DynamicRHI");
        if (ok)
        {
            RHICommandListExecutor executor(backend.GetValue(), execMode);
            RDGContextOptions      ctxOpts;
            ctxOpts.asyncCompute = asyncCompute;
            RDGContext context(executor, ctxOpts);
            ok                    = ok && Expect(context.IsValid(), "Create valid RDGContext");

            const RHIGPUInfo& gpu = executor.QueryGPUInfo();
            std::printf("[TemporalGpu] mode=%s async_req=%s async_actual=%s gpu=%s\n",
                        execMode == RHIExecutionMode::eThreaded ? "threaded" : "inline", asyncCompute ? "on" : "off",
                        AsyncStatusName(context.GetAsyncComputeStatus()), gpu.deviceName.data());

            uint64_t                  stepHash  = 0u;
            uint64_t                  postHash  = 0u;
            const std::string         shaderDir = ZRL_TEMPORAL_SHADER_DIR;
            RHIResourcePtr<RHIShader> stepShader =
                LoadComputeShader(executor, shaderDir + "/TemporalStep.comp.spv", "TemporalStep", stepHash);
            RHIResourcePtr<RHIShader> postShader =
                LoadComputeShader(executor, shaderDir + "/TemporalPost.comp.spv", "TemporalPost", postHash);
            ok = ok && Expect(bool(stepShader) && bool(postShader), "Load TemporalStep and TemporalPost SPIR-V shaders");
            std::printf("[TemporalGpu] TemporalStep.spv hash=0x%016llx TemporalPost.spv hash=0x%016llx\n",
                        static_cast<unsigned long long>(stepHash), static_cast<unsigned long long>(postHash));

            if (ok)
            {
                PersistentHistoryStore store(executor, context);
                Compiler               compiler;
                RenderFeatureRegistry  registry;
                RenderFeatureType      keyedTextureInput = features::TextureInput::Type();
                keyedTextureInput.historyKey             = "TextureInput.v1";
                ok                                       = ok
                                                        && Expect(registry.Register(std::move(keyedTextureInput)) && features::RegisterCopyTexture(registry),
                                                                  "Register keyed TextureInput and CopyTexture");

                HeapVector<HistoryEventInfo> events;
                TemporalGpuHostEnv           hostEnv{executor, context, gpu, store, stepShader, postShader, events};

                // =========================================================================
                // SCENARIO 1: Two views + repeated instances + multiple frames in flight
                // =========================================================================
                {
                    const CompileOptions opts =
                        BuildTemporalGpuOptions(hostEnv, true, 1u, HistoryExecutionMode::eStandalone, "gpu.dual.v1");
                    SourceInput         src{"dual_instance_temporal.zrl", MakeDualInstanceTemporalZrl()};
                    const CompileResult compiled = compiler.Compile(src, registry, {}, opts);
                    ok                           = ok && Expect(compiled.Succeeded(), "Compile DualInstanceTemporal.zrl");

                    Renderer renderer(context);
                    ok               = ok
                                    && Expect(renderer.Configure(compiled.candidate) && renderer.AddView(101u) && renderer.AddView(202u),
                                              "Configure dual-instance renderer with views 101 & 202");

                    const uint32_t w = 8u;
                    const uint32_t h = 8u;
                    Image          v1A[3]{CreateRgba8Texture(executor, w, h), CreateRgba8Texture(executor, w, h),
                                          CreateRgba8Texture(executor, w, h)};
                    Image          v1B[3]{CreateRgba8Texture(executor, w, h), CreateRgba8Texture(executor, w, h),
                                          CreateRgba8Texture(executor, w, h)};
                    Image          v2A = CreateRgba8Texture(executor, w, h);
                    Image          v2B = CreateRgba8Texture(executor, w, h);

                    ExpectedHistoryState expV1First, expV1Second, expV2First, expV2Second;
                    HeapVector<uint8_t>  expOutV1A[3];
                    HeapVector<uint8_t>  expOutV1B[3];
                    RDGSubmission        subs[3];

                    // Submit 3 consecutive frames in flight for view 101 WITHOUT waiting between them!
                    for (uint32_t f = 0u; f < 3u; ++f)
                    {
                        bool              cutA = false, cutB = false;
                        uint32_t          dA = 5u + f, dB = 11u + f, sA = 10u, sB = 40u;
                        const RenderInput inputs[]{RenderInput::Bind("targetA", v1A[f]), RenderInput::Bind("targetB", v1B[f]),
                                                   RenderInput::Bind("width", w),        RenderInput::Bind("height", h),
                                                   RenderInput::Bind("cutA", cutA),      RenderInput::Bind("cutB", cutB),
                                                   RenderInput::Bind("deltaA", dA),      RenderInput::Bind("deltaB", dB),
                                                   RenderInput::Bind("seedA", sA),       RenderInput::Bind("seedB", sB)};
                        subs[f]      = renderer.Render(101u, inputs);
                        ok           = ok && Expect(subs[f].IsSubmitted(), "Dual-instance view 101 in-flight frame submitted");
                        expOutV1A[f] = expV1First.Advance(w, h, false, dA, sA, 0u);
                        expOutV1B[f] = expV1Second.Advance(w, h, false, dB, sB, 0u);
                    }

                    // Also submit view 202 with distinct seeds/deltas while view 101 is in flight.
                    RDGSubmission       subV2;
                    HeapVector<uint8_t> expOutV2A, expOutV2B;
                    {
                        bool              cutA = false, cutB = false;
                        uint32_t          dA = 3u, dB = 19u, sA = 100u, sB = 200u;
                        const RenderInput inputs[]{RenderInput::Bind("targetA", v2A), RenderInput::Bind("targetB", v2B),
                                                   RenderInput::Bind("width", w),     RenderInput::Bind("height", h),
                                                   RenderInput::Bind("cutA", cutA),   RenderInput::Bind("cutB", cutB),
                                                   RenderInput::Bind("deltaA", dA),   RenderInput::Bind("deltaB", dB),
                                                   RenderInput::Bind("seedA", sA),    RenderInput::Bind("seedB", sB)};
                        subV2     = renderer.Render(202u, inputs);
                        ok        = ok && Expect(subV2.IsSubmitted(), "Dual-instance view 202 frame submitted");
                        expOutV2A = expV2First.Advance(w, h, false, dA, sA, 0u);
                        expOutV2B = expV2Second.Advance(w, h, false, dB, sB, 0u);
                    }

                    ok = ok && Expect(renderer.Poll(true), "Drain pending CPU handoffs");
                    for (uint32_t f = 0u; f < 3u; ++f)
                    {
                        ok = ok && Expect(context.WaitForCompletion(subs[f]), "Wait for view 101 frame GPU completion");
                        HeapVector<uint8_t> obsA, obsB;
                        ok = ok && Expect(ReadbackTextureRgba8(executor, context, v1A[f].Get(), w, h, obsA), "Readback v1A");
                        ok = ok && Expect(ReadbackTextureRgba8(executor, context, v1B[f].Get(), w, h, obsB), "Readback v1B");
                        ok = ok && VerifyExactPixels("DualV1.First", 101u, obsA, expOutV1A[f], w, h);
                        ok = ok && VerifyExactPixels("DualV1.Second", 101u, obsB, expOutV1B[f], w, h);
                    }
                    ok = ok && Expect(context.WaitForCompletion(subV2), "Wait for view 202 GPU completion");
                    {
                        HeapVector<uint8_t> obsA, obsB;
                        ok = ok && Expect(ReadbackTextureRgba8(executor, context, v2A.Get(), w, h, obsA), "Readback v2A");
                        ok = ok && Expect(ReadbackTextureRgba8(executor, context, v2B.Get(), w, h, obsB), "Readback v2B");
                        ok = ok && VerifyExactPixels("DualV2.First", 202u, obsA, expOutV2A, w, h);
                        ok = ok && VerifyExactPixels("DualV2.Second", 202u, obsB, expOutV2B, w, h);
                    }

                    // After all 3 frames completed on GPU, frame 4 on view 101 must safely reuse a retired slot!
                    {
                        const size_t        prevEventCount = events.size();
                        bool                cutA = false, cutB = false;
                        uint32_t            dA = 7u, dB = 9u, sA = 10u, sB = 40u;
                        const RenderInput   inputs[]{RenderInput::Bind("targetA", v1A[0]), RenderInput::Bind("targetB", v1B[0]),
                                                     RenderInput::Bind("width", w),        RenderInput::Bind("height", h),
                                                     RenderInput::Bind("cutA", cutA),      RenderInput::Bind("cutB", cutB),
                                                     RenderInput::Bind("deltaA", dA),      RenderInput::Bind("deltaB", dB),
                                                     RenderInput::Bind("seedA", sA),       RenderInput::Bind("seedB", sB)};
                        const RDGSubmission sub4 = renderer.Render(101u, inputs);
                        ok                       = ok
                                                && Expect(sub4.IsSubmitted() && renderer.Poll(true) && context.WaitForCompletion(sub4),
                                                          "View 101 F4 after GPU retirement");
                        bool sawReuse            = false;
                        for (size_t i = prevEventCount; i < events.size(); ++i)
                        {
                            if (events[i].event == RenderEvent::eAccepted && events[i].reusedNextSlot)
                            {
                                sawReuse = true;
                            }
                        }
                        ok = ok && Expect(sawReuse, "Retired persistent slot safely reused after GPU completion");
                        const HeapVector<uint8_t> expA4 = expV1First.Advance(w, h, false, dA, sA, 0u);
                        HeapVector<uint8_t>       obsA4;
                        ok =
                            ok && Expect(ReadbackTextureRgba8(executor, context, v1A[0].Get(), w, h, obsA4), "Readback v1A F4");
                        ok = ok && VerifyExactPixels("DualV1.First.ReusedSlot", 101u, obsA4, expA4, w, h);
                    }
                }

                // =========================================================================
                // SCENARIO 2 & 3: TemporalAccum.zrl — Prepare, Bypass, Cut, Resize,
                // Compatible & Incompatible Live Edits, Fresh Default, View Destruction
                // =========================================================================
                {
                    events.clear();
                    const CompileOptions reuseOpts =
                        BuildTemporalGpuOptions(hostEnv, true, 1u, HistoryExecutionMode::eStandalone, "gpu.live.v1");
                    const CompileResult fileCompiled = compiler.CompileFile(
                        ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, reuseOpts);
                    ok = ok && Expect(fileCompiled.Succeeded(), "Compile Examples/TemporalHost/TemporalAccum.zrl on GPU");

                    Renderer renderer(context);
                    ok             = ok
                                  && Expect(renderer.Configure(fileCompiled.candidate) && renderer.AddView(101u) && renderer.AddView(202u),
                                            "Configure TemporalAccumDemo renderer");

                    Image tgt8A    = CreateRgba8Texture(executor, 8u, 8u);
                    Image tgt8B    = CreateRgba8Texture(executor, 8u, 8u);
                    Image fb8      = CreateRgba8Texture(executor, 8u, 8u);
                    Image tgt12x10 = CreateRgba8Texture(executor, 12u, 10u);
                    Image fb12x10  = CreateRgba8Texture(executor, 12u, 10u);
                    ok             = ok
                                  && Expect(ClearTextureSolid(executor, context, fb8.Get(), Color(0.2f, 0.4f, 0.6f, 1.0f)),
                                            "Seed fallback 8x8 texture");
                    ok             = ok
                                  && Expect(ClearTextureSolid(executor, context, fb12x10.Get(), Color(0.2f, 0.4f, 0.6f, 1.0f)),
                                            "Seed fallback 12x10 texture");

                    ExpectedHistoryState exp101, exp202;

                    // F1 & F2 on both views
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V101.F1.Init", 101u, tgt8A, fb8, 8u, 8u, true, false, 5u, 10u,
                                             0u, &exp101);
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V202.F1.Init", 202u, tgt8B, fb8, 8u, 8u, true, false, 9u, 50u,
                                             0u, &exp202);
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V101.F2.Valid", 101u, tgt8A, fb8, 8u, 8u, true, false, 5u, 10u,
                                             0u, &exp101);

                    // Prepare on view 101 -> eDiscarded, must NOT advance!
                    {
                        uint32_t          w = 8u, h = 8u, delta = 5u, seed = 10u;
                        bool              en = true, cut = false;
                        const RenderInput inputs[]{RenderInput::Bind("target", tgt8A),    RenderInput::Bind("fallback", fb8),
                                                   RenderInput::Bind("width", w),         RenderInput::Bind("height", h),
                                                   RenderInput::Bind("enabled", en),      RenderInput::Bind("cut", cut),
                                                   RenderInput::Bind("stepDelta", delta), RenderInput::Bind("seedValue", seed)};
                        ok = ok && Expect(renderer.Prepare(101u, inputs), "GPU Prepare view 101");
                        ok = ok
                          && Expect(!events.empty() && events.back().event == RenderEvent::eDiscarded,
                                    "GPU Prepare emits eDiscarded");
                    }

                    // Bypass on view 101 -> zero OnSubmission, outputs fallback color, must NOT advance!
                    {
                        const size_t beforeEvents = events.size();
                        ok                        = ok
                                                 && RunTemporalGpuFrame(hostEnv, renderer, "V101.Bypass", 101u, tgt8A, fb8, 8u, 8u, false, false, 5u,
                                                                        10u, 0u, nullptr);
                        ok = ok && Expect(events.size() == beforeEvents, "GPU Bypass emits zero history events");
                    }

                    // F3 on view 101 -> continues cleanly from F2 (G==3, A==255)!
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V101.F3.AfterPrepareAndBypass", 101u, tgt8A, fb8, 8u, 8u, true,
                                             false, 5u, 10u, 0u, &exp101);

                    // Camera cut on view 101 -> invalid path (G==1, A==128), view 202 unaffected!
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V101.F4.CameraCut", 101u, tgt8A, fb8, 8u, 8u, true, true, 5u,
                                             77u, 0u, &exp101);
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V101.F5.PostCutValid", 101u, tgt8A, fb8, 8u, 8u, true, false,
                                             5u, 77u, 0u, &exp101);
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V202.F2.IsolatedFromV101Cut", 202u, tgt8B, fb8, 8u, 8u, true,
                                             false, 9u, 50u, 0u, &exp202);

                    // Resize on view 101 (8x8 -> 12x10) -> invalid path (G==1, A==128), then valid (G==2, A==255)!
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V101.F6.Resize12x10", 101u, tgt12x10, fb12x10, 12u, 10u, true,
                                             false, 4u, 33u, 0u, &exp101);
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V101.F7.Resize12x10Valid", 101u, tgt12x10, fb12x10, 12u, 10u,
                                             true, false, 4u, 33u, 0u, &exp101);

                    // Failed live edit leaves both views intact!
                    {
                        SourceInput         badSrc{"bad_edit.zrl", "pipeline Broken { step X: UnknownFeature {} }"};
                        const CompileResult badRes = compiler.Compile(badSrc, registry, {}, reuseOpts);
                        ok                         = ok && Expect(!badRes.Succeeded(), "Invalid live edit fails compilation");
                        ok                         = ok
                                                  && RunTemporalGpuFrame(hostEnv, renderer, "V101.F8.AfterFailedEdit", 101u, tgt12x10, fb12x10, 12u,
                                                                         10u, true, false, 4u, 33u, 0u, &exp101);
                    }

                    // Compatible live edit: change downstream Post bias=13 and reorder inputs -> BOTH views KEEP history!
                    {
                        SourceInput         compatSrc{"compat_edit.zrl", MakeEditableTemporalZrl(13u, true, 0u)};
                        const CompileResult compatRes = compiler.Compile(compatSrc, registry, {}, reuseOpts);
                        ok                            = ok
                                                     && Expect(compatRes.Succeeded() && renderer.Configure(compatRes.candidate),
                                                               "Compatible live edit compiles and configures");
                        ok                            = ok
                                                     && RunTemporalGpuFrame(hostEnv, renderer, "V101.F9.CompatEditPreserved", 101u, tgt12x10, fb12x10, 12u,
                                                                            10u, true, false, 4u, 33u, 13u, &exp101);
                        ok                            = ok
                                                     && RunTemporalGpuFrame(hostEnv, renderer, "V202.F3.CompatEditPreserved", 202u, tgt8B, fb8, 8u, 8u,
                                                                            true, false, 9u, 50u, 13u, &exp202);
                    }

                    // Incompatible live edit (program revision bump -> new historyKey): resets BOTH views!
                    {
                        const CompileOptions rev2Opts =
                            BuildTemporalGpuOptions(hostEnv, true, 2u, HistoryExecutionMode::eStandalone, "gpu.live.v1");
                        SourceInput         incompatSrc{"incompat_rev2.zrl", MakeEditableTemporalZrl(0u, false, 0u)};
                        const CompileResult incompatRes = compiler.Compile(incompatSrc, registry, {}, rev2Opts);
                        ok                              = ok
                                                       && Expect(incompatRes.Succeeded() && renderer.Configure(incompatRes.candidate),
                                                                 "Incompatible revision-bump edit configures");
                        exp101.Reset();
                        exp202.Reset();
                        ok = ok
                          && RunTemporalGpuFrame(hostEnv, renderer, "V101.F10.IncompatReset", 101u, tgt8A, fb8, 8u, 8u, true,
                                                 false, 6u, 15u, 0u, &exp101);
                        ok = ok
                          && RunTemporalGpuFrame(hostEnv, renderer, "V202.F4.IncompatReset", 202u, tgt8B, fb8, 8u, 8u, true,
                                                 false, 8u, 25u, 0u, &exp202);
                    }

                    // Fresh default live edit (allowHistoryReuse=false -> empty historyKey): resets history!
                    {
                        const CompileOptions freshOpts =
                            BuildTemporalGpuOptions(hostEnv, false, 2u, HistoryExecutionMode::eStandalone, "gpu.live.v1");
                        SourceInput         freshSrc{"fresh_default.zrl", MakeEditableTemporalZrl(0u, false, 0u)};
                        const CompileResult freshRes = compiler.Compile(freshSrc, registry, {}, freshOpts);
                        ok                           = ok
                                                    && Expect(freshRes.Succeeded() && renderer.Configure(freshRes.candidate),
                                                              "Fresh-default edit configures");
                        exp101.Reset();
                        exp202.Reset();
                        ok = ok
                          && RunTemporalGpuFrame(hostEnv, renderer, "V101.F11.FreshDefaultReset", 101u, tgt8A, fb8, 8u, 8u,
                                                 true, false, 6u, 15u, 0u, &exp101);
                        ok = ok
                          && RunTemporalGpuFrame(hostEnv, renderer, "V202.F5.FreshDefaultReset", 202u, tgt8B, fb8, 8u, 8u, true,
                                                 false, 8u, 25u, 0u, &exp202);
                    }

                    // View destruction & recreation: destroy view 101 while view 202 continues untouched!
                    ok = ok && Expect(renderer.RemoveView(101u), "RemoveView(101) succeeds");
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V202.F6.AfterV101Removed", 202u, tgt8B, fb8, 8u, 8u, true,
                                             false, 8u, 25u, 0u, &exp202);
                    ok = ok && Expect(renderer.AddView(101u), "Re-add view 101");
                    exp101.Reset();
                    ok = ok
                      && RunTemporalGpuFrame(hostEnv, renderer, "V101.ReaddedFresh", 101u, tgt8A, fb8, 8u, 8u, true, false, 6u,
                                             15u, 0u, &exp101);
                }

                // =========================================================================
                // SCENARIO 4: Embedded Renderer::Build (reject automatic, support host-managed)
                // =========================================================================
                {
                    events.clear();
                    Image tgt           = CreateRgba8Texture(executor, 8u, 8u);
                    Image fb            = CreateRgba8Texture(executor, 8u, 8u);
                    ok                  = ok
                                       && Expect(ClearTextureSolid(executor, context, fb.Get(), Color(0.1f, 0.2f, 0.3f, 1.0f)),
                                                 "Seed embedded fallback");

                    uint32_t          w = 8u, h = 8u, delta = 7u, seed = 21u;
                    bool              en = true, cut = false;
                    const RenderInput inputs[]{RenderInput::Bind("target", tgt),      RenderInput::Bind("fallback", fb),
                                               RenderInput::Bind("width", w),         RenderInput::Bind("height", h),
                                               RenderInput::Bind("enabled", en),      RenderInput::Bind("cut", cut),
                                               RenderInput::Bind("stepDelta", delta), RenderInput::Bind("seedValue", seed)};

                    // 4a. Automatic eStandalone rejected BEFORE recording any pass in embedded Renderer::Build!
                    {
                        const CompileOptions autoOpts =
                            BuildTemporalGpuOptions(hostEnv, false, 1u, HistoryExecutionMode::eStandalone, "gpu.embed.auto");
                        const CompileResult autoRes = compiler.CompileFile(
                            ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, autoOpts);
                        Renderer renderer(context);
                        ok = ok
                          && Expect(autoRes.Succeeded() && renderer.Configure(autoRes.candidate) && renderer.AddView(55u),
                                    "Configure embedded auto-reject test");
                        RenderGraph hostGraph(context, "GpuEmbeddedReject");
                        ok = ok && Expect(hostGraph.Begin(), "Begin GpuEmbeddedReject");
                        ok = ok
                          && Expect(!renderer.Build(hostGraph, 55u, inputs),
                                    "GPU embedded Renderer::Build rejects automatic history");
                        ok = ok
                          && Expect(hostGraph.GetResult().code == RDGErrorCode::eLifecycle
                                        && hostGraph.GetCompileStats().passCount == 0u,
                                    "GPU embedded rejection fails before recording with eLifecycle");
                        hostGraph.Reset();
                    }

                    // 4b. Host-managed eHostManaged embedded Renderer::Build on real GPU!
                    {
                        const CompileOptions hmOpts =
                            BuildTemporalGpuOptions(hostEnv, false, 1u, HistoryExecutionMode::eHostManaged, "gpu.embed.hm");
                        const CompileResult hmRes = compiler.CompileFile(
                            ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, hmOpts);
                        Renderer renderer(context);
                        ok = ok
                          && Expect(hmRes.Succeeded() && renderer.Configure(hmRes.candidate) && renderer.AddView(66u),
                                    "Configure embedded host-managed renderer");

                        RenderGraph          hostGraph(context, "GpuEmbeddedHostManaged");
                        ExpectedHistoryState expHm;

                        // Host Prepare + DiscardHostBuild -> eDiscarded, no advance!
                        ok = ok
                          && Expect(hostGraph.Begin() && renderer.Build(hostGraph, 66u, inputs) && hostGraph.End()
                                        && context.Prepare(hostGraph),
                                    "GPU embedded host-managed Build + Prepare");
                        store.DiscardHostBuild();
                        hostGraph.Reset();
                        ok = ok
                          && Expect(!events.empty() && events.back().event == RenderEvent::eDiscarded,
                                    "GPU embedded host-managed Prepare emits eDiscarded");

                        // Host F1 (init), F2 (valid), F3 (camera cut)!
                        for (uint32_t stepIdx = 0u; stepIdx < 3u; ++stepIdx)
                        {
                            cut = (stepIdx == 2u);
                            const RenderInput fIn[]{
                                RenderInput::Bind("target", tgt),      RenderInput::Bind("fallback", fb),
                                RenderInput::Bind("width", w),         RenderInput::Bind("height", h),
                                RenderInput::Bind("enabled", en),      RenderInput::Bind("cut", cut),
                                RenderInput::Bind("stepDelta", delta), RenderInput::Bind("seedValue", seed)};
                            const bool built = hostGraph.Begin() && renderer.Build(hostGraph, 66u, fIn) && hostGraph.End();
                            ok               = ok && Expect(built, "GPU embedded host-managed Build+End");
                            if (built)
                            {
                                const RDGSubmission sub = context.Submit(hostGraph);
                                store.OnHostSubmitted(sub);
                                hostGraph.Reset();
                                ok                              = ok
                                                               && Expect(sub.IsSubmitted() && store.PollHostSubmissions(true)
                                                                             && context.WaitForCompletion(sub),
                                                                         "GPU embedded host-managed Submit+Poll+Wait");
                                const HeapVector<uint8_t> expPx = expHm.Advance(w, h, cut, delta, seed, 0u);
                                HeapVector<uint8_t>       obsPx;
                                ok              = ok
                                               && Expect(ReadbackTextureRgba8(executor, context, tgt.Get(), w, h, obsPx),
                                                         "Readback embedded host-managed target");
                                const char* lbl = (stepIdx == 0u) ? "EmbeddedHM.F1.Init"
                                                : (stepIdx == 1u) ? "EmbeddedHM.F2.Valid"
                                                                  : "EmbeddedHM.F3.Cut";
                                ok              = ok && VerifyExactPixels(lbl, 66u, obsPx, expPx, w, h);
                            }
                            else
                            {
                                store.DiscardHostBuild();
                                hostGraph.Reset();
                            }
                        }
                    }
                }

                // Final GPU drain and retirement check: zero leaked/dangling persistent textures!
                executor.WaitDeviceIdle();
                context.Poll(true);
                store.ReclaimRetired();
                std::printf("[TemporalGpu:Teardown] totalAllocated=%llu totalReclaimed=%llu liveDeferred=%zu\n",
                            static_cast<unsigned long long>(store.TotalAllocatedTextures()),
                            static_cast<unsigned long long>(store.TotalReclaimedTextures()),
                            store.LiveDeferredRetirementCount());
                ok = ok
                  && Expect(store.LiveDeferredRetirementCount() == 0u
                                && store.TotalAllocatedTextures() == store.TotalReclaimedTextures(),
                            "All allocated persistent history textures cleanly retired and reclaimed at teardown");
            }
        }
    }

    if (ok)
    {
        std::printf("ZenRenderLangTemporalGpuTests PASSED\n");
    }
    return ok ? 0 : 1;
}
