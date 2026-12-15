#include "ZenRenderLang/Compiler.h"
#include <ZenRender/Features/CopyTexture.h>
#include <ZenRender/RDG/RDGDebugSnapshot.h>
#include <ZenRender/Renderer/Renderer.h>
#include <ZenRHI/RHICommandListExecutor.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <Windows.h>
#endif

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

const char* NodeTypeName(RDGNodeType type)
{
    const char* name = "None";
    switch (type)
    {
        case RDGNodeType::eGraphicsPass: name = "Graphics"; break;
        case RDGNodeType::eComputePass: name = "Compute"; break;
        case RDGNodeType::eTransferPass: name = "Transfer"; break;
        case RDGNodeType::eRayTracingPass: name = "RayTracing"; break;
        default: break;
    }
    return name;
}

uint64_t HashBytesFnv1a(std::span<const uint8_t> bytes)
{
    uint64_t fnv = 14695981039346656037ull;
    for (const uint8_t b : bytes)
    {
        fnv ^= static_cast<uint64_t>(b);
        fnv *= 1099511628211ull;
    }
    return fnv;
}

bool LoadSpvBytes(const std::string& spvPath, HeapVector<uint8_t>& outBytes)
{
    bool                 ok = false;
    std::ifstream        input(spvPath, std::ios::binary | std::ios::ate);
    const std::streamoff size = input ? static_cast<std::streamoff>(input.tellg()) : 0;
    if (size > 0 && size <= 1024 * 1024 && (size % static_cast<std::streamoff>(sizeof(uint32_t))) == 0)
    {
        outBytes.resize(static_cast<size_t>(size));
        input.seekg(0);
        ok = static_cast<bool>(input.read(reinterpret_cast<char*>(outBytes.data()), size));
    }
    return ok;
}

RHIResourcePtr<RHIShader> LoadComputeShader(RHICommandListExecutor& executor,
                                            const std::string&      spvPath,
                                            std::string_view        name,
                                            uint64_t&               outHash)
{
    RHIResourcePtr<RHIShader> shader;
    HeapVector<uint8_t>       bytes;
    outHash = 0u;
    if (LoadSpvBytes(spvPath, bytes))
    {
        outHash = HashBytesFnv1a({bytes.data(), bytes.size()});
        RHIShaderCreateInfo info{};
        info.name  = std::string(name);
        info.spirv = MakeRefCountPtr<RHIShaderGroupSPIRV>();
        info.spirv->AppendStageSPIRV(RHIShaderStage::eCompute, {bytes.data(), bytes.size()});
        info.stageFlags.SetFlag(RHIShaderStageFlagBits::eCompute);
        shader = RHIResourcePtr<RHIShader>::Adopt(executor.CreateShader(info));
    }
    return shader;
}

RHIResourcePtr<RHIShader> LoadGraphicsShader(RHICommandListExecutor& executor,
                                             const std::string&      vertSpvPath,
                                             const std::string&      fragSpvPath,
                                             std::string_view        name,
                                             uint64_t&               outHash)
{
    RHIResourcePtr<RHIShader> shader;
    HeapVector<uint8_t>       vertBytes;
    HeapVector<uint8_t>       fragBytes;
    outHash = 0u;
    if (LoadSpvBytes(vertSpvPath, vertBytes) && LoadSpvBytes(fragSpvPath, fragBytes))
    {
        outHash = HashBytesFnv1a({vertBytes.data(), vertBytes.size()})
                ^ (HashBytesFnv1a({fragBytes.data(), fragBytes.size()}) * 1099511628211ull);
        RHIShaderCreateInfo info{};
        info.name  = std::string(name);
        info.spirv = MakeRefCountPtr<RHIShaderGroupSPIRV>();
        info.spirv->AppendStageSPIRV(RHIShaderStage::eVertex, {vertBytes.data(), vertBytes.size()});
        info.spirv->AppendStageSPIRV(RHIShaderStage::eFragment, {fragBytes.data(), fragBytes.size()});
        info.stageFlags.SetFlags(RHIShaderStageFlagBits::eVertex, RHIShaderStageFlagBits::eFragment);
        shader = RHIResourcePtr<RHIShader>::Adopt(executor.CreateShader(info));
    }
    return shader;
}

Image CreateColorTarget(RHICommandListExecutor&           executor,
                        uint32_t                          width,
                        uint32_t                          height,
                        DataFormat                        format,
                        RHIFlags<RHITextureUsageFlagBits> usage,
                        std::string_view                  tag)
{
    RHITextureCreateInfo desc{};
    desc.type       = RHITextureType::e2D;
    desc.format     = format;
    desc.width      = width;
    desc.height     = height;
    desc.usageFlags = usage;
    desc.tag        = std::string(tag);
    return Image::Adopt(executor.CreateTexture(desc));
}

bool ClearTextureSolid(RHICommandListExecutor& executor, RDGContext& context, RHITexture* texture, const Color& color)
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

bool ReadbackTextureRgba8(RHICommandListExecutor& executor,
                          RDGContext&             context,
                          RHITexture*             texture,
                          uint32_t                width,
                          uint32_t                height,
                          RHITextureUsage         currentUsage,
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
            toSrc.oldUsage         = currentUsage;
            toSrc.newUsage         = RHITextureUsage::eTransferSrc;
            toSrc.oldAccessMode    = RHIAccessMode::eReadWrite;
            toSrc.newAccessMode    = RHIAccessMode::eRead;
            toSrc.subResourceRange = RHITextureSubresourceRange::Color();
            list->AddTransitions(RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eAllCommands),
                                 RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTransfer), {}, {},
                                 std::span<RHITextureTransition>(&toSrc, 1));

            RHIBufferTextureCopyRegion region{};
            region.bufferOffset = 0u;
            region.textureSubresources.aspect.SetFlag(RHITextureAspectFlagBits::eColor);
            region.textureOffset = {0, 0, 0};
            region.textureSize   = {static_cast<int32_t>(width), static_cast<int32_t>(height), 1};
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

bool CompareByteImagesExact(const HeapVector<uint8_t>& actual, const HeapVector<uint8_t>& expected, const char* label)
{
    bool ok = (actual.size() == expected.size() && !actual.empty());
    if (ok)
    {
        size_t firstDiff = 0u;
        size_t diffCount = 0u;
        for (size_t i = 0u; i < actual.size(); ++i)
        {
            if (actual[i] != expected[i])
            {
                if (diffCount == 0u)
                {
                    firstDiff = i;
                }
                ++diffCount;
            }
        }
        if (diffCount > 0u)
        {
            std::fprintf(stderr, "FAILED [%s]: %zu byte diffs (first at byte %zu: actual=%u expected=%u)\n", label, diffCount,
                         firstDiff, actual[firstDiff], expected[firstDiff]);
            ok = false;
        }
        else
        {
            const uint64_t hash = HashBytesFnv1a({actual.data(), actual.size()});
            std::printf("[Pixels:%s] bytes=%zu fnv=0x%016llx exact_match=true\n", label, actual.size(),
                        static_cast<unsigned long long>(hash));
        }
    }
    else
    {
        std::fprintf(stderr, "FAILED [%s]: image byte size mismatch (actual=%zu expected=%zu)\n", label, actual.size(),
                     expected.size());
    }
    return ok;
}

struct NormalizedPass
{
    int32_t               originalId{-1};
    uint32_t              order{0u};
    std::string           name;
    std::string           feature;
    uint64_t              view{0u};
    RDGNodeType           type{RDGNodeType::eNone};
    RHICommandContextType queue{RHICommandContextType::eGraphics};
    uint32_t              readVersions{0u};
    uint32_t              writeVersions{0u};
};

struct NormalizedEdge
{
    uint32_t            srcIdx{0u};
    uint32_t            dstIdx{0u};
    RDGDependencyReason reason{RDGDependencyReason::eVersionProducer};

    bool operator==(const NormalizedEdge&) const = default;
};

struct NormalizedRdg
{
    HeapVector<NormalizedPass>        passes;
    HeapVector<NormalizedEdge>        edges;
    HeapVector<RHICommandContextType> groupQueues;
    HeapVector<size_t>                groupPassCounts;
};

NormalizedRdg NormalizeLiveRdg(const RDGDebugSnapshot& snap)
{
    NormalizedRdg norm;
    for (const RDGDebugPass& p : snap.passes)
    {
        if (!p.live)
        {
            continue;
        }
        NormalizedPass np;
        np.originalId = p.id;
        np.order      = p.order;
        np.name       = p.name;
        np.feature    = p.featureInstance;
        np.view       = p.view;
        np.type       = p.type;
        np.queue      = p.queue;
        for (const RDGVersionAccess& v : p.versions)
        {
            if (v.writes)
            {
                ++np.writeVersions;
            }
            else
            {
                ++np.readVersions;
            }
        }
        norm.passes.push_back(std::move(np));
    }

    std::sort(norm.passes.begin(), norm.passes.end(),
              [](const NormalizedPass& a, const NormalizedPass& b) { return a.order < b.order; });

    for (const RDGDependency& dep : snap.dependencies)
    {
        uint32_t srcIdx = UINT32_MAX;
        uint32_t dstIdx = UINT32_MAX;
        for (size_t i = 0u; i < norm.passes.size(); ++i)
        {
            if (norm.passes[i].originalId == static_cast<int32_t>(dep.source))
            {
                srcIdx = static_cast<uint32_t>(i);
            }
            if (norm.passes[i].originalId == static_cast<int32_t>(dep.destination))
            {
                dstIdx = static_cast<uint32_t>(i);
            }
        }
        if (srcIdx != UINT32_MAX && dstIdx != UINT32_MAX)
        {
            norm.edges.push_back({srcIdx, dstIdx, dep.reason});
        }
    }

    std::sort(norm.edges.begin(), norm.edges.end(), [](const NormalizedEdge& a, const NormalizedEdge& b) {
        const bool less = (a.srcIdx != b.srcIdx)
                            ? (a.srcIdx < b.srcIdx)
                            : ((a.dstIdx != b.dstIdx) ? (a.dstIdx < b.dstIdx)
                                                      : (static_cast<uint32_t>(a.reason) < static_cast<uint32_t>(b.reason)));
        return less;
    });

    for (const RDGSubmissionGroup& grp : snap.groups)
    {
        norm.groupQueues.push_back(grp.queue);
        norm.groupPassCounts.push_back(grp.passes.size());
    }
    return norm;
}

bool CompareNormalizedRdgExact(const RDGDebugSnapshot& zrl, const RDGDebugSnapshot& ref, const char* label)
{
    bool ok = zrl.accepted && ref.accepted;
    if (ok)
    {
        const NormalizedRdg nz = NormalizeLiveRdg(zrl);
        const NormalizedRdg nr = NormalizeLiveRdg(ref);

        ok                     = (nz.passes.size() == nr.passes.size()) && (nz.edges.size() == nr.edges.size())
                              && (nz.groupQueues.size() == nr.groupQueues.size());
        for (size_t i = 0u; ok && i < nz.passes.size(); ++i)
        {
            const NormalizedPass& a = nz.passes[i];
            const NormalizedPass& b = nr.passes[i];
            ok = (a.name == b.name && a.feature == b.feature && a.view == b.view && a.type == b.type && a.queue == b.queue
                  && a.readVersions == b.readVersions && a.writeVersions == b.writeVersions);
        }
        for (size_t i = 0u; ok && i < nz.edges.size(); ++i)
        {
            ok = (nz.edges[i] == nr.edges[i]);
        }
        for (size_t i = 0u; ok && i < nz.groupQueues.size(); ++i)
        {
            ok = (nz.groupQueues[i] == nr.groupQueues[i] && nz.groupPassCounts[i] == nr.groupPassCounts[i]);
        }

        std::printf("[RDG:%s] live_passes=%zu/%zu deps=%zu/%zu groups=%zu/%zu culled_zrl=%u match=%s\n", label,
                    nz.passes.size(), nr.passes.size(), nz.edges.size(), nr.edges.size(), nz.groupQueues.size(),
                    nr.groupQueues.size(), zrl.stats.culledPassCount, ok ? "true" : "false");
        if (!ok)
        {
            std::fprintf(stderr, "FAILED [%s]: normalized RDG mismatch between ZRL and native reference\n", label);
            for (size_t i = 0u; i < nz.passes.size(); ++i)
            {
                std::fprintf(stderr, "  ZRL[%zu] %s (%s) type=%s queue=%s r=%u w=%u\n", i, nz.passes[i].name.c_str(),
                             nz.passes[i].feature.c_str(), NodeTypeName(nz.passes[i].type), RHIQueueName(nz.passes[i].queue),
                             nz.passes[i].readVersions, nz.passes[i].writeVersions);
            }
            for (size_t i = 0u; i < nr.passes.size(); ++i)
            {
                std::fprintf(stderr, "  REF[%zu] %s (%s) type=%s queue=%s r=%u w=%u\n", i, nr.passes[i].name.c_str(),
                             nr.passes[i].feature.c_str(), NodeTypeName(nr.passes[i].type), RHIQueueName(nr.passes[i].queue),
                             nr.passes[i].readVersions, nr.passes[i].writeVersions);
            }
        }
    }
    return ok;
}

// Native reference helper matching Presentation.cpp exactly.
RDGGraphicsPassDesc MakeNativeFullscreenPass(NameID     name,
                                             RHIShader* shader,
                                             uint32_t   width,
                                             uint32_t   height,
                                             RDGTexture target,
                                             bool       allowCulling)
{
    RDGGraphicsPassDesc pass;
    pass.SetPassTag(name);
    pass.SetShader(shader);
    pass.allowCulling                               = allowCulling;
    pass.pipelineStates.rasterizationState.cullMode = RHIPolygonCullMode::eDisabled;
    pass.pipelineStates.depthStencilState =
        RHIGfxPipelineDepthStencilState::Create(false, false, RHIDepthCompareOperator::eAlways);
    pass.pipelineStates.colorBlendState.AddAttachment();
    pass.pipelineStates.dynamicStates.Enable(RHIDynamicState::eScissor, RHIDynamicState::eViewport);
    pass.SetRenderArea(0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height));
    pass.AddColorOutput(target, RHIRenderTargetLoadOp::eClear, RHIRenderTargetStoreOp::eStore, false);
    return pass;
}

struct GpuResources
{
    RHIResourcePtr<RHIShader>  gradient;
    RHIResourcePtr<RHIShader>  composite;
    RHIResourcePtr<RHIShader>  fillImageGuarded;
    RHIResourcePtr<RHISampler> linearClamp;
    RHIResourcePtr<RHISampler> nearestClamp;
    uint64_t                   gradientHash{0u};
    uint64_t                   compositeHash{0u};
    uint64_t                   fillHash{0u};
};

// Native C++ reference for PresentationOffscreen.zrl
class NativePresentationStages final : public RenderFeature
{
public:
    NativePresentationStages(RHIShader* grad, RHIShader* comp, RHISampler* samp) :
        m_gradient(grad), m_composite(comp), m_sampler(samp)
    {}

    static RenderFeatureType Type(RHIShader* grad, RHIShader* comp, RHISampler* samp)
    {
        return {"PresentationStages",
                {RenderPort::Host<RHIResourcePtr<RHITexture>>("target")},
                {RenderPort::Texture("color", DataFormat::eR8G8B8A8UNORM)},
                {},
                {},
                [grad, comp, samp](std::span<const RenderParameter>) -> UniquePtr<RenderFeature> {
                    return MakeUnique<NativePresentationStages>(grad, comp, samp);
                }};
    }

    bool Build(RenderBuild& build) override
    {
        const RHIResourcePtr<RHITexture>* target = build.Input<RHIResourcePtr<RHITexture>>("target");
        bool                              valid  = (target != nullptr && static_cast<bool>(*target));
        if (valid)
        {
            RDGResourceManager& resources = *build.Graph().GetResourceManager();
            RHITexture*         rawTarget = target->Get();
            const RDGTexture    dst       = resources.ImportTexture(rawTarget, RDGImportContents::eUndefined);
            const RDGTexture    dstW      = resources.CreateVersion(dst);

            RDGTextureDesc desc{};
            desc.name             = "gradientTex";
            desc.texFormat.width  = rawTarget->GetWidth();
            desc.texFormat.height = rawTarget->GetHeight();
            desc.texFormat.depth  = 1u;
            desc.texFormat.format = rawTarget->GetFormat();
            desc.usageFlags.SetFlags(RHITextureUsageFlagBits::eColorAttachment, RHITextureUsageFlagBits::eSampled);
            const RDGTexture gradW = resources.CreateVersion(resources.CreateTexture(desc));

            build.Graph()
                .AddGraphicsPass(
                    MakeNativeFullscreenPass("Gradient", m_gradient, desc.texFormat.width, desc.texFormat.height, gradW, true))
                .RecordPassCommands([](RDGPassCmdEncoder& enc) { enc.Draw(3u, 1u, 0u, 0u); });

            RDGGraphicsPassDesc compPass =
                MakeNativeFullscreenPass("Composite", m_composite, desc.texFormat.width, desc.texFormat.height, dstW, false);
            compPass.BindSampledTexture("gradient", m_sampler, gradW);
            build.Graph().AddGraphicsPass(std::move(compPass)).RecordPassCommands([](RDGPassCmdEncoder& enc) {
                enc.Draw(3u, 1u, 0u, 0u);
            });
            valid = build.Output("color", dstW);
        }
        return valid;
    }

private:
    RHIShader*  m_gradient{nullptr};
    RHIShader*  m_composite{nullptr};
    RHISampler* m_sampler{nullptr};
};

// Native C++ reference for ComputeFillImage
class NativeComputeFillImage final : public RenderFeature
{
public:
    explicit NativeComputeFillImage(RHIShader* fillShader) : m_fill(fillShader) {}

    static RenderFeatureType Type(RHIShader* fillShader)
    {
        RenderFeatureType ft{
            "ComputeFillImage",
            {RenderPort::Host<uint32_t>("width"), RenderPort::Host<uint32_t>("height"), RenderPort::Host<uint32_t>("bias")},
            {RenderPort::Texture("color", DataFormat::eR8G8B8A8UNORM)},
            {},
            {},
            [fillShader](std::span<const RenderParameter>) -> UniquePtr<RenderFeature> {
                return MakeUnique<NativeComputeFillImage>(fillShader);
            }};
        ft.allowCulling = true;
        return ft;
    }

    bool Build(RenderBuild& build) override
    {
        const uint32_t* w     = build.Input<uint32_t>("width");
        const uint32_t* h     = build.Input<uint32_t>("height");
        const uint32_t* bias  = build.Input<uint32_t>("bias");
        bool            valid = (w != nullptr && h != nullptr && bias != nullptr && *w > 0u && *h > 0u);
        if (valid)
        {
            RDGResourceManager& resources = *build.Graph().GetResourceManager();
            RDGTextureDesc      desc{};
            desc.name             = "filled";
            desc.texFormat.width  = *w;
            desc.texFormat.height = *h;
            desc.texFormat.depth  = 1u;
            desc.texFormat.format = DataFormat::eR8G8B8A8UNORM;
            desc.usageFlags.SetFlags(RHITextureUsageFlagBits::eStorage, RHITextureUsageFlagBits::eSampled,
                                     RHITextureUsageFlagBits::eTransferSrc);
            const RDGTexture filledW = resources.CreateVersion(resources.CreateTexture(desc));

            RDGComputePassDesc pass;
            pass.SetPassTag("Fill");
            pass.SetShader(m_fill);
            pass.allowCulling = true;
            pass.BindStorageImage("OutImage", filledW, RDGContentGuarantee::eFullWrite);
            const uint32_t biasVal = *bias;
            pass.BindValue("BiasParams", biasVal);
            const uint32_t gx = (*w + 7u) / 8u;
            const uint32_t gy = (*h + 7u) / 8u;
            build.Graph().AddComputePass(std::move(pass)).RecordPassCommands([gx, gy](RDGPassCmdEncoder& enc) {
                enc.Dispatch(gx, static_cast<int32_t>(gy), 1);
            });
            valid = build.Output("color", filledW);
        }
        return valid;
    }

private:
    RHIShader* m_fill{nullptr};
};

// Native C++ reference for SampledComposite
class NativeSampledComposite final : public RenderFeature
{
public:
    NativeSampledComposite(RHIShader* comp, RHISampler* samp) : m_composite(comp), m_sampler(samp) {}

    static RenderFeatureType Type(RHIShader* comp, RHISampler* samp)
    {
        RenderFeatureType ft{"SampledComposite",
                             {RenderPort::Texture("source", DataFormat::eR8G8B8A8UNORM)},
                             {RenderPort::Texture("color", DataFormat::eR8G8B8A8UNORM)},
                             {},
                             {},
                             [comp, samp](std::span<const RenderParameter>) -> UniquePtr<RenderFeature> {
                                 return MakeUnique<NativeSampledComposite>(comp, samp);
                             }};
        ft.allowCulling = true;
        return ft;
    }

    bool Build(RenderBuild& build) override
    {
        const RDGTexture src = build.Texture("source");
        RDGTextureDesc   srcDesc{};
        bool             valid = static_cast<bool>(src) && build.Graph().GetResourceManager()->GetTextureDesc(src, srcDesc);
        if (valid)
        {
            RDGResourceManager& resources = *build.Graph().GetResourceManager();
            RDGTextureDesc      desc{};
            desc.name             = "composited";
            desc.texFormat.width  = srcDesc.texFormat.width;
            desc.texFormat.height = srcDesc.texFormat.height;
            desc.texFormat.depth  = 1u;
            desc.texFormat.format = srcDesc.texFormat.format;
            desc.usageFlags.SetFlags(RHITextureUsageFlagBits::eColorAttachment, RHITextureUsageFlagBits::eSampled,
                                     RHITextureUsageFlagBits::eTransferSrc);
            const RDGTexture compW = resources.CreateVersion(resources.CreateTexture(desc));

            RDGGraphicsPassDesc pass =
                MakeNativeFullscreenPass("Composite", m_composite, desc.texFormat.width, desc.texFormat.height, compW, true);
            pass.BindSampledTexture("gradient", m_sampler, src);
            build.Graph().AddGraphicsPass(std::move(pass)).RecordPassCommands([](RDGPassCmdEncoder& enc) {
                enc.Draw(3u, 1u, 0u, 0u);
            });
            valid = build.Output("color", compW);
        }
        return valid;
    }

private:
    RHIShader*  m_composite{nullptr};
    RHISampler* m_sampler{nullptr};
};

CompileOptions BuildHostCompileOptions(const GpuResources& res, const RHIGPUInfo& gpuInfo, bool includeOfflineContracts)
{
    CompileOptions opts;
    opts.host.deviceLimits            = DeviceLimits::FromGPUInfo(gpuInfo);
    opts.host.requireProgramContracts = includeOfflineContracts;
    opts.host.queryGpuInfo            = [&gpuInfo]() -> const RHIGPUInfo* {
        return &gpuInfo;
    };
    opts.host.resolveShader = [&res](NameID name) -> RHIShader* {
        RHIShader*             found = nullptr;
        const std::string_view sv(name.CStr());
        if (sv == "Gradient")
        {
            found = res.gradient.Get();
        }
        else if (sv == "Composite")
        {
            found = res.composite.Get();
        }
        else if (sv == "FillImageGuarded")
        {
            found = res.fillImageGuarded.Get();
        }
        return found;
    };
    opts.host.resolveSampler = [&res](NameID name) -> RHISampler* {
        RHISampler*            found = nullptr;
        const std::string_view sv(name.CStr());
        if (sv == "LinearClamp")
        {
            found = res.linearClamp.Get();
        }
        else if (sv == "NearestClamp")
        {
            found = res.nearestClamp.Get();
        }
        return found;
    };

    if (includeOfflineContracts)
    {
        opts.host.samplers.push_back("LinearClamp");
        opts.host.samplers.push_back("NearestClamp");

        ProgramConstraints fullCoverageRaster;
        fullCoverageRaster.guaranteesFullRasterCoverage = true;

        ProgramContract gradC;
        if (ExtractProgramContractFromShader("Gradient", *res.gradient, fullCoverageRaster, gradC))
        {
            opts.host.programs.push_back(std::move(gradC));
        }

        ProgramContract compC;
        if (ExtractProgramContractFromShader("Composite", *res.composite, fullCoverageRaster, compC))
        {
            opts.host.programs.push_back(std::move(compC));
        }

        ProgramConstraints fillCons;
        fillCons.dispatchDomain = DispatchDomain::e2D;
        fillCons.boundsChecked  = true;
        fillCons.bindings.push_back({"OutImage", ProgramValueScalarKind::eAny, 0u, DataFormat::eR8G8B8A8UNORM});
        fillCons.bindings.push_back({"BiasParams", ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});
        ProgramContract fillC;
        if (ExtractProgramContractFromShader("FillImageGuarded", *res.fillImageGuarded, fillCons, fillC))
        {
            opts.host.programs.push_back(std::move(fillC));
        }
    }
    return opts;
}

#ifdef _WIN32
bool RunProcessCapture(const std::string& commandLine, int& outExitCode, std::string& outCombined)
{
    bool launched = false;
    outExitCode   = -1;
    outCombined.clear();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe   = nullptr;
    HANDLE writePipe  = nullptr;
    if (CreatePipe(&readPipe, &writePipe, &sa, 0) != 0)
    {
        SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOA si{};
        si.cb         = sizeof(si);
        si.dwFlags    = STARTF_USESTDHANDLES;
        si.hStdOutput = writePipe;
        si.hStdError  = writePipe;
        si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi{};
        std::string         mutableCmd = commandLine;
        if (CreateProcessA(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)
            != 0)
        {
            CloseHandle(writePipe);
            writePipe = nullptr;

            char  buffer[1024];
            DWORD bytesRead = 0u;
            while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) != 0 && bytesRead > 0u)
            {
                outCombined.append(buffer, bytesRead);
            }
            WaitForSingleObject(pi.hProcess, 60000);
            DWORD code = 1u;
            GetExitCodeProcess(pi.hProcess, &code);
            outExitCode = static_cast<int>(code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            launched = true;
        }
        if (writePipe != nullptr)
        {
            CloseHandle(writePipe);
        }
        CloseHandle(readPipe);
    }
    return launched;
}
#endif

bool RunExpectedRuntimeFailure(const Compiler&              compiler,
                               const RenderFeatureRegistry& hostRegistry,
                               RHICommandListExecutor&      executor,
                               RDGContext&                  context,
                               uint64_t&                    frameNo,
                               const char*                  label,
                               const CompileOptions&        customOpts,
                               std::string_view             src,
                               Image&                       target)
{
    bool                caseOk = false;
    const CompileResult cr     = compiler.Compile({"neg_runtime.zrl", std::string(src)}, hostRegistry, {}, customOpts);
    if (Expect(cr.Succeeded(), label))
    {
        Renderer r(context);
        if (Expect(r.Configure(cr.candidate) && r.AddView(40u), label))
        {
            const RenderInput inputs[]{RenderInput::Bind("target", target)};
            context.SetFrameNumber(frameNo++);
            executor.BeginFrame();
            const RDGSubmission sub = r.Render(40u, inputs);
            executor.EndFrame();
            caseOk = Expect(!sub.IsSubmitted(), label);
        }
    }
    return caseOk;
}

bool RunSuite(RHIExecutionMode mode, bool asyncOn)
{
    bool ok = false;

    RHIDeviceDesc deviceDesc;
    deviceDesc.SetValidationMode(RHIValidationMode::eRequested);
    RHIResult<DynamicRHI*> backend = CreateRHIChecked(deviceDesc);
    if (Expect(static_cast<bool>(backend), "CreateRHIChecked(Vulkan, validation=requested) succeeded"))
    {
        RHICommandListExecutor executor(backend.GetValue(), mode);
        RDGContextOptions      ctxOpts;
        ctxOpts.asyncCompute = asyncOn;
        RDGContext context(executor, ctxOpts);

        const RHIGPUInfo&        gpuInfo     = executor.QueryGPUInfo();
        const AsyncComputeStatus asyncStatus = context.GetAsyncComputeStatus();
        std::printf("[Env] backend=%.*s device=%s requested_mode=%s actual_mode=%s requested_async=%s actual_async=%s "
                    "validation=requested\n",
                    static_cast<int>(executor.GetName().size()), executor.GetName().data(), gpuInfo.deviceName.data(),
                    mode == RHIExecutionMode::eThreaded ? "threaded" : "inline",
                    executor.GetRuntime().thread.IsThreaded() ? "threaded" : "inline", asyncOn ? "on" : "off",
                    AsyncStatusName(asyncStatus));

        const std::string shaderDir(ZRL_RASTER_SHADER_DIR);
        GpuResources      res;
        res.gradient  = LoadGraphicsShader(executor, shaderDir + "/Fullscreen.vert.spv", shaderDir + "/Gradient.frag.spv",
                                           "Gradient", res.gradientHash);
        res.composite = LoadGraphicsShader(executor, shaderDir + "/Fullscreen.vert.spv", shaderDir + "/Composite.frag.spv",
                                           "Composite", res.compositeHash);
        res.fillImageGuarded =
            LoadComputeShader(executor, shaderDir + "/FillImageGuarded.comp.spv", "FillImageGuarded", res.fillHash);

        RHISamplerCreateInfo linearInfo{};
        linearInfo.minFilter = RHISamplerFilter::eLinear;
        linearInfo.magFilter = RHISamplerFilter::eLinear;
        linearInfo.mipFilter = RHISamplerFilter::eLinear;
        linearInfo.repeatU   = RHISamplerRepeatMode::eClampToEdge;
        linearInfo.repeatV   = RHISamplerRepeatMode::eClampToEdge;
        linearInfo.repeatW   = RHISamplerRepeatMode::eClampToEdge;
        res.linearClamp      = RHIResourcePtr<RHISampler>::Adopt(executor.CreateSampler(linearInfo));
        res.nearestClamp     = RHIResourcePtr<RHISampler>::Adopt(executor.CreateSampler({}));

        std::printf("[Shaders] Gradient=0x%016llx Composite=0x%016llx FillImageGuarded=0x%016llx\n",
                    static_cast<unsigned long long>(res.gradientHash), static_cast<unsigned long long>(res.compositeHash),
                    static_cast<unsigned long long>(res.fillHash));

        ok = Expect(context.IsValid() && static_cast<bool>(res.gradient) && static_cast<bool>(res.composite)
                        && static_cast<bool>(res.fillImageGuarded) && static_cast<bool>(res.linearClamp)
                        && static_cast<bool>(res.nearestClamp),
                    "Loaded real external vertex/fragment/compute shaders and samplers");

        RenderFeatureRegistry hostRegistry;
        ok = ok
          && Expect(hostRegistry.RegisterHost<RHITexture*>("RawTexture") && hostRegistry.RegisterHost<Color>("Color")
                        && rc::features::RegisterCopyTexture(hostRegistry) && rc::features::RegisterTextureInput(hostRegistry),
                    "Registered fixed host registry");

        Compiler             compiler;
        const CompileOptions gpuOpts = BuildHostCompileOptions(res, gpuInfo, true);
        uint64_t             frameNo = 1u;

        const RHIFlags<RHITextureUsageFlagBits> kFullColorUsage(
            int64_t(RHITextureUsageFlagBits::eColorAttachment) | int64_t(RHITextureUsageFlagBits::eTransferSrc)
            | int64_t(RHITextureUsageFlagBits::eTransferDst) | int64_t(RHITextureUsageFlagBits::eSampled));

        // -----------------------------------------------------------------
        // 1. Presentation.cpp offscreen parity (Gradient -> Composite) at 67x43
        // -----------------------------------------------------------------
        if (ok)
        {
            constexpr uint32_t  kW = 67u;
            constexpr uint32_t  kH = 43u;
            const CompileResult cr = compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/RasterHost/PresentationOffscreen.zrl",
                                                          hostRegistry, {}, gpuOpts);
            ok                     = Expect(cr.Succeeded(), "1. Compiled PresentationOffscreen.zrl");

            RenderPipeline nativePipe;
            ok                     = ok
                                  && Expect(nativePipe.registry.Register(
                                                NativePresentationStages::Type(res.gradient.Get(), res.composite.Get(), res.linearClamp.Get())),
                                            "1. Registered native PresentationStages reference");
            const RenderSource tIn = nativePipe.AddInput<RHIResourcePtr<RHITexture>>("target");
            nativePipe.steps.push_back(RenderStep{"Present", "PresentationStages", {{"target", tIn}}, {}, {}, {}, false});
            nativePipe.results.push_back(RenderSource{"Present", "color"});

            Image    zrlTarget = CreateColorTarget(executor, kW, kH, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "zrlPres");
            Image    refTarget = CreateColorTarget(executor, kW, kH, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "refPres");
            Renderer zrlRenderer(context);
            Renderer refRenderer(context);
            ok = ok
              && Expect(zrlTarget && refTarget && zrlRenderer.Configure(cr.candidate) && zrlRenderer.AddView(10u)
                            && refRenderer.Configure(nativePipe) && refRenderer.AddView(10u),
                        "1. Configured ZRL and native PresentationOffscreen renderers");

            RDGDebugSnapshot zrlSnap;
            RDGDebugSnapshot refSnap;
            if (ok)
            {
                const RenderInput zrlIn[]{RenderInput::Bind("target", zrlTarget)};
                context.SetFrameNumber(frameNo++);
                executor.BeginFrame();
                const RDGSubmission s1 = zrlRenderer.Render(10u, zrlIn, nullptr, {.capture = &zrlSnap});
                executor.EndFrame();
                ok = Expect(s1.IsSubmitted() && context.WaitForCompletion(s1), "1. Executed ZRL PresentationOffscreen");

                const RenderInput refIn[]{RenderInput::Bind("target", refTarget)};
                context.SetFrameNumber(frameNo++);
                executor.BeginFrame();
                const RDGSubmission s2 = refRenderer.Render(10u, refIn, nullptr, {.capture = &refSnap});
                executor.EndFrame();
                ok =
                    ok && Expect(s2.IsSubmitted() && context.WaitForCompletion(s2), "1. Executed Native PresentationOffscreen");
            }

            if (ok)
            {
                HeapVector<uint8_t> zrlPx;
                HeapVector<uint8_t> refPx;
                ok = Expect(ReadbackTextureRgba8(executor, context, zrlTarget.Get(), kW, kH, RHITextureUsage::eColorAttachment,
                                                 zrlPx)
                                && ReadbackTextureRgba8(executor, context, refTarget.Get(), kW, kH,
                                                        RHITextureUsage::eColorAttachment, refPx),
                            "1. Readback ZRL and native PresentationOffscreen images")
                  && CompareByteImagesExact(zrlPx, refPx, "Presentation_67x43")
                  && Expect(zrlPx[0] != zrlPx[(kH - 1u) * kW * 4u + (kW - 1u) * 4u] && zrlPx[3] == 255u,
                            "1. Gradient image has non-trivial varying pixels with opaque alpha")
                  && CompareNormalizedRdgExact(zrlSnap, refSnap, "Presentation_67x43");
            }
        }

        // -----------------------------------------------------------------
        // 2. Mixed Compute (FillImageGuarded) -> Raster (Composite) -> Native (CopyTexture)
        //    Two independent chains, odd extents 53x37, live resize 71x29, optional bypass
        // -----------------------------------------------------------------
        if (ok)
        {
            const CompileResult cr =
                compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/RasterHost/MixedComputeRaster.zrl", hostRegistry, {}, gpuOpts);
            ok = Expect(cr.Succeeded(), "2. Compiled MixedComputeRaster.zrl");

            RenderPipeline nativePipe;
            ok                       = ok
                                    && Expect(nativePipe.registry.Register(NativeComputeFillImage::Type(res.fillImageGuarded.Get()))
                                                  && nativePipe.registry.Register(
                                                      NativeSampledComposite::Type(res.composite.Get(), res.linearClamp.Get()))
                                                  && rc::features::RegisterCopyTexture(nativePipe.registry),
                                              "2. Registered native mixed reference features");
            const RenderSource wIn   = nativePipe.AddInput<uint32_t>("width");
            const RenderSource hIn   = nativePipe.AddInput<uint32_t>("height");
            const RenderSource biasA = nativePipe.AddInput<uint32_t>("biasA");
            const RenderSource biasB = nativePipe.AddInput<uint32_t>("biasB");
            const RenderSource enA   = nativePipe.AddInput<bool>("enableCompositeA");
            const RenderSource enB   = nativePipe.AddInput<bool>("enableCompositeB");
            const RenderSource targA = nativePipe.AddInput<RHIResourcePtr<RHITexture>>("targetA");
            const RenderSource targB = nativePipe.AddInput<RHIResourcePtr<RHITexture>>("targetB");

            nativePipe.steps.push_back(
                RenderStep{"FillA", "ComputeFillImage", {{"width", wIn}, {"height", hIn}, {"bias", biasA}}, {}, {}, {}, false});
            nativePipe.steps.push_back(RenderStep{"CompositeA",
                                                  "SampledComposite",
                                                  {{"source", RenderSource{"FillA", "color"}}},
                                                  {},
                                                  "enableCompositeA",
                                                  {{"color", RenderSource{"FillA", "color"}}},
                                                  false});
            nativePipe.steps.push_back(RenderStep{"CopyA",
                                                  "CopyTexture",
                                                  {{"source", RenderSource{"CompositeA", "color"}}, {"target", targA}},
                                                  {},
                                                  {},
                                                  {},
                                                  false});
            nativePipe.steps.push_back(
                RenderStep{"FillB", "ComputeFillImage", {{"width", wIn}, {"height", hIn}, {"bias", biasB}}, {}, {}, {}, false});
            nativePipe.steps.push_back(RenderStep{"CompositeB",
                                                  "SampledComposite",
                                                  {{"source", RenderSource{"FillB", "color"}}},
                                                  {},
                                                  "enableCompositeB",
                                                  {{"color", RenderSource{"FillB", "color"}}},
                                                  false});
            nativePipe.steps.push_back(RenderStep{"CopyB",
                                                  "CopyTexture",
                                                  {{"source", RenderSource{"CompositeB", "color"}}, {"target", targB}},
                                                  {},
                                                  {},
                                                  {},
                                                  false});
            nativePipe.results.push_back(RenderSource{"CopyA", "color"});
            nativePipe.results.push_back(RenderSource{"CopyB", "color"});

            Renderer zrlRenderer(context);
            Renderer refRenderer(context);
            ok = ok
              && Expect(zrlRenderer.Configure(cr.candidate) && zrlRenderer.AddView(20u) && refRenderer.Configure(nativePipe)
                            && refRenderer.AddView(20u),
                        "2. Configured ZRL and native MixedComputeRaster renderers");

            struct MixedCase
            {
                const char* label;
                uint32_t    w;
                uint32_t    h;
                uint32_t    biasA;
                uint32_t    biasB;
                bool        enableA;
                bool        enableB;
                size_t      expectedLivePasses;
            };
            const MixedCase cases[] = {
                {"Mixed_53x37_BothEnabled", 53u, 37u, 40u, 180u, true, true, 6u},
                {"Mixed_71x29_Resize", 71u, 29u, 90u, 210u, true, true, 6u},
                {"Mixed_71x29_BypassA", 71u, 29u, 40u, 180u, false, true, 5u},
                {"Mixed_53x37_BothBypassed", 53u, 37u, 15u, 240u, false, false, 4u},
            };

            for (const MixedCase& tc : cases)
            {
                if (!ok)
                {
                    break;
                }
                Image zrlA = CreateColorTarget(executor, tc.w, tc.h, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "zrlA");
                Image zrlB = CreateColorTarget(executor, tc.w, tc.h, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "zrlB");
                Image refA = CreateColorTarget(executor, tc.w, tc.h, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "refA");
                Image refB = CreateColorTarget(executor, tc.w, tc.h, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "refB");

                const RenderInput zrlInputs[] = {
                    RenderInput::Bind("width", tc.w),
                    RenderInput::Bind("height", tc.h),
                    RenderInput::Bind("biasA", tc.biasA),
                    RenderInput::Bind("biasB", tc.biasB),
                    RenderInput::Bind("enableCompositeA", tc.enableA),
                    RenderInput::Bind("enableCompositeB", tc.enableB),
                    RenderInput::Bind("targetA", zrlA),
                    RenderInput::Bind("targetB", zrlB),
                };
                const RenderInput refInputs[] = {
                    RenderInput::Bind("width", tc.w),
                    RenderInput::Bind("height", tc.h),
                    RenderInput::Bind("biasA", tc.biasA),
                    RenderInput::Bind("biasB", tc.biasB),
                    RenderInput::Bind("enableCompositeA", tc.enableA),
                    RenderInput::Bind("enableCompositeB", tc.enableB),
                    RenderInput::Bind("targetA", refA),
                    RenderInput::Bind("targetB", refB),
                };

                RDGDebugSnapshot zrlSnap;
                RDGDebugSnapshot refSnap;

                context.SetFrameNumber(frameNo++);
                executor.BeginFrame();
                const RDGSubmission sZrl = zrlRenderer.Render(20u, zrlInputs, nullptr, {.capture = &zrlSnap});
                executor.EndFrame();
                ok = Expect(sZrl.IsSubmitted() && context.WaitForCompletion(sZrl), tc.label);

                context.SetFrameNumber(frameNo++);
                executor.BeginFrame();
                const RDGSubmission sRef = refRenderer.Render(20u, refInputs, nullptr, {.capture = &refSnap});
                executor.EndFrame();
                ok = ok && Expect(sRef.IsSubmitted() && context.WaitForCompletion(sRef), tc.label);

                if (ok)
                {
                    HeapVector<uint8_t> zrlPxA;
                    HeapVector<uint8_t> zrlPxB;
                    HeapVector<uint8_t> refPxA;
                    HeapVector<uint8_t> refPxB;
                    ok = Expect(ReadbackTextureRgba8(executor, context, zrlA.Get(), tc.w, tc.h, RHITextureUsage::eTransferDst,
                                                     zrlPxA)
                                    && ReadbackTextureRgba8(executor, context, zrlB.Get(), tc.w, tc.h,
                                                            RHITextureUsage::eTransferDst, zrlPxB)
                                    && ReadbackTextureRgba8(executor, context, refA.Get(), tc.w, tc.h,
                                                            RHITextureUsage::eTransferDst, refPxA)
                                    && ReadbackTextureRgba8(executor, context, refB.Get(), tc.w, tc.h,
                                                            RHITextureUsage::eTransferDst, refPxB),
                                "Readback mixed targets")
                      && CompareByteImagesExact(zrlPxA, refPxA, (std::string(tc.label) + "_A").c_str())
                      && CompareByteImagesExact(zrlPxB, refPxB, (std::string(tc.label) + "_B").c_str())
                      && Expect(!std::ranges::equal(zrlPxA, zrlPxB),
                                "Two independent chain instances produced distinct target images")
                      && CompareNormalizedRdgExact(zrlSnap, refSnap, tc.label)
                      && Expect(NormalizeLiveRdg(zrlSnap).passes.size() == tc.expectedLivePasses,
                                "Live pass count matches expected active/bypassed chain count");
                }
            }
        }

        // -----------------------------------------------------------------
        // 3. Unused transient culling (UnusedTransientCulled.zrl vs clean single-chain native ref)
        // -----------------------------------------------------------------
        if (ok)
        {
            constexpr uint32_t  kW = 53u;
            constexpr uint32_t  kH = 37u;
            constexpr uint32_t  kB = 77u;
            const CompileResult cr = compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/RasterHost/UnusedTransientCulled.zrl",
                                                          hostRegistry, {}, gpuOpts);
            ok                     = Expect(cr.Succeeded(), "3. Compiled UnusedTransientCulled.zrl");

            RenderPipeline cleanRef;
            ok                     = ok
                                  && Expect(
                                         cleanRef.registry.Register(NativeComputeFillImage::Type(res.fillImageGuarded.Get()))
                                             && cleanRef.registry.Register(NativeSampledComposite::Type(res.composite.Get(), res.linearClamp.Get()))
                                             && rc::features::RegisterCopyTexture(cleanRef.registry),
                                         "3. Registered clean native reference for culling comparison");
            const RenderSource wIn = cleanRef.AddInput<uint32_t>("width");
            const RenderSource hIn = cleanRef.AddInput<uint32_t>("height");
            const RenderSource bIn = cleanRef.AddInput<uint32_t>("bias");
            const RenderSource tIn = cleanRef.AddInput<RHIResourcePtr<RHITexture>>("target");
            cleanRef.steps.push_back(
                RenderStep{"Fill", "ComputeFillImage", {{"width", wIn}, {"height", hIn}, {"bias", bIn}}, {}, {}, {}, false});
            cleanRef.steps.push_back(RenderStep{
                "LiveComposite", "SampledComposite", {{"source", RenderSource{"Fill", "color"}}}, {}, {}, {}, false});
            cleanRef.steps.push_back(RenderStep{"Copy",
                                                "CopyTexture",
                                                {{"source", RenderSource{"LiveComposite", "color"}}, {"target", tIn}},
                                                {},
                                                {},
                                                {},
                                                false});
            cleanRef.results.push_back(RenderSource{"Copy", "color"});

            Image    zrlTarget = CreateColorTarget(executor, kW, kH, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "zrlCull");
            Image    refTarget = CreateColorTarget(executor, kW, kH, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "refCull");
            Renderer zrlRenderer(context);
            Renderer refRenderer(context);
            ok = ok
              && Expect(zrlRenderer.Configure(cr.candidate) && zrlRenderer.AddView(30u) && refRenderer.Configure(cleanRef)
                            && refRenderer.AddView(30u),
                        "3. Configured UnusedTransientCulled and clean native reference");

            RDGDebugSnapshot zrlSnap;
            RDGDebugSnapshot refSnap;
            if (ok)
            {
                const RenderInput zrlIn[]{RenderInput::Bind("width", kW), RenderInput::Bind("height", kH),
                                          RenderInput::Bind("bias", kB), RenderInput::Bind("target", zrlTarget)};
                context.SetFrameNumber(frameNo++);
                executor.BeginFrame();
                const RDGSubmission s1 = zrlRenderer.Render(30u, zrlIn, nullptr, {.capture = &zrlSnap});
                executor.EndFrame();
                ok = Expect(s1.IsSubmitted() && context.WaitForCompletion(s1), "3. Executed UnusedTransientCulled");

                const RenderInput refIn[]{RenderInput::Bind("width", kW), RenderInput::Bind("height", kH),
                                          RenderInput::Bind("bias", kB), RenderInput::Bind("target", refTarget)};
                context.SetFrameNumber(frameNo++);
                executor.BeginFrame();
                const RDGSubmission s2 = refRenderer.Render(30u, refIn, nullptr, {.capture = &refSnap});
                executor.EndFrame();
                ok = ok && Expect(s2.IsSubmitted() && context.WaitForCompletion(s2), "3. Executed clean culling reference");
            }

            if (ok)
            {
                bool sawCulledDeadGradient = false;
                bool sawUnusedBranch       = false;
                for (const RDGDebugPass& p : zrlSnap.passes)
                {
                    if (p.name == "DeadGradient" && !p.live)
                    {
                        sawCulledDeadGradient = true;
                    }
                    if (p.featureInstance == "UnusedBranch")
                    {
                        sawUnusedBranch = true;
                    }
                }
                HeapVector<uint8_t> zrlPx;
                HeapVector<uint8_t> refPx;
                ok = Expect(sawCulledDeadGradient && zrlSnap.stats.culledPassCount >= 1u,
                            "3. DeadGradient pass writing unused transient was culled by RDG")
                  && Expect(!sawUnusedBranch, "3. UnusedBranch feature step was culled before building")
                  && CompareNormalizedRdgExact(zrlSnap, refSnap, "UnusedTransientCulled")
                  && Expect(
                         ReadbackTextureRgba8(executor, context, zrlTarget.Get(), kW, kH, RHITextureUsage::eTransferDst, zrlPx)
                             && ReadbackTextureRgba8(executor, context, refTarget.Get(), kW, kH, RHITextureUsage::eTransferDst,
                                                     refPx),
                         "3. Readback culling targets")
                  && CompareByteImagesExact(zrlPx, refPx, "UnusedTransientCulled");
            }
        }

        // -----------------------------------------------------------------
        // 4. Runtime negative cases (no partial output, sentinel untouched, recovery intact)
        // -----------------------------------------------------------------
        if (ok)
        {
            constexpr uint32_t kW = 53u;
            constexpr uint32_t kH = 37u;
            const Color        kSentinelColor(0x22 / 255.0f, 0x44 / 255.0f, 0x66 / 255.0f, 0x88 / 255.0f);

            Image sentinelTarget = CreateColorTarget(executor, kW, kH, DataFormat::eR8G8B8A8UNORM, kFullColorUsage, "sentinel");
            HeapVector<uint8_t> sentinelBaseline;
            ok = Expect(ClearTextureSolid(executor, context, sentinelTarget.Get(), kSentinelColor)
                            && ReadbackTextureRgba8(executor, context, sentinelTarget.Get(), kW, kH,
                                                    RHITextureUsage::eTransferDst, sentinelBaseline),
                        "4. Initialized sentinel target texture");

            const std::string_view kDeferredPresentationSrc = R"(
                feature Pres {
                    input target: image;
                    output color: texture;
                    import dst = texture(target, contents: undefined);
                    transient grad: texture { format: dst.format; extent: (dst.width, dst.height); usage: [ColorAttachment, Sampled]; };
                    version gradW = next(grad);
                    version dstW = next(dst);
                    pass G: raster {
                        program: "Gradient";
                        color_attachment(slot: 0, target: gradW, load: clear, store: store);
                        viewport(0, 0, dst.width, dst.height);
                        draw_fullscreen;
                    }
                    pass C: raster {
                        program: "Composite";
                        color_attachment(slot: 0, target: dstW, load: clear, store: store);
                        viewport(0, 0, dst.width, dst.height);
                        bind sampled_texture("gradient") = ("LinearClamp", gradW);
                        draw_fullscreen;
                    }
                    output color = dstW;
                }
                pipeline P { input target: image; step S: Pres { target = target; } result S.color; }
            )";

            // 4a. Missing sampler at runtime (resolver returns nullptr)
            {
                CompileOptions noSampOpts      = BuildHostCompileOptions(res, gpuInfo, false);
                noSampOpts.host.resolveSampler = [](NameID) -> RHISampler* {
                    return nullptr;
                };
                ok = ok
                  && RunExpectedRuntimeFailure(compiler, hostRegistry, executor, context, frameNo,
                                               "4a. Runtime missing sampler fails safely", noSampOpts, kDeferredPresentationSrc,
                                               sentinelTarget);
            }

            // 4b. Runtime reflection disagreement (compute shader resolved for raster pass; mismatched bindings)
            {
                CompileOptions wrongStageOpts     = BuildHostCompileOptions(res, gpuInfo, false);
                wrongStageOpts.host.resolveShader = [&res](NameID) -> RHIShader* {
                    return res.fillImageGuarded.Get();
                };
                ok                               = ok
                                                && RunExpectedRuntimeFailure(compiler, hostRegistry, executor, context, frameNo,
                                                                             "4b-1. Runtime compute shader in raster pass fails safely", wrongStageOpts,
                                                                             kDeferredPresentationSrc, sentinelTarget);

                CompileOptions wrongBindOpts     = BuildHostCompileOptions(res, gpuInfo, false);
                wrongBindOpts.host.resolveShader = [&res](NameID) -> RHIShader* {
                    return res.gradient.Get(); // Gradient has 0 bindings, Composite binds "gradient"
                };
                ok = ok
                  && RunExpectedRuntimeFailure(compiler, hostRegistry, executor, context, frameNo,
                                               "4b-2. Runtime shader binding mismatch fails safely", wrongBindOpts,
                                               kDeferredPresentationSrc, sentinelTarget);
            }

            // 4c. Runtime incompatible format (R8G8B8A8UInt for float fragment shader; R16G16B16A16SFloat for texture<R8G8B8A8UNORM>)
            {
                Image uintTarget = CreateColorTarget(executor, kW, kH, DataFormat::eR8G8B8A8UInt, kFullColorUsage, "uintTgt");
                const CompileOptions defOpts = BuildHostCompileOptions(res, gpuInfo, false);
                ok                           = ok
                                            && RunExpectedRuntimeFailure(compiler, hostRegistry, executor, context, frameNo,
                                                                         "4c-1. Runtime UInt attachment format rejected for float fragment shader",
                                                                         defOpts, kDeferredPresentationSrc, uintTarget);

                Image f16Target =
                    CreateColorTarget(executor, kW, kH, DataFormat::eR16G16B16A16SFloat, kFullColorUsage, "f16Tgt");
                const std::string_view kTypedOutSrc = R"(
                    feature TypedOut {
                        input target: image;
                        output color: texture<R8G8B8A8UNORM>;
                        import dst = texture(target, contents: undefined);
                        version dstW = next(dst);
                        pass G: raster {
                            program: "Gradient";
                            color_attachment(slot: 0, target: dstW, load: clear, store: store);
                            viewport(0, 0, dst.width, dst.height);
                            draw_fullscreen;
                        }
                        output color = dstW;
                    }
                    pipeline P { input target: image; step S: TypedOut { target = target; } result S.color; }
                )";
                ok                                  = ok
                                                   && RunExpectedRuntimeFailure(
                                                          compiler, hostRegistry, executor, context, frameNo,
                                                          "4c-2. Runtime R16G16B16A16SFloat target rejected for texture<R8G8B8A8UNORM> output", gpuOpts,
                                                          kTypedOutSrc, f16Target);
            }

            // 4d. Runtime target missing ColorAttachment usage
            {
                const RHIFlags<RHITextureUsageFlagBits> noColorAttach(int64_t(RHITextureUsageFlagBits::eTransferSrc)
                                                                      | int64_t(RHITextureUsageFlagBits::eTransferDst)
                                                                      | int64_t(RHITextureUsageFlagBits::eSampled));
                Image noCaTarget = CreateColorTarget(executor, kW, kH, DataFormat::eR8G8B8A8UNORM, noColorAttach, "noCA");
                ok               = ok
                                && RunExpectedRuntimeFailure(compiler, hostRegistry, executor, context, frameNo,
                                                             "4d. Runtime target missing ColorAttachment usage fails safely", gpuOpts,
                                                             kDeferredPresentationSrc, noCaTarget);
            }

            // 4e. Runtime partial viewport on undefined target, out-of-bounds viewport, and partial viewport load:none on preserved target
            {
                const std::string_view kPartialVpSrc           = R"(
                    feature PartialVp {
                        input target: image;
                        output color: texture;
                        import dst = texture(target, contents: undefined);
                        version dstW = next(dst);
                        pass G: raster {
                            program: "Gradient";
                            color_attachment(slot: 0, target: dstW, load: clear, store: store);
                            viewport(0, 0, 16, 16);
                            draw_fullscreen;
                        }
                        output color = dstW;
                    }
                    pipeline P { input target: image; step S: PartialVp { target = target; } result S.color; }
                )";
                ok                                             = ok
                                                              && RunExpectedRuntimeFailure(compiler, hostRegistry, executor, context, frameNo,
                                                                                           "4e-1. Runtime partial-viewport clear on undefined target fails safely", gpuOpts,
                                                                                           kPartialVpSrc, sentinelTarget);

                const std::string_view kOobVpSrc               = R"(
                    feature OobVp {
                        input target: image;
                        output color: texture;
                        import dst = texture(target, contents: undefined);
                        version dstW = next(dst);
                        pass G: raster {
                            program: "Gradient";
                            color_attachment(slot: 0, target: dstW, load: clear, store: store);
                            viewport(0, 0, 64, 64);
                            draw_fullscreen;
                        }
                        output color = dstW;
                    }
                    pipeline P { input target: image; step S: OobVp { target = target; } result S.color; }
                )";
                ok                                             = ok
                                                              && RunExpectedRuntimeFailure(compiler, hostRegistry, executor, context, frameNo,
                                                                                           "4e-2. Runtime out-of-bounds viewport on 53x37 target fails safely", gpuOpts,
                                                                                           kOobVpSrc, sentinelTarget);

                const std::string_view kPreservePartialNoneSrc = R"(
                    feature PreservePartialNone {
                        input target: image;
                        output color: texture;
                        import dst = texture(target, contents: preserve);
                        version dstW = next(dst);
                        pass G: raster {
                            program: "Gradient";
                            color_attachment(slot: 0, target: dstW, load: none, store: store, full_write);
                            viewport(0, 0, 16, 16);
                            draw_fullscreen;
                        }
                        output color = dstW;
                    }
                    pipeline P { input target: image; step S: PreservePartialNone { target = target; } result S.color; }
                )";
                ok                                             = ok
                                                              && RunExpectedRuntimeFailure(
                                                                     compiler, hostRegistry, executor, context, frameNo,
                                                                     "4e-3. Runtime partial-viewport load:none+full_write rejected even on preserved target", gpuOpts,
                                                                     kPreservePartialNoneSrc, sentinelTarget);
            }

            // Verify sentinel target was NEVER partially modified by any of the failed runs above!
            if (ok)
            {
                HeapVector<uint8_t> afterFailures;
                ok = Expect(ReadbackTextureRgba8(executor, context, sentinelTarget.Get(), kW, kH, RHITextureUsage::eTransferSrc,
                                                 afterFailures),
                            "4. Readback sentinel target after runtime failures")
                  && CompareByteImagesExact(afterFailures, sentinelBaseline, "SentinelUntouchedAfterRuntimeFailures");
            }
        }

        executor.WaitDeviceIdle();

        // -----------------------------------------------------------------
        // 5. Fixed host binary ZenRenderLangRasterHost loads two distinct .zrl pipelines
        //    without recompiling in the active execution/async mode
        // -----------------------------------------------------------------
#ifdef _WIN32
        if (ok)
        {
            const std::string modeFlag  = (mode == RHIExecutionMode::eThreaded) ? "--threaded" : "--inline";
            const std::string asyncFlag = asyncOn ? "on" : "off";

            const std::string cmd1      = std::string("\"") + ZRL_RASTER_HOST_PATH + "\" \"" + ZRL_SOURCE_DIR
                                        + "/Examples/RasterHost/PresentationOffscreen.zrl\" --width 53 --height 37 " + modeFlag
                                        + " --async " + asyncFlag;
            int               rc1       = -1;
            std::string       out1;
            ok                     = Expect(RunProcessCapture(cmd1, rc1, out1) && rc1 == 0
                                                && out1.find("pipeline=PresentationOffscreen") != std::string::npos
                                                && out1.find("live=2") != std::string::npos,
                                            "5a. Fixed host loaded PresentationOffscreen.zrl (live=2)");

            const std::string cmd2 = std::string("\"") + ZRL_RASTER_HOST_PATH + "\" \"" + ZRL_SOURCE_DIR
                                   + "/Examples/RasterHost/MixedComputeRaster.zrl\" --width 53 --height 37 " + modeFlag
                                   + " --async " + asyncFlag;
            int               rc2  = -1;
            std::string       out2;
            ok = ok
              && Expect(RunProcessCapture(cmd2, rc2, out2) && rc2 == 0
                            && out2.find("pipeline=MixedComputeRaster") != std::string::npos
                            && out2.find("live=6") != std::string::npos,
                        "5b. Same fixed host binary loaded MixedComputeRaster.zrl (live=6)");
        }
#endif
    }

    return ok;
}
} // namespace

int main(int argc, char** argv)
{
    RHIExecutionMode mode    = RHIExecutionMode::eThreaded;
    bool             asyncOn = true;
    bool             argsOk  = true;

    for (int i = 1; i < argc; ++i)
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
                argsOk = false;
            }
        }
        else
        {
            argsOk = false;
        }
    }

    const bool passed = argsOk && RunSuite(mode, asyncOn);
    std::printf("ZenRenderLangRasterMixedGpuTests: %s\n", passed ? "PASSED" : "FAILED");
    return passed ? 0 : 1;
}
