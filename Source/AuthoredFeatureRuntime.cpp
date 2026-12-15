#include "AuthoredFeatureIR.h"
#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>

namespace zen::zrl::detail
{
namespace
{
struct RuntimeBuildState
{
    const AuthoredFeatureDesc&                    desc;
    rc::RenderBuild&                              build;
    rc::RDGResourceManager&                       resMgr;
    DeviceLimits                                  limits;
    HeapVector<rc::RDGTexture>                    versionTextures;
    HeapVector<rc::RDGBuffer>                     versionBuffers;
    HeapVector<uint32_t>                          texWidths;
    HeapVector<uint32_t>                          texHeights;
    HeapVector<uint32_t>                          texDepths;
    HeapVector<uint32_t>                          texMipmaps;
    HeapVector<uint32_t>                          texArrayLayers;
    HeapVector<bool>                              texIs2D;
    HeapVector<DataFormat>                        texFormats;
    HeapVector<SampleCount>                       texSamples;
    HeapVector<RHIFlags<RHITextureUsageFlagBits>> texUsages;
    HeapVector<uint64_t>                          bufSizes;
    HeapVector<RHIFlags<RHIBufferUsageFlagBits>>  bufUsages;
    HeapVector<uint64_t>                          allocPhysicalIds;
    HeapVector<rc::RDGResource>                   allocLogicalHandles;
    HeapVector<bool>                              allocWritten;
    HeapVector<bool>                              versionDefined;
    struct PendingFallbackClear
    {
        NameID         passName;
        rc::RDGTexture texture;
    };

    HeapVector<bool>                 historyValid;
    HeapVector<PendingFallbackClear> pendingFallbackClears;

    RuntimeBuildState(const AuthoredFeatureDesc& d, rc::RenderBuild& b, rc::RDGResourceManager& m, const DeviceLimits& l) :
        desc(d),
        build(b),
        resMgr(m),
        limits(l),
        versionTextures(d.versions.size()),
        versionBuffers(d.versions.size()),
        texWidths(d.resources.size(), 0u),
        texHeights(d.resources.size(), 0u),
        texDepths(d.resources.size(), 0u),
        texMipmaps(d.resources.size(), 0u),
        texArrayLayers(d.resources.size(), 0u),
        texIs2D(d.resources.size(), false),
        texFormats(d.resources.size(), DataFormat::eUndefined),
        texSamples(d.resources.size(), SampleCount::e1),
        texUsages(d.resources.size()),
        bufSizes(d.resources.size(), 0u),
        bufUsages(d.resources.size()),
        allocPhysicalIds(d.resources.size(), 0u),
        allocLogicalHandles(d.resources.size()),
        allocWritten(d.resources.size(), false),
        versionDefined(d.versions.size(), false),
        historyValid(d.histories.size(), false)
    {
        for (const CompiledVersion& ver : d.versions)
        {
            if (ver.versionNumber > 0u && ver.allocIndex < allocWritten.size())
            {
                allocWritten[ver.allocIndex] = true;
            }
        }
    }
};

struct PreparedComputePass
{
    RHIShader*              shader{nullptr};
    uint32_t                gx{0u};
    uint32_t                gy{0u};
    uint32_t                gz{0u};
    HeapVector<RHISampler*> samplers;
    HeapVector<uint32_t>    valueWords;
};

struct PreparedTransferPass
{
    HeapVector<RHIBufferCopyRegion> bufferRegions;
};

struct PreparedRasterPass
{
    RHIShader*              shader{nullptr};
    int32_t                 vpX{0};
    int32_t                 vpY{0};
    int32_t                 vpW{0};
    int32_t                 vpH{0};
    HeapVector<RHISampler*> samplers;
    HeapVector<uint32_t>    valueWords;
};

rc::RDGImportContents ToRdgImportContents(ImportContentsKind kind)
{
    rc::RDGImportContents out = rc::RDGImportContents::eUndefined;
    switch (kind)
    {
        case ImportContentsKind::ePreserve: out = rc::RDGImportContents::ePreserve; break;
        case ImportContentsKind::eDefined: out = rc::RDGImportContents::eDefined; break;
        case ImportContentsKind::eUndefined: out = rc::RDGImportContents::eUndefined; break;
        case ImportContentsKind::eUnknown: out = rc::RDGImportContents::eUnknown; break;
        case ImportContentsKind::eHostWritten: out = rc::RDGImportContents::eDefined; break;
    }
    return out;
}

DeviceLimits ResolveLiveLimits(const AuthoredFeatureDesc& desc)
{
    DeviceLimits limits;
    if (desc.queryGpuInfo)
    {
        const RHIGPUInfo* gpu = desc.queryGpuInfo();
        if (gpu != nullptr)
        {
            limits = DeviceLimits::FromGPUInfo(*gpu);
        }
        else if (desc.staticDeviceLimits.has_value())
        {
            limits = *desc.staticDeviceLimits;
        }
    }
    else if (desc.staticDeviceLimits.has_value())
    {
        limits = *desc.staticDeviceLimits;
    }
    return limits;
}

bool ValidateV1SingleColor2DTexture(std::string_view label,
                                    bool             is2D,
                                    uint32_t         width,
                                    uint32_t         height,
                                    uint32_t         depth,
                                    uint32_t         mipmaps,
                                    uint32_t         arrayLayers,
                                    SampleCount      samples,
                                    DataFormat       format,
                                    std::string&     outError)
{
    bool ok = false;
    if (!is2D)
    {
        outError = "Texture '" + std::string(label) + "' must be 2D in v1";
    }
    else if (width == 0u || height == 0u)
    {
        outError = "Texture '" + std::string(label) + "' must have non-zero 2D extent";
    }
    else if (depth != 1u || mipmaps != 1u || arrayLayers != 1u)
    {
        outError = "Texture '" + std::string(label)
                 + "' must be single-depth, single-mip, single-layer (depth=1, mipmaps=1, arrayLayers=1) in v1";
    }
    else if (samples != SampleCount::e1)
    {
        outError = "Texture '" + std::string(label) + "' must be single-sampled (SampleCount::e1) in v1";
    }
    else if (!IsSupportedV1ColorFormat(format))
    {
        outError = "Texture '" + std::string(label)
                 + "' format is unsupported in v1 (depth/stencil, compressed, or undefined formats are rejected)";
    }
    else
    {
        ok = true;
    }
    return ok;
}

bool ValidateResourceAliasing(const RuntimeBuildState& state, std::string& outError)
{
    bool         ok         = true;
    const size_t allocCount = state.desc.resources.size();
    for (size_t a = 0u; ok && a < allocCount; ++a)
    {
        const CompiledResource& resA = state.desc.resources[a];
        if (resA.origin == ResourceOrigin::eTransient)
        {
            continue;
        }
        for (size_t b = a + 1u; ok && b < allocCount; ++b)
        {
            const CompiledResource& resB = state.desc.resources[b];
            if (resB.origin == ResourceOrigin::eTransient || resA.isTexture != resB.isTexture)
            {
                continue;
            }
            const bool samePhysical =
                (state.allocPhysicalIds[a] != 0u && state.allocPhysicalIds[a] == state.allocPhysicalIds[b]);
            const bool sameLogical = (static_cast<bool>(state.allocLogicalHandles[a])
                                      && state.allocLogicalHandles[a] == state.allocLogicalHandles[b]);
            if (samePhysical || sameLogical)
            {
                const bool bothImported =
                    (resA.origin == ResourceOrigin::eHostImport || resA.origin == ResourceOrigin::eHistoryPrev
                     || resA.origin == ResourceOrigin::eHistoryNext)
                    && (resB.origin == ResourceOrigin::eHostImport || resB.origin == ResourceOrigin::eHistoryPrev
                        || resB.origin == ResourceOrigin::eHistoryNext);
                if (bothImported)
                {
                    outError = "Incompatible physical " + std::string(resA.isTexture ? "texture" : "buffer")
                             + " alias across multiple imports/history resources in feature '" + state.desc.featureName + "'";
                    ok       = false;
                }
                else if (state.allocWritten[a] || state.allocWritten[b])
                {
                    outError = "Write alias detected between '" + std::string(resA.name.CStr()) + "' and '"
                             + std::string(resB.name.CStr()) + "' referencing the same physical or logical storage";
                    ok       = false;
                }
            }
        }
    }
    return ok;
}

bool MaterializeInputsAndImports(RuntimeBuildState& state, std::string& outError)
{
    bool                    ok         = true;
    const size_t            allocCount = state.desc.resources.size();
    HeapVector<RHITexture*> pendingImportTextures(allocCount, nullptr);
    HeapVector<RHIBuffer*>  pendingImportBuffers(allocCount, nullptr);

    for (size_t i = 0u; ok && i < allocCount; ++i)
    {
        const CompiledResource& res = state.desc.resources[i];
        if (res.origin == ResourceOrigin::eLogicalPin)
        {
            const CompiledInputSlot& slot = state.desc.inputs[res.inputSlot];
            if (res.isTexture)
            {
                const rc::RDGTexture tex = state.build.Texture(slot.name);
                rc::RDGTextureDesc   texDesc;
                rc::RDGResourceInfo  resInfo;
                if (!tex || !state.resMgr.IsValid(tex) || !state.resMgr.GetTextureDesc(tex, texDesc)
                    || !state.resMgr.GetResourceInfo(tex, resInfo))
                {
                    outError = "Stale or invalid logical texture handle on input '" + std::string(slot.name.CStr()) + "'";
                    ok       = false;
                }
                else if (!ValidateV1SingleColor2DTexture(
                             slot.name.CStr(), texDesc.texFormat.dimension == rc::TextureDimension::e2D,
                             texDesc.texFormat.width, texDesc.texFormat.height, texDesc.texFormat.depth,
                             texDesc.texFormat.mipmaps, texDesc.texFormat.arrayLayers, texDesc.texFormat.sampleCount,
                             texDesc.texFormat.format, outError))
                {
                    ok = false;
                }
                else if (slot.expectedFormat != DataFormat::eUndefined && texDesc.texFormat.format != slot.expectedFormat)
                {
                    outError = "Logical texture input '" + std::string(slot.name.CStr())
                             + "' format disagrees with declared port format";
                    ok       = false;
                }
                else
                {
                    state.versionTextures[i]     = tex;
                    state.texWidths[i]           = texDesc.texFormat.width;
                    state.texHeights[i]          = texDesc.texFormat.height;
                    state.texDepths[i]           = texDesc.texFormat.depth;
                    state.texMipmaps[i]          = texDesc.texFormat.mipmaps;
                    state.texArrayLayers[i]      = texDesc.texFormat.arrayLayers;
                    state.texIs2D[i]             = true;
                    state.texFormats[i]          = texDesc.texFormat.format;
                    state.texSamples[i]          = texDesc.texFormat.sampleCount;
                    state.texUsages[i]           = texDesc.usageFlags;
                    state.allocPhysicalIds[i]    = resInfo.physicalStableId;
                    state.allocLogicalHandles[i] = rc::RDGResource(tex);
                    state.versionDefined[i]      = true;
                }
            }
            else
            {
                const rc::RDGBuffer buf = state.build.Buffer(slot.name);
                rc::RDGBufferDesc   bufDesc;
                rc::RDGResourceInfo resInfo;
                if (!buf || !state.resMgr.IsValid(buf) || !state.resMgr.GetBufferDesc(buf, bufDesc)
                    || !state.resMgr.GetResourceInfo(buf, resInfo))
                {
                    outError = "Stale or invalid logical buffer handle on input '" + std::string(slot.name.CStr()) + "'";
                    ok       = false;
                }
                else
                {
                    state.versionBuffers[i]      = buf;
                    state.bufSizes[i]            = bufDesc.size;
                    state.bufUsages[i]           = bufDesc.usageFlags;
                    state.allocPhysicalIds[i]    = resInfo.physicalStableId;
                    state.allocLogicalHandles[i] = rc::RDGResource(buf);
                    state.versionDefined[i]      = true;
                }
            }
        }
        else if (res.origin == ResourceOrigin::eHostImport)
        {
            const CompiledInputSlot& slot = state.desc.inputs[res.inputSlot];
            if (res.isTexture)
            {
                RHITexture* rawTex = nullptr;
                if (slot.kind == InputSlotKind::eHostTextureRefPtr)
                {
                    const RHIResourcePtr<RHITexture>* ptr = state.build.Input<RHIResourcePtr<RHITexture>>(slot.name);
                    rawTex                                = (ptr != nullptr) ? ptr->Get() : nullptr;
                }
                else if (slot.kind == InputSlotKind::eHostTexturePtr)
                {
                    RHITexture* const* ptr = state.build.Input<RHITexture*>(slot.name);
                    rawTex                 = (ptr != nullptr) ? *ptr : nullptr;
                }

                if (rawTex == nullptr)
                {
                    outError = "Null host texture input '" + std::string(slot.name.CStr()) + "'";
                    ok       = false;
                }
                else
                {
                    const RHITextureCreateInfo& info = rawTex->GetBaseInfo();
                    if (!ValidateV1SingleColor2DTexture(res.name.CStr(), info.type == RHITextureType::e2D, info.width,
                                                        info.height, info.depth, info.mipmaps, info.arrayLayers, info.samples,
                                                        info.format, outError))
                    {
                        ok = false;
                    }
                    else
                    {
                        pendingImportTextures[i]  = rawTex;
                        state.allocPhysicalIds[i] = rawTex->GetStableId();
                        state.texWidths[i]        = info.width;
                        state.texHeights[i]       = info.height;
                        state.texDepths[i]        = info.depth;
                        state.texMipmaps[i]       = info.mipmaps;
                        state.texArrayLayers[i]   = info.arrayLayers;
                        state.texIs2D[i]          = true;
                        state.texFormats[i]       = info.format;
                        state.texSamples[i]       = info.samples;
                        state.texUsages[i]        = info.usageFlags;
                    }
                }
            }
            else
            {
                RHIBuffer* rawBuf = nullptr;
                if (slot.kind == InputSlotKind::eHostBufferRefPtr)
                {
                    const RHIResourcePtr<RHIBuffer>* ptr = state.build.Input<RHIResourcePtr<RHIBuffer>>(slot.name);
                    rawBuf                               = (ptr != nullptr) ? ptr->Get() : nullptr;
                }
                else if (slot.kind == InputSlotKind::eHostBufferPtr)
                {
                    RHIBuffer* const* ptr = state.build.Input<RHIBuffer*>(slot.name);
                    rawBuf                = (ptr != nullptr) ? *ptr : nullptr;
                }

                if (rawBuf == nullptr)
                {
                    outError = "Null host buffer input '" + std::string(slot.name.CStr()) + "'";
                    ok       = false;
                }
                else
                {
                    pendingImportBuffers[i]   = rawBuf;
                    state.allocPhysicalIds[i] = rawBuf->GetStableId();
                    state.bufSizes[i]         = rawBuf->GetRequiredSize();
                    state.bufUsages[i]        = rawBuf->GetUsageFlags();
                }
            }
        }
    }

    if (ok)
    {
        ok = ValidateResourceAliasing(state, outError);
    }

    for (size_t i = 0u; ok && i < allocCount; ++i)
    {
        const CompiledResource& res = state.desc.resources[i];
        if (res.origin != ResourceOrigin::eHostImport)
        {
            continue;
        }
        if (res.isTexture)
        {
            const rc::RDGTexture imported =
                state.resMgr.ImportTexture(pendingImportTextures[i], ToRdgImportContents(res.importContents));
            if (!imported)
            {
                outError = "Failed to import host texture '" + std::string(res.name.CStr()) + "'";
                ok       = false;
            }
            else
            {
                state.versionTextures[i]     = imported;
                state.allocLogicalHandles[i] = rc::RDGResource(imported);
                state.versionDefined[i]      = res.initialDefined;
            }
        }
        else
        {
            const rc::RDGBuffer imported =
                (res.importContents == ImportContentsKind::eHostWritten)
                    ? state.resMgr.ImportHostWrittenBuffer(pendingImportBuffers[i])
                    : state.resMgr.ImportBuffer(pendingImportBuffers[i], ToRdgImportContents(res.importContents));
            if (!imported)
            {
                outError = "Failed to import host buffer '" + std::string(res.name.CStr()) + "'";
                ok       = false;
            }
            else
            {
                state.versionBuffers[i]      = imported;
                state.allocLogicalHandles[i] = rc::RDGResource(imported);
                state.versionDefined[i]      = res.initialDefined;
            }
        }
    }

    return ok;
}

bool CreateTransientResources(RuntimeBuildState& state, const EvalContext& evalCtx, std::string& outError)
{
    bool         ok         = true;
    const size_t allocCount = state.desc.resources.size();

    for (size_t i = 0u; ok && i < allocCount; ++i)
    {
        const CompiledResource& res = state.desc.resources[i];
        if (res.origin != ResourceOrigin::eTransient)
        {
            continue;
        }
        if (res.isTexture)
        {
            uint32_t w = 0u;
            uint32_t h = 0u;
            if (!EvalUInt32Runtime(evalCtx, res.extentXExpr, w, outError)
                || !EvalUInt32Runtime(evalCtx, res.extentYExpr, h, outError))
            {
                ok = false;
            }
            else if (w == 0u || h == 0u || w > state.limits.maxTextureDimension2D || h > state.limits.maxTextureDimension2D)
            {
                outError = "Transient texture '" + std::string(res.name.CStr()) + "' extent (" + std::to_string(w) + ", "
                         + std::to_string(h) + ") is invalid or exceeds device limits";
                ok       = false;
            }
            else
            {
                const DataFormat resolvedFmt = res.formatFromResource ? state.texFormats[res.formatSourceAlloc] : res.format;
                if (!IsSupportedV1ColorFormat(resolvedFmt))
                {
                    outError =
                        "Transient texture '" + std::string(res.name.CStr()) + "' resolved to unsupported v1 texture format";
                    ok = false;
                }
                else
                {
                    rc::RDGTextureDesc texDesc;
                    texDesc.name                  = res.name;
                    texDesc.texFormat.format      = resolvedFmt;
                    texDesc.texFormat.dimension   = rc::TextureDimension::e2D;
                    texDesc.texFormat.sampleCount = SampleCount::e1;
                    texDesc.texFormat.width       = w;
                    texDesc.texFormat.height      = h;
                    texDesc.texFormat.depth       = 1u;
                    texDesc.texFormat.arrayLayers = 1u;
                    texDesc.texFormat.mipmaps     = 1u;
                    texDesc.usageFlags            = res.texUsage;

                    const rc::RDGTexture created  = state.resMgr.CreateTexture(texDesc);
                    if (!created)
                    {
                        outError = "Failed to create transient texture '" + std::string(res.name.CStr()) + "'";
                        ok       = false;
                    }
                    else
                    {
                        state.versionTextures[i] = created;
                        state.texWidths[i]       = w;
                        state.texHeights[i]      = h;
                        state.texDepths[i]       = 1u;
                        state.texMipmaps[i]      = 1u;
                        state.texArrayLayers[i]  = 1u;
                        state.texIs2D[i]         = true;
                        state.texFormats[i]      = resolvedFmt;
                        state.texSamples[i]      = SampleCount::e1;
                        state.texUsages[i]       = res.texUsage;
                        state.versionDefined[i]  = false;
                    }
                }
            }
        }
        else
        {
            uint64_t byteSize = 0u;
            if (!EvalUInt64Runtime(evalCtx, res.sizeExpr, byteSize, outError))
            {
                ok = false;
            }
            else if (byteSize == 0u)
            {
                outError = "Transient buffer '" + std::string(res.name.CStr()) + "' size must be greater than zero";
                ok       = false;
            }
            else if (res.bufUsage.HasFlag(RHIBufferUsageFlagBits::eStorageBuffer)
                     && byteSize > static_cast<uint64_t>(state.limits.maxStorageBufferRange))
            {
                outError =
                    "Transient storage buffer '" + std::string(res.name.CStr()) + "' exceeds device maxStorageBufferRange";
                ok = false;
            }
            else
            {
                rc::RDGBufferDesc bufDesc;
                bufDesc.name                = res.name;
                bufDesc.size                = byteSize;
                bufDesc.usageFlags          = res.bufUsage;

                const rc::RDGBuffer created = state.resMgr.CreateBuffer(bufDesc);
                if (!created)
                {
                    outError = "Failed to create transient buffer '" + std::string(res.name.CStr()) + "'";
                    ok       = false;
                }
                else
                {
                    state.versionBuffers[i] = created;
                    state.bufSizes[i]       = byteSize;
                    state.bufUsages[i]      = res.bufUsage;
                    state.versionDefined[i] = false;
                }
            }
        }
    }
    return ok;
}

bool CreateExplicitVersions(RuntimeBuildState& state, std::string& outError)
{
    bool         ok         = true;
    const size_t allocCount = state.desc.resources.size();
    const size_t verCount   = state.desc.versions.size();

    for (size_t v = allocCount; ok && v < verCount; ++v)
    {
        const CompiledVersion&  ver   = state.desc.versions[v];
        const CompiledResource& alloc = state.desc.resources[ver.allocIndex];
        if (alloc.isTexture)
        {
            state.versionTextures[v] = state.resMgr.CreateVersion(state.versionTextures[ver.prevVersionIndex]);
            if (!state.versionTextures[v])
            {
                outError = "Failed to create explicit texture version '" + std::string(ver.name.CStr()) + "'";
                ok       = false;
            }
        }
        else
        {
            state.versionBuffers[v] = state.resMgr.CreateVersion(state.versionBuffers[ver.prevVersionIndex]);
            if (!state.versionBuffers[v])
            {
                outError = "Failed to create explicit buffer version '" + std::string(ver.name.CStr()) + "'";
                ok       = false;
            }
        }
    }
    return ok;
}

bool ValidateLiveShaderInterface(const CompiledPass&       pass,
                                 RHIShader*                shader,
                                 std::array<uint32_t, 3>&  outLocalSize,
                                 std::span<const uint8_t>& outComputeSpirv,
                                 std::string&              outError)
{
    bool ok                                       = false;
    outLocalSize                                  = {0u, 0u, 0u};
    outComputeSpirv                               = {};

    const RHIFlags<RHIShaderStageFlagBits> stages = shader->GetStageFlags();
    const bool                             onlyCompute =
        stages.HasFlag(RHIShaderStageFlagBits::eCompute) && (int64_t(stages) == int64_t(RHIShaderStageFlagBits::eCompute));
    if (!onlyCompute)
    {
        outError =
            "Shader '" + std::string(pass.programName.CStr()) + "' for compute pass must contain exclusively compute stage";
    }
    else
    {
        if (shader->GetModules().HasShaderStage(RHIShaderStage::eCompute))
        {
            outComputeSpirv = shader->GetModules().GetStageSPIRV(RHIShaderStage::eCompute);
            ExtractComputeWorkgroupSizeFromSpirv(outComputeSpirv, outLocalSize);
        }

        ok = true;
        if (pass.hasOfflineContract)
        {
            if (pass.offlineContract.workgroupSize[0] != 0u && outLocalSize[0] != 0u
                && pass.offlineContract.workgroupSize != outLocalSize)
            {
                outError = "Device shader '" + std::string(pass.programName.CStr())
                         + "' workgroup local size disagrees with host ProgramContract";
                ok       = false;
            }
            else if (outLocalSize[0] == 0u)
            {
                outLocalSize = pass.offlineContract.workgroupSize;
            }
        }

        if (ok)
        {
            const RHIShaderResourceDescriptorTable* srdTable = shader->GetSRDTable();
            if (srdTable == nullptr)
            {
                outError = "Device shader '" + std::string(pass.programName.CStr()) + "' has no reflection table";
                ok       = false;
            }
            else
            {
                for (const std::vector<RHIShaderResourceDescriptor>& setDescs : *srdTable)
                {
                    for (const RHIShaderResourceDescriptor& srd : setDescs)
                    {
                        if (srd.bindless)
                        {
                            continue;
                        }
                        bool bound = false;
                        for (const CompiledComputeBind& b : pass.binds)
                        {
                            if (std::string_view(b.glslName.CStr()) == srd.name)
                            {
                                bound = true;
                                break;
                            }
                        }
                        if (!bound)
                        {
                            outError = "Pass '" + std::string(pass.name.CStr()) + "' is missing required shader binding '"
                                     + srd.name + "'";
                            ok       = false;
                            break;
                        }
                    }
                    if (!ok)
                    {
                        break;
                    }
                }
            }
        }
    }
    return ok;
}

bool PrepareComputePass(RuntimeBuildState&   state,
                        const EvalContext&   evalCtx,
                        const CompiledPass&  pass,
                        PreparedComputePass& outPrep,
                        std::string&         outError)
{
    bool ok = false;
    outPrep.samplers.resize(pass.binds.size());
    outPrep.valueWords.resize(pass.binds.size());

    if (!state.desc.resolveShader)
    {
        outError = "Host did not supply a shader resolver for compute pass '" + std::string(pass.name.CStr()) + "'";
    }
    else
    {
        outPrep.shader = state.desc.resolveShader(pass.programName);
        if (outPrep.shader == nullptr)
        {
            outError = "Failed to resolve shader program '" + std::string(pass.programName.CStr()) + "'";
        }
        else
        {
            std::array<uint32_t, 3>  localSize{0u, 0u, 0u};
            std::span<const uint8_t> computeSpirv;
            ok          = ValidateLiveShaderInterface(pass, outPrep.shader, localSize, computeSpirv, outError);

            uint32_t wx = localSize[0];
            uint32_t wy = localSize[1];
            uint32_t wz = localSize[2];

            if (ok)
            {
                ok = EvalUInt32Runtime(evalCtx, pass.dispatchX, outPrep.gx, outError)
                  && EvalUInt32Runtime(evalCtx, pass.dispatchY, outPrep.gy, outError)
                  && EvalUInt32Runtime(evalCtx, pass.dispatchZ, outPrep.gz, outError);
            }
            if (ok && pass.hasWorkgroup)
            {
                uint32_t declWx = 0u;
                uint32_t declWy = 0u;
                uint32_t declWz = 0u;
                ok              = EvalUInt32Runtime(evalCtx, pass.workgroupX, declWx, outError)
                               && EvalUInt32Runtime(evalCtx, pass.workgroupY, declWy, outError)
                               && EvalUInt32Runtime(evalCtx, pass.workgroupZ, declWz, outError);
                if (ok)
                {
                    if (localSize[0] != 0u && (declWx != localSize[0] || declWy != localSize[1] || declWz != localSize[2]))
                    {
                        outError = "Declared workgroup size disagrees with device shader LocalSize";
                        ok       = false;
                    }
                    else
                    {
                        wx = declWx;
                        wy = declWy;
                        wz = declWz;
                    }
                }
            }

            if (ok && (wx == 0u || wy == 0u || wz == 0u))
            {
                outError = "Compute workgroup size could not be determined from shader reflection or pass declaration";
                ok       = false;
            }

            // Infer domain from offline contract or shader bindings if offline contract was omitted.
            DispatchDomain domain = DispatchDomain::e1D;
            if (pass.hasOfflineContract)
            {
                domain = pass.offlineContract.dispatchDomain;
            }
            else if (wz > 1u)
            {
                domain = DispatchDomain::e3D;
            }
            else if (wy > 1u)
            {
                domain = DispatchDomain::e2D;
            }

            const bool boundsChecked = pass.hasOfflineContract ? pass.offlineContract.boundsChecked : false;
            if (ok)
            {
                ok = ValidateDispatchDimensionsAndLimits(outPrep.gx, outPrep.gy, outPrep.gz, wx, wy, wz, domain, state.limits,
                                                         true, outError);
            }

            // Pre-evaluate all scalar value bindings first so elementCountBinding is available for every buffer check.
            bool     hasElemCount = false;
            uint64_t elemCount    = 0u;
            for (size_t bIdx = 0u; ok && bIdx < pass.binds.size(); ++bIdx)
            {
                const CompiledComputeBind&         b   = pass.binds[bIdx];
                const RHIShaderResourceDescriptor* srd = outPrep.shader->GetSRDByName(b.glslName.CStr());
                if (srd == nullptr)
                {
                    outError = "Binding '" + std::string(b.glslName.CStr()) + "' does not exist in shader '"
                             + std::string(pass.programName.CStr()) + "'";
                    ok       = false;
                }
                else if (srd->arraySize != 1u)
                {
                    outError = "Descriptor array binding '" + std::string(b.glslName.CStr()) + "' is not supported in v1";
                    ok       = false;
                }
                else if (!BindingKindMatchesSrd(b.kind, b.hasSampler, b.valueByteSize, *srd))
                {
                    outError = "Binding '" + std::string(b.glslName.CStr())
                             + "' disagrees with device shader reflection type or value layout";
                    ok       = false;
                }
                else if (b.accessKnownOffline && (b.writable != srd->writable || b.readable != srd->readable))
                {
                    outError = "Binding '" + std::string(b.glslName.CStr())
                             + "' read/write access disagrees with host ProgramContract";
                    ok       = false;
                }
                else if ((b.kind == ProgramBindingKind::eStorageBuffer || b.kind == ProgramBindingKind::eStorageImage)
                         && !srd->readable && !srd->writable)
                {
                    outError = "Storage binding '" + std::string(b.glslName.CStr()) + "' has neither read nor write access";
                    ok       = false;
                }
                else if (b.fullWrite && !srd->writable)
                {
                    outError = "'full_write' specified on read-only shader binding '" + std::string(b.glslName.CStr()) + "'";
                    ok       = false;
                }
                else if (b.kind == ProgramBindingKind::eValue)
                {
                    EvalValue ev;
                    bool      isDyn = false;
                    if (!EvalExprNode(evalCtx, b.valueExpr, ev, isDyn, outError) || isDyn)
                    {
                        ok = false;
                    }
                    else if (!ScalarKindMatchesExprType(b.requiredScalarKind, ev.type))
                    {
                        outError =
                            "Value binding '" + std::string(b.glslName.CStr()) + "' scalar type disagrees with host contract";
                        ok = false;
                    }
                    else if (ev.type == ExprValueType::eUInt)
                    {
                        if (ev.uintVal > static_cast<uint64_t>((std::numeric_limits<uint32_t>::max)()))
                        {
                            outError = "Value binding '" + std::string(b.glslName.CStr()) + "' exceeds uint32 range";
                            ok       = false;
                        }
                        else
                        {
                            outPrep.valueWords[bIdx] = static_cast<uint32_t>(ev.uintVal);
                            if (bIdx == pass.elementCountBindIndex)
                            {
                                hasElemCount = true;
                                elemCount    = ev.uintVal;
                            }
                        }
                    }
                    else if (ev.type == ExprValueType::eFloat)
                    {
                        uint32_t bits = 0u;
                        std::memcpy(&bits, &ev.floatVal, sizeof(bits));
                        outPrep.valueWords[bIdx] = bits;
                    }
                    else if (ev.type == ExprValueType::eBool)
                    {
                        outPrep.valueWords[bIdx] = ev.boolVal ? 1u : 0u;
                    }
                    else
                    {
                        outError = "Unsupported scalar type for value binding '" + std::string(b.glslName.CStr()) + "'";
                        ok       = false;
                    }
                }
            }

            if (ok && pass.elementCountBindIndex != kInvalidAstIndex && !hasElemCount)
            {
                outError = "Required uint32 element count binding was not evaluated";
                ok       = false;
            }

            // Validate every resource/sampler binding against live usage, formats, bounds, and access.
            for (size_t bIdx = 0u; ok && bIdx < pass.binds.size(); ++bIdx)
            {
                const CompiledComputeBind& b = pass.binds[bIdx];
                if (b.kind == ProgramBindingKind::eValue)
                {
                    continue;
                }
                if (b.kind == ProgramBindingKind::eSampler)
                {
                    if (!state.desc.resolveSampler)
                    {
                        outError = "Host did not supply a sampler resolver";
                        ok       = false;
                    }
                    else
                    {
                        outPrep.samplers[bIdx] = state.desc.resolveSampler(b.samplerName);
                        if (outPrep.samplers[bIdx] == nullptr)
                        {
                            outError = "Failed to resolve host sampler '" + std::string(b.samplerName.CStr()) + "'";
                            ok       = false;
                        }
                    }
                    continue;
                }

                const RHIShaderResourceDescriptor* srd   = outPrep.shader->GetSRDByName(b.glslName.CStr());
                const CompiledVersion&             ver   = state.desc.versions[b.versionIndex];
                const CompiledResource&            alloc = state.desc.resources[ver.allocIndex];

                if (b.hasSampler)
                {
                    if (!state.desc.resolveSampler)
                    {
                        outError = "Host did not supply a sampler resolver";
                        ok       = false;
                    }
                    else
                    {
                        outPrep.samplers[bIdx] = state.desc.resolveSampler(b.samplerName);
                        if (outPrep.samplers[bIdx] == nullptr)
                        {
                            outError = "Failed to resolve host sampler '" + std::string(b.samplerName.CStr()) + "'";
                            ok       = false;
                        }
                    }
                }

                if (ok && srd->writable)
                {
                    if (ver.versionNumber == 0u)
                    {
                        outError = "Writable shader binding '" + std::string(b.glslName.CStr())
                                 + "' requires an explicit 'version', not base resource '" + std::string(ver.name.CStr()) + "'";
                        ok       = false;
                    }
                    else if (srd->readable && !state.versionDefined[ver.prevVersionIndex])
                    {
                        outError =
                            "Read-write shader binding '" + std::string(b.glslName.CStr()) + "' reads undefined prior version";
                        ok = false;
                    }
                    else if (!b.fullWrite && !state.versionDefined[ver.prevVersionIndex])
                    {
                        outError =
                            "Partial write without 'full_write' on undefined resource '" + std::string(ver.name.CStr()) + "'";
                        ok = false;
                    }
                }
                else if (ok && !state.versionDefined[b.versionIndex])
                {
                    outError = "Read of unwritten/undefined resource '" + std::string(ver.name.CStr()) + "' in binding '"
                             + std::string(b.glslName.CStr()) + "'";
                    ok       = false;
                }

                if (ok)
                {
                    bool overrun = false;
                    if (b.kind == ProgramBindingKind::eStorageBuffer)
                    {
                        if (!state.bufUsages[ver.allocIndex].HasFlag(RHIBufferUsageFlagBits::eStorageBuffer))
                        {
                            outError = "Buffer '" + std::string(alloc.name.CStr()) + "' lacks StorageBuffer usage";
                            ok       = false;
                        }
                        else if (state.bufSizes[ver.allocIndex] > static_cast<uint64_t>(state.limits.maxStorageBufferRange))
                        {
                            outError = "Buffer '" + std::string(alloc.name.CStr()) + "' exceeds device maxStorageBufferRange";
                            ok       = false;
                        }
                        else
                        {
                            // Validate linear bounds on ALL bound storage buffers (both readable inputs AND writable outputs!).
                            ok = ValidateLinearBufferBounds(outPrep.gx, wx, domain, boundsChecked, hasElemCount, elemCount,
                                                            state.bufSizes[ver.allocIndex], b.elementByteSize, srd->writable,
                                                            b.fullWrite, outError, overrun);
                        }
                    }
                    else if (b.kind == ProgramBindingKind::eUniformBuffer)
                    {
                        if (!state.bufUsages[ver.allocIndex].HasFlag(RHIBufferUsageFlagBits::eUniformBuffer))
                        {
                            outError = "Buffer '" + std::string(alloc.name.CStr()) + "' lacks UniformBuffer usage";
                            ok       = false;
                        }
                    }
                    else if (b.kind == ProgramBindingKind::eStorageImage)
                    {
                        DataFormat requiredImgFmt = b.requiredImageFormat;
                        if (requiredImgFmt == DataFormat::eUndefined && !computeSpirv.empty())
                        {
                            ExtractStorageImageFormatFromSpirv(computeSpirv, b.glslName.CStr(), requiredImgFmt);
                        }
                        if (!state.texUsages[ver.allocIndex].HasFlag(RHITextureUsageFlagBits::eStorage))
                        {
                            outError = "Texture '" + std::string(alloc.name.CStr()) + "' lacks Storage usage";
                            ok       = false;
                        }
                        else if (requiredImgFmt != DataFormat::eUndefined && state.texFormats[ver.allocIndex] != requiredImgFmt)
                        {
                            outError = "Storage image '" + std::string(alloc.name.CStr())
                                     + "' format disagrees with shader image format requirement";
                            ok       = false;
                        }
                        else
                        {
                            ok = ValidateStorageImageCoverage(outPrep.gx, outPrep.gy, wx, wy, domain, boundsChecked,
                                                              state.texWidths[ver.allocIndex], state.texHeights[ver.allocIndex],
                                                              srd->writable, b.fullWrite, outError, overrun);
                        }
                    }
                    else if (b.kind == ProgramBindingKind::eSampledTexture)
                    {
                        if (!b.hasSampler || outPrep.samplers[bIdx] == nullptr)
                        {
                            outError = "Sampled texture binding '" + std::string(b.glslName.CStr())
                                     + "' requires a valid host sampler";
                            ok       = false;
                        }
                        else if (!state.texUsages[ver.allocIndex].HasFlag(RHITextureUsageFlagBits::eSampled))
                        {
                            outError = "Texture '" + std::string(alloc.name.CStr()) + "' lacks Sampled usage";
                            ok       = false;
                        }
                    }
                }

                if (ok && srd->writable)
                {
                    state.versionDefined[b.versionIndex] = true;
                }
            }
        }
    }
    return ok;
}

bool PrepareTransferPass(RuntimeBuildState&    state,
                         const EvalContext&    evalCtx,
                         const CompiledPass&   pass,
                         PreparedTransferPass& outPrep,
                         std::string&          outError)
{
    bool ok = true;
    outPrep.bufferRegions.reserve(pass.copyBuffers.size());

    for (const CompiledCopyBuffer& copy : pass.copyBuffers)
    {
        if (!ok)
        {
            break;
        }
        const CompiledVersion& srcVer = state.desc.versions[copy.srcVersion];
        const CompiledVersion& dstVer = state.desc.versions[copy.dstVersion];
        uint64_t               srcOff = 0u;
        uint64_t               dstOff = 0u;
        uint64_t               size   = 0u;

        if (!state.versionDefined[copy.srcVersion])
        {
            outError = "copy_buffer reads unwritten/undefined source '" + std::string(srcVer.name.CStr()) + "'";
            ok       = false;
        }
        else if (!state.bufUsages[srcVer.allocIndex].HasFlag(RHIBufferUsageFlagBits::eTransferSrcBuffer))
        {
            outError = "copy_buffer source lacks TransferSrcBuffer usage";
            ok       = false;
        }
        else if (!state.bufUsages[dstVer.allocIndex].HasFlag(RHIBufferUsageFlagBits::eTransferDstBuffer))
        {
            outError = "copy_buffer destination lacks TransferDstBuffer usage";
            ok       = false;
        }
        else if (!EvalUInt64Runtime(evalCtx, copy.srcOffsetExpr, srcOff, outError)
                 || !EvalUInt64Runtime(evalCtx, copy.dstOffsetExpr, dstOff, outError)
                 || !EvalUInt64Runtime(evalCtx, copy.sizeExpr, size, outError))
        {
            ok = false;
        }
        else
        {
            const uint64_t srcSize = state.bufSizes[srcVer.allocIndex];
            const uint64_t dstSize = state.bufSizes[dstVer.allocIndex];
            if (size == 0u || srcOff > srcSize || size > srcSize - srcOff || dstOff > dstSize || size > dstSize - dstOff)
            {
                outError = "copy_buffer range exceeds source or destination buffer bounds";
                ok       = false;
            }
            else if (srcVer.allocIndex == dstVer.allocIndex && (srcOff < dstOff + size && dstOff < srcOff + size))
            {
                outError = "copy_buffer source and destination ranges overlap on the same buffer";
                ok       = false;
            }
            else
            {
                const bool fullDst = (dstOff == 0u && size == dstSize);
                if (!fullDst && !state.versionDefined[dstVer.prevVersionIndex])
                {
                    outError = "Partial copy_buffer into undefined buffer leaves destination bytes uninitialized";
                    ok       = false;
                }
                else
                {
                    outPrep.bufferRegions.push_back(RHIBufferCopyRegion{srcOff, dstOff, size});
                    state.versionDefined[copy.dstVersion] = true;
                }
            }
        }
    }

    for (const CompiledCopyTexture& copy : pass.copyTextures)
    {
        if (!ok)
        {
            break;
        }
        const CompiledVersion& srcVer = state.desc.versions[copy.srcVersion];
        const CompiledVersion& dstVer = state.desc.versions[copy.dstVersion];
        if (!state.versionDefined[copy.srcVersion])
        {
            outError = "copy_texture reads unwritten/undefined source '" + std::string(srcVer.name.CStr()) + "'";
            ok       = false;
        }
        else if (srcVer.allocIndex == dstVer.allocIndex)
        {
            outError = "copy_texture cannot alias source and destination to the same texture allocation";
            ok       = false;
        }
        else if (!state.texUsages[srcVer.allocIndex].HasFlag(RHITextureUsageFlagBits::eTransferSrc))
        {
            outError = "copy_texture source lacks TransferSrc usage";
            ok       = false;
        }
        else if (!state.texUsages[dstVer.allocIndex].HasFlag(RHITextureUsageFlagBits::eTransferDst))
        {
            outError = "copy_texture destination lacks TransferDst usage";
            ok       = false;
        }
        else if (!ValidateV1SingleColor2DTexture(srcVer.name.CStr(), state.texIs2D[srcVer.allocIndex],
                                                 state.texWidths[srcVer.allocIndex], state.texHeights[srcVer.allocIndex],
                                                 state.texDepths[srcVer.allocIndex], state.texMipmaps[srcVer.allocIndex],
                                                 state.texArrayLayers[srcVer.allocIndex], state.texSamples[srcVer.allocIndex],
                                                 state.texFormats[srcVer.allocIndex], outError)
                 || !ValidateV1SingleColor2DTexture(
                     dstVer.name.CStr(), state.texIs2D[dstVer.allocIndex], state.texWidths[dstVer.allocIndex],
                     state.texHeights[dstVer.allocIndex], state.texDepths[dstVer.allocIndex],
                     state.texMipmaps[dstVer.allocIndex], state.texArrayLayers[dstVer.allocIndex],
                     state.texSamples[dstVer.allocIndex], state.texFormats[dstVer.allocIndex], outError))
        {
            ok = false;
        }
        else if (state.texFormats[srcVer.allocIndex] != state.texFormats[dstVer.allocIndex]
                 || state.texSamples[srcVer.allocIndex] != state.texSamples[dstVer.allocIndex])
        {
            outError = "copy_texture requires matching formats and sample counts";
            ok       = false;
        }
        else if (state.texWidths[srcVer.allocIndex] != state.texWidths[dstVer.allocIndex]
                 || state.texHeights[srcVer.allocIndex] != state.texHeights[dstVer.allocIndex])
        {
            outError = "copy_texture requires matching texture extents (partial texture copy rejected)";
            ok       = false;
        }
        else
        {
            state.versionDefined[copy.dstVersion] = true;
        }
    }
    return ok;
}

bool ValidateLiveRasterShaderInterface(const CompiledPass&                     pass,
                                       RHIShader*                              shader,
                                       HeapVector<ProgramColorOutputContract>& outFragOutputs,
                                       bool&                                   outFragMayDiscard,
                                       std::string&                            outError)
{
    bool ok           = false;
    outFragMayDiscard = true;
    outFragOutputs.clear();

    const RHIFlags<RHIShaderStageFlagBits> stages = shader->GetStageFlags();
    constexpr int64_t kVertFrag = int64_t(RHIShaderStageFlagBits::eVertex) | int64_t(RHIShaderStageFlagBits::eFragment);
    if (int64_t(stages) != kVertFrag)
    {
        outError = "Shader '" + std::string(pass.programName.CStr())
                 + "' for fullscreen raster pass must contain exclusively vertex and fragment stages";
    }
    else
    {
        bool                      hasVertexInputs = false;
        const RHIShaderCreateInfo createInfo      = shader->GetCreateInfo();
        if (createInfo.reflection.has_value() && !createInfo.reflection->vertexInputAttributes.empty())
        {
            hasVertexInputs = true;
        }
        else if (shader->GetModules().HasShaderStage(RHIShaderStage::eVertex))
        {
            ExtractVertexHasInputsFromSpirv(shader->GetModules().GetStageSPIRV(RHIShaderStage::eVertex), hasVertexInputs);
        }

        if (hasVertexInputs)
        {
            outError = "Shader '" + std::string(pass.programName.CStr())
                     + "' requires vertex input attributes and cannot be used with 'draw_fullscreen'";
        }
        else if (!shader->GetModules().HasShaderStage(RHIShaderStage::eFragment)
                 || !ExtractFragmentColorOutputsFromSpirv(shader->GetModules().GetStageSPIRV(RHIShaderStage::eFragment),
                                                          outFragOutputs)
                 || !ExtractFragmentMayDiscardFromSpirv(shader->GetModules().GetStageSPIRV(RHIShaderStage::eFragment),
                                                        outFragMayDiscard))
        {
            outError = "Failed to inspect fragment color outputs for shader '" + std::string(pass.programName.CStr()) + "'";
        }
        else
        {
            ok = true;
            if (pass.hasOfflineContract && pass.offlineContract.hasColorOutputInfo)
            {
                if (outFragOutputs.size() != pass.offlineContract.colorOutputs.size())
                {
                    outError = "Device shader '" + std::string(pass.programName.CStr())
                             + "' fragment output count disagrees with host ProgramContract";
                    ok       = false;
                }
                else
                {
                    for (const ProgramColorOutputContract& liveOut : outFragOutputs)
                    {
                        const ProgramColorOutputContract* offlineOut = pass.offlineContract.FindColorOutput(liveOut.location);
                        if (offlineOut == nullptr || offlineOut->type != liveOut.type)
                        {
                            outError = "Device shader '" + std::string(pass.programName.CStr())
                                     + "' fragment output location/type disagrees with host ProgramContract";
                            ok       = false;
                            break;
                        }
                    }
                }
            }

            if (ok)
            {
                for (const ProgramColorOutputContract& fragOut : outFragOutputs)
                {
                    bool covered = false;
                    for (const CompiledColorAttachment& att : pass.colorAttachments)
                    {
                        if (att.slot == fragOut.location)
                        {
                            covered = true;
                            break;
                        }
                    }
                    if (!covered)
                    {
                        outError = "Raster pass '" + std::string(pass.name.CStr())
                                 + "' is missing color_attachment for fragment shader output location "
                                 + std::to_string(fragOut.location);
                        ok       = false;
                        break;
                    }
                }
            }

            if (ok)
            {
                const RHIShaderResourceDescriptorTable* srdTable = shader->GetSRDTable();
                if (srdTable == nullptr)
                {
                    outError = "Device shader '" + std::string(pass.programName.CStr()) + "' has no reflection table";
                    ok       = false;
                }
                else
                {
                    for (const std::vector<RHIShaderResourceDescriptor>& setDescs : *srdTable)
                    {
                        for (const RHIShaderResourceDescriptor& srd : setDescs)
                        {
                            if (srd.bindless)
                            {
                                continue;
                            }
                            bool bound = false;
                            for (const CompiledComputeBind& b : pass.binds)
                            {
                                if (std::string_view(b.glslName.CStr()) == srd.name)
                                {
                                    bound = true;
                                    break;
                                }
                            }
                            if (!bound)
                            {
                                outError = "Raster pass '" + std::string(pass.name.CStr())
                                         + "' is missing required shader binding '" + srd.name + "'";
                                ok       = false;
                                break;
                            }
                        }
                        if (!ok)
                        {
                            break;
                        }
                    }
                }
            }
        }
    }
    return ok;
}

bool PrepareRasterPass(RuntimeBuildState&  state,
                       const EvalContext&  evalCtx,
                       const CompiledPass& pass,
                       PreparedRasterPass& outPrep,
                       std::string&        outError)
{
    bool ok = false;
    outPrep.samplers.resize(pass.binds.size());
    outPrep.valueWords.resize(pass.binds.size());

    if (!state.desc.resolveShader)
    {
        outError = "Host did not supply a shader resolver for raster pass '" + std::string(pass.name.CStr()) + "'";
    }
    else if (!pass.hasViewport || pass.colorAttachments.empty())
    {
        outError = "Raster pass '" + std::string(pass.name.CStr()) + "' is missing viewport or color attachments";
    }
    else
    {
        outPrep.shader = state.desc.resolveShader(pass.programName);
        if (outPrep.shader == nullptr)
        {
            outError = "Failed to resolve shader program '" + std::string(pass.programName.CStr()) + "'";
        }
        else
        {
            HeapVector<ProgramColorOutputContract> fragOutputs;
            bool                                   fragMayDiscard = true;
            ok = ValidateLiveRasterShaderInterface(pass, outPrep.shader, fragOutputs, fragMayDiscard, outError);

            const uint32_t maxSlots = (state.limits.maxColorAttachments < MAX_NUM_COLOR_ATTACHMENTS)
                                        ? state.limits.maxColorAttachments
                                        : static_cast<uint32_t>(MAX_NUM_COLOR_ATTACHMENTS);
            if (ok && pass.colorAttachments.size() > maxSlots)
            {
                outError = "Raster pass '" + std::string(pass.name.CStr()) + "' exceeds device maxColorAttachments";
                ok       = false;
            }

            HeapVector<size_t>   readAllocIndices;
            HeapVector<uint64_t> readPhysicalIds;

            for (size_t bIdx = 0u; ok && bIdx < pass.binds.size(); ++bIdx)
            {
                const CompiledComputeBind&         b   = pass.binds[bIdx];
                const RHIShaderResourceDescriptor* srd = outPrep.shader->GetSRDByName(b.glslName.CStr());
                if (srd == nullptr)
                {
                    outError = "Binding '" + std::string(b.glslName.CStr()) + "' does not exist in shader '"
                             + std::string(pass.programName.CStr()) + "'";
                    ok       = false;
                }
                else if (srd->arraySize != 1u)
                {
                    outError = "Descriptor array binding '" + std::string(b.glslName.CStr()) + "' is not supported in v1";
                    ok       = false;
                }
                else if (b.kind == ProgramBindingKind::eStorageBuffer || b.kind == ProgramBindingKind::eStorageImage
                         || srd->writable)
                {
                    outError = "Writable/storage binding '" + std::string(b.glslName.CStr())
                             + "' is not supported in v1 fullscreen raster passes";
                    ok       = false;
                }
                else if (!BindingKindMatchesSrd(b.kind, b.hasSampler, b.valueByteSize, *srd))
                {
                    outError = "Binding '" + std::string(b.glslName.CStr())
                             + "' disagrees with device shader reflection type or value layout";
                    ok       = false;
                }
                else if (b.kind == ProgramBindingKind::eValue)
                {
                    EvalValue ev;
                    bool      isDyn = false;
                    if (!EvalExprNode(evalCtx, b.valueExpr, ev, isDyn, outError) || isDyn)
                    {
                        ok = false;
                    }
                    else if (!ScalarKindMatchesExprType(b.requiredScalarKind, ev.type))
                    {
                        outError =
                            "Value binding '" + std::string(b.glslName.CStr()) + "' scalar type disagrees with host contract";
                        ok = false;
                    }
                    else if (ev.type == ExprValueType::eUInt)
                    {
                        if (ev.uintVal > static_cast<uint64_t>((std::numeric_limits<uint32_t>::max)()))
                        {
                            outError = "Value binding '" + std::string(b.glslName.CStr()) + "' exceeds uint32 range";
                            ok       = false;
                        }
                        else
                        {
                            outPrep.valueWords[bIdx] = static_cast<uint32_t>(ev.uintVal);
                        }
                    }
                    else if (ev.type == ExprValueType::eFloat)
                    {
                        uint32_t bits = 0u;
                        std::memcpy(&bits, &ev.floatVal, sizeof(bits));
                        outPrep.valueWords[bIdx] = bits;
                    }
                    else if (ev.type == ExprValueType::eBool)
                    {
                        outPrep.valueWords[bIdx] = ev.boolVal ? 1u : 0u;
                    }
                    else
                    {
                        outError = "Unsupported scalar type for value binding '" + std::string(b.glslName.CStr()) + "'";
                        ok       = false;
                    }
                }
                else if (b.kind == ProgramBindingKind::eSampler)
                {
                    if (!state.desc.resolveSampler)
                    {
                        outError = "Host did not supply a sampler resolver";
                        ok       = false;
                    }
                    else
                    {
                        outPrep.samplers[bIdx] = state.desc.resolveSampler(b.samplerName);
                        if (outPrep.samplers[bIdx] == nullptr)
                        {
                            outError = "Failed to resolve host sampler '" + std::string(b.samplerName.CStr()) + "'";
                            ok       = false;
                        }
                    }
                }
                else if (b.kind == ProgramBindingKind::eSampledTexture)
                {
                    const CompiledVersion&  ver   = state.desc.versions[b.versionIndex];
                    const CompiledResource& alloc = state.desc.resources[ver.allocIndex];
                    if (!b.hasSampler || !state.desc.resolveSampler)
                    {
                        outError =
                            "Sampled texture binding '" + std::string(b.glslName.CStr()) + "' requires a host sampler resolver";
                        ok = false;
                    }
                    else
                    {
                        outPrep.samplers[bIdx] = state.desc.resolveSampler(b.samplerName);
                        if (outPrep.samplers[bIdx] == nullptr)
                        {
                            outError = "Failed to resolve host sampler '" + std::string(b.samplerName.CStr()) + "'";
                            ok       = false;
                        }
                        else if (!state.versionDefined[b.versionIndex])
                        {
                            outError = "Sampled texture binding '" + std::string(b.glslName.CStr())
                                     + "' reads unwritten/undefined texture '" + std::string(ver.name.CStr()) + "'";
                            ok       = false;
                        }
                        else if (!state.texUsages[ver.allocIndex].HasFlag(RHITextureUsageFlagBits::eSampled))
                        {
                            outError = "Texture '" + std::string(alloc.name.CStr()) + "' lacks Sampled usage";
                            ok       = false;
                        }
                        else
                        {
                            readAllocIndices.push_back(ver.allocIndex);
                            if (state.allocPhysicalIds[ver.allocIndex] != 0u)
                            {
                                readPhysicalIds.push_back(state.allocPhysicalIds[ver.allocIndex]);
                            }
                        }
                    }
                }
                else if (b.kind == ProgramBindingKind::eUniformBuffer)
                {
                    const CompiledVersion&  ver   = state.desc.versions[b.versionIndex];
                    const CompiledResource& alloc = state.desc.resources[ver.allocIndex];
                    if (!state.versionDefined[b.versionIndex])
                    {
                        outError = "Uniform buffer binding '" + std::string(b.glslName.CStr())
                                 + "' reads unwritten/undefined buffer '" + std::string(ver.name.CStr()) + "'";
                        ok       = false;
                    }
                    else if (!state.bufUsages[ver.allocIndex].HasFlag(RHIBufferUsageFlagBits::eUniformBuffer))
                    {
                        outError = "Buffer '" + std::string(alloc.name.CStr()) + "' lacks UniformBuffer usage";
                        ok       = false;
                    }
                    else if (srd->blockSize > 0u && state.bufSizes[ver.allocIndex] < srd->blockSize)
                    {
                        outError = "Uniform buffer '" + std::string(alloc.name.CStr())
                                 + "' is smaller than reflected uniform block size";
                        ok       = false;
                    }
                }
            }

            uint64_t vpX = 0u;
            uint64_t vpY = 0u;
            uint64_t vpW = 0u;
            uint64_t vpH = 0u;
            if (ok)
            {
                ok = EvalUInt64Runtime(evalCtx, pass.viewportX, vpX, outError)
                  && EvalUInt64Runtime(evalCtx, pass.viewportY, vpY, outError)
                  && EvalUInt64Runtime(evalCtx, pass.viewportW, vpW, outError)
                  && EvalUInt64Runtime(evalCtx, pass.viewportH, vpH, outError);
            }

            uint32_t             firstW = 0u;
            uint32_t             firstH = 0u;
            HeapVector<size_t>   writeAllocIndices;
            HeapVector<uint64_t> writePhysicalIds;

            for (size_t aIdx = 0u; ok && aIdx < pass.colorAttachments.size(); ++aIdx)
            {
                const CompiledColorAttachment& att        = pass.colorAttachments[aIdx];
                const CompiledVersion&         ver        = state.desc.versions[att.versionIndex];
                const CompiledResource&        alloc      = state.desc.resources[ver.allocIndex];

                const ProgramColorOutputContract* fragOut = nullptr;
                for (const ProgramColorOutputContract& fo : fragOutputs)
                {
                    if (fo.location == att.slot)
                    {
                        fragOut = &fo;
                        break;
                    }
                }

                if (att.slot != static_cast<uint32_t>(aIdx))
                {
                    outError = "Raster pass color attachment slots must be contiguous starting at 0";
                    ok       = false;
                }
                else if (fragOut == nullptr)
                {
                    outError = "color_attachment slot " + std::to_string(att.slot)
                             + " has no matching fragment shader output in '" + std::string(pass.programName.CStr()) + "'";
                    ok       = false;
                }
                else if (ver.versionNumber == 0u)
                {
                    outError = "color_attachment target must be an explicit 'version', not base texture '"
                             + std::string(ver.name.CStr()) + "'";
                    ok       = false;
                }
                else if (!state.texUsages[ver.allocIndex].HasFlag(RHITextureUsageFlagBits::eColorAttachment))
                {
                    outError = "Texture '" + std::string(alloc.name.CStr()) + "' lacks ColorAttachment usage";
                    ok       = false;
                }
                else if (!ValidateV1SingleColor2DTexture(ver.name.CStr(), state.texIs2D[ver.allocIndex],
                                                         state.texWidths[ver.allocIndex], state.texHeights[ver.allocIndex],
                                                         state.texDepths[ver.allocIndex], state.texMipmaps[ver.allocIndex],
                                                         state.texArrayLayers[ver.allocIndex], state.texSamples[ver.allocIndex],
                                                         state.texFormats[ver.allocIndex], outError))
                {
                    ok = false;
                }
                else if (!FormatMatchesFragmentOutputType(state.texFormats[ver.allocIndex], fragOut->type))
                {
                    outError = "color_attachment '" + std::string(ver.name.CStr())
                             + "' format disagrees with fragment shader output type at location " + std::to_string(att.slot);
                    ok       = false;
                }
                else
                {
                    const uint32_t attW   = state.texWidths[ver.allocIndex];
                    const uint32_t attH   = state.texHeights[ver.allocIndex];
                    const uint64_t physId = state.allocPhysicalIds[ver.allocIndex];

                    for (const size_t rAlloc : readAllocIndices)
                    {
                        if (rAlloc == ver.allocIndex)
                        {
                            outError = "Incompatible alias: raster pass reads and writes the same texture '"
                                     + std::string(alloc.name.CStr()) + "'";
                            ok       = false;
                            break;
                        }
                    }
                    for (const uint64_t rPhys : readPhysicalIds)
                    {
                        if (ok && physId != 0u && rPhys == physId)
                        {
                            outError = "Incompatible physical texture alias between sampled input and color attachment";
                            ok       = false;
                            break;
                        }
                    }
                    for (const size_t wAlloc : writeAllocIndices)
                    {
                        if (ok && wAlloc == ver.allocIndex)
                        {
                            outError = "Incompatible alias: multiple color attachments target the same texture allocation";
                            ok       = false;
                            break;
                        }
                    }
                    for (const uint64_t wPhys : writePhysicalIds)
                    {
                        if (ok && physId != 0u && wPhys == physId)
                        {
                            outError = "Incompatible physical texture alias across multiple color attachments";
                            ok       = false;
                            break;
                        }
                    }

                    if (ok)
                    {
                        if (aIdx == 0u)
                        {
                            firstW = attW;
                            firstH = attH;
                        }
                        else if (attW != firstW || attH != firstH)
                        {
                            outError = "Color attachments in raster pass '" + std::string(pass.name.CStr())
                                     + "' have mismatched extents";
                            ok       = false;
                        }
                    }

                    bool fullCoverage = false;
                    if (ok)
                    {
                        ok = ValidateRasterViewportAgainstAttachment(vpX, vpY, vpW, vpH, attW, attH, fullCoverage, outError);
                    }

                    if (ok)
                    {
                        const bool prevDefined = state.versionDefined[ver.prevVersionIndex];
                        const bool hasFullCoverageGuarantee =
                            pass.hasOfflineContract && pass.offlineContract.guaranteesFullRasterCoverage && !fragMayDiscard;

                        if (att.fullWrite && !hasFullCoverageGuarantee)
                        {
                            outError = "'full_write' on color_attachment '" + std::string(ver.name.CStr())
                                     + "' requires a host ProgramContract guaranteeing full raster coverage without discard";
                            ok       = false;
                        }
                        else if (att.loadOp == RHIRenderTargetLoadOp::eLoad && !prevDefined)
                        {
                            outError = "Invalid 'load: load' on color_attachment '" + std::string(ver.name.CStr())
                                     + "' with undefined prior contents";
                            ok       = false;
                        }
                        else if (att.loadOp == RHIRenderTargetLoadOp::eNone && att.storeOp == RHIRenderTargetStoreOp::eStore)
                        {
                            if (!att.fullWrite || !fullCoverage || !hasFullCoverageGuarantee)
                            {
                                outError = "color_attachment '" + std::string(ver.name.CStr())
                                         + "' with 'load: none' and 'store: store' requires 'full_write', full-attachment "
                                           "viewport, and host full raster coverage guarantee";
                                ok       = false;
                            }
                        }
                        else if (att.loadOp == RHIRenderTargetLoadOp::eClear && !fullCoverage && !prevDefined)
                        {
                            outError = "Partial-viewport 'load: clear' on undefined color_attachment '"
                                     + std::string(ver.name.CStr()) + "' leaves outer pixels undefined";
                            ok       = false;
                        }
                    }

                    if (ok)
                    {
                        writeAllocIndices.push_back(ver.allocIndex);
                        if (physId != 0u)
                        {
                            writePhysicalIds.push_back(physId);
                        }
                        state.versionDefined[att.versionIndex] = (att.storeOp == RHIRenderTargetStoreOp::eStore);
                    }
                }
            }

            if (ok)
            {
                outPrep.vpX = static_cast<int32_t>(vpX);
                outPrep.vpY = static_cast<int32_t>(vpY);
                outPrep.vpW = static_cast<int32_t>(vpW);
                outPrep.vpH = static_cast<int32_t>(vpH);
            }
        }
    }

    return ok;
}

void ApplyPassShaderBindings(RuntimeBuildState&             state,
                             const CompiledPass&            pass,
                             RHIShader*                     shader,
                             const HeapVector<RHISampler*>& samplers,
                             const HeapVector<uint32_t>&    valueWords,
                             rc::RDGPassDescBase&           passDesc)
{
    for (size_t bIdx = 0u; bIdx < pass.binds.size(); ++bIdx)
    {
        const CompiledComputeBind&    b = pass.binds[bIdx];
        const rc::RDGContentGuarantee guarantee =
            b.fullWrite ? rc::RDGContentGuarantee::eFullWrite : rc::RDGContentGuarantee::eNone;
        if (b.kind == ProgramBindingKind::eStorageBuffer)
        {
            passDesc.BindStorageBuffer(b.glslName, state.versionBuffers[b.versionIndex], guarantee);
        }
        else if (b.kind == ProgramBindingKind::eUniformBuffer)
        {
            passDesc.BindUniformBuffer(b.glslName, state.versionBuffers[b.versionIndex]);
        }
        else if (b.kind == ProgramBindingKind::eStorageImage)
        {
            passDesc.BindStorageImage(b.glslName, state.versionTextures[b.versionIndex], guarantee);
        }
        else if (b.kind == ProgramBindingKind::eSampledTexture)
        {
            passDesc.BindSampledTexture(b.glslName, samplers[bIdx], state.versionTextures[b.versionIndex]);
        }
        else if (b.kind == ProgramBindingKind::eSampler)
        {
            passDesc.BindSampler(b.glslName, samplers[bIdx]);
        }
        else if (b.kind == ProgramBindingKind::eValue)
        {
            const RHIShaderResourceDescriptor* srd        = shader->GetSRDByName(b.glslName.CStr());
            const uint32_t                     uploadSize = (srd != nullptr && srd->blockSize == 16u) ? 16u : b.valueByteSize;
            std::array<uint32_t, 4>            padded{valueWords[bIdx], 0u, 0u, 0u};
            passDesc.BindValue(b.glslName, padded.data(), uploadSize);
        }
    }
}

void RecordComputePass(RuntimeBuildState& state, const CompiledPass& pass, const PreparedComputePass& prep)
{
    rc::RDGComputePassDesc passDesc;
    passDesc.SetPassTag(pass.name);
    passDesc.SetShader(prep.shader);
    passDesc.allowCulling = pass.allowCulling;
    ApplyPassShaderBindings(state, pass, prep.shader, prep.samplers, prep.valueWords, passDesc);

    const uint32_t gx = prep.gx;
    const uint32_t gy = prep.gy;
    const uint32_t gz = prep.gz;
    state.build.Graph().AddComputePass(std::move(passDesc)).RecordPassCommands([gx, gy, gz](rc::RDGPassCmdEncoder& encoder) {
        encoder.Dispatch(gx, static_cast<int32_t>(gy), static_cast<int32_t>(gz));
    });
}

void RecordRasterPass(RuntimeBuildState& state, const CompiledPass& pass, const PreparedRasterPass& prep)
{
    rc::RDGGraphicsPassDesc passDesc;
    passDesc.SetPassTag(pass.name);
    passDesc.SetShader(prep.shader);
    passDesc.allowCulling                               = pass.allowCulling;
    passDesc.pipelineStates.rasterizationState.cullMode = RHIPolygonCullMode::eDisabled;
    passDesc.pipelineStates.depthStencilState =
        RHIGfxPipelineDepthStencilState::Create(false, false, RHIDepthCompareOperator::eAlways);
    passDesc.pipelineStates.dynamicStates.Enable(RHIDynamicState::eScissor, RHIDynamicState::eViewport);
    passDesc.SetRenderArea(prep.vpX, prep.vpY, prep.vpW, prep.vpH);

    for (const CompiledColorAttachment& att : pass.colorAttachments)
    {
        passDesc.pipelineStates.colorBlendState.AddAttachment();
        passDesc.AddColorOutput(state.versionTextures[att.versionIndex], att.loadOp, att.storeOp, att.fullWrite);
    }

    ApplyPassShaderBindings(state, pass, prep.shader, prep.samplers, prep.valueWords, passDesc);

    state.build.Graph().AddGraphicsPass(std::move(passDesc)).RecordPassCommands([](rc::RDGPassCmdEncoder& encoder) {
        encoder.Draw(3u, 1u, 0u, 0u);
    });
}

void RecordTransferPass(RuntimeBuildState& state, const CompiledPass& pass, const PreparedTransferPass& prep)
{
    rc::RDGTransferPassCmdRecorder recorder = state.build.Graph().AddTransferPass(pass.name);
    if (pass.neverCull)
    {
        recorder.NeverCull();
    }
    for (size_t cIdx = 0u; cIdx < pass.copyBuffers.size(); ++cIdx)
    {
        const CompiledCopyBuffer& copy = pass.copyBuffers[cIdx];
        recorder.CopyBuffer(state.versionBuffers[copy.srcVersion], state.versionBuffers[copy.dstVersion],
                            prep.bufferRegions[cIdx]);
    }
    for (const CompiledCopyTexture& copy : pass.copyTextures)
    {
        const CompiledVersion& srcVer = state.desc.versions[copy.srcVersion];
        RHITextureCopyRegion   region{};
        region.srcOffset                      = {0, 0, 0};
        region.dstOffset                      = {0, 0, 0};
        region.size                           = {static_cast<int32_t>(state.texWidths[srcVer.allocIndex]),
                                                 static_cast<int32_t>(state.texHeights[srcVer.allocIndex]), 1};
        region.srcSubresources.aspect         = GetTextureFormatAspects(state.texFormats[srcVer.allocIndex]);
        region.srcSubresources.mipmap         = 0u;
        region.srcSubresources.baseArrayLayer = 0u;
        region.srcSubresources.layerCount     = 1u;
        region.dstSubresources                = region.srcSubresources;
        recorder.CopyTexture(state.versionTextures[copy.srcVersion], state.versionTextures[copy.dstVersion],
                             MakeVecView(&region, 1));
    }
}

struct HistorySlot
{
    uint64_t                          slotId{0u};
    RHIResourcePtr<RHITexture>        texture;
    uint32_t                          width{0u};
    uint32_t                          height{0u};
    DataFormat                        format{DataFormat::eUndefined};
    RHIFlags<RHITextureUsageFlagBits> usageFlags;
    rc::ResourceRetirement            retirement;

    bool Matches(uint32_t w, uint32_t h, DataFormat fmt, RHIFlags<RHITextureUsageFlagBits> usage) const
    {
        return static_cast<bool>(texture) && width == w && height == h && format == fmt
            && int64_t(usageFlags) == int64_t(usage);
    }
};

struct PendingHistoryFrame
{
    uint64_t frame{0u};
    uint64_t prevSlotId{0u};
    uint64_t nextSlotId{0u};
    uint64_t prevTextureId{0u};
    uint64_t nextTextureId{0u};
    bool     historyValid{false};
    bool     reusedNextSlot{false};
    bool     retirementCaptured{false};
};

struct HistoryResourceTracker
{
    NameID                          resourceName;
    uint64_t                        nextSlotIdCounter{1u};
    uint64_t                        acceptedSlotId{0u};
    HeapVector<HistorySlot>         pool;
    HeapVector<PendingHistoryFrame> pending;

    HistorySlot* FindSlot(uint64_t slotId)
    {
        HistorySlot* found = nullptr;
        if (slotId != 0u)
        {
            for (HistorySlot& slot : pool)
            {
                if (slot.slotId == slotId)
                {
                    found = &slot;
                    break;
                }
            }
        }
        return found;
    }

    const HistorySlot* FindSlot(uint64_t slotId) const
    {
        const HistorySlot* found = nullptr;
        if (slotId != 0u)
        {
            for (const HistorySlot& slot : pool)
            {
                if (slot.slotId == slotId)
                {
                    found = &slot;
                    break;
                }
            }
        }
        return found;
    }

    bool IsSlotInPending(uint64_t slotId) const
    {
        bool inPending = false;
        for (size_t i = 0u; !inPending && i < pending.size(); ++i)
        {
            if (pending[i].prevSlotId == slotId || pending[i].nextSlotId == slotId)
            {
                inPending = true;
            }
        }
        return inPending;
    }

    bool IsSlotProtected(uint64_t slotId) const
    {
        return (slotId != 0u && slotId == acceptedSlotId) || IsSlotInPending(slotId);
    }
};

struct FeatureHistoryState
{
    std::shared_ptr<const AuthoredFeatureDesc> desc;
    uint64_t                                   viewId{0u};
    NameID                                     instancePath;
    bool                                       boundToView{false};
    bool                                       featureDestroyed{false};
    HeapVector<HistoryResourceTracker>         trackers;

    explicit FeatureHistoryState(std::shared_ptr<const AuthoredFeatureDesc> d) : desc(std::move(d))
    {
        if (desc != nullptr)
        {
            trackers.resize(desc->histories.size());
            for (size_t i = 0u; i < desc->histories.size(); ++i)
            {
                trackers[i].resourceName = desc->histories[i].name;
            }
        }
    }
};

bool IsHistorySlotRetired(HistorySlot& slot, const HistoryStoragePolicy& policy)
{
    bool retired = false;
    if (policy.isRetired)
    {
        slot.retirement.Resolve();
        retired = policy.isRetired(slot.retirement);
    }
    return retired;
}

bool HasLiveHistoryTextureId(const FeatureHistoryState& state, uint64_t stableId)
{
    bool found = false;
    if (stableId != 0u)
    {
        for (size_t tIdx = 0u; !found && tIdx < state.trackers.size(); ++tIdx)
        {
            for (const HistorySlot& slot : state.trackers[tIdx].pool)
            {
                if (slot.texture && slot.texture->GetStableId() == stableId)
                {
                    found = true;
                    break;
                }
            }
        }
    }
    return found;
}

void ReclaimUnusedHistorySlots(HistoryResourceTracker&           tracker,
                               const HistoryStoragePolicy&       policy,
                               bool                              overrideKeepShape = false,
                               uint32_t                          overrideW         = 0u,
                               uint32_t                          overrideH         = 0u,
                               DataFormat                        overrideFmt       = DataFormat::eUndefined,
                               RHIFlags<RHITextureUsageFlagBits> overrideUsage     = {})
{
    // Snapshot kept shape by value before any pool erasure to prevent dangling pointers.
    bool                              hasKeep   = overrideKeepShape;
    uint32_t                          keepW     = overrideW;
    uint32_t                          keepH     = overrideH;
    DataFormat                        keepFmt   = overrideFmt;
    RHIFlags<RHITextureUsageFlagBits> keepUsage = overrideUsage;
    if (!hasKeep)
    {
        const HistorySlot* accepted = tracker.FindSlot(tracker.acceptedSlotId);
        if (accepted != nullptr)
        {
            hasKeep   = true;
            keepW     = accepted->width;
            keepH     = accepted->height;
            keepFmt   = accepted->format;
            keepUsage = accepted->usageFlags;
        }
    }

    size_t keptSpareCount = 0u;
    size_t idx            = 0u;
    while (idx < tracker.pool.size())
    {
        HistorySlot& slot = tracker.pool[idx];
        if (tracker.IsSlotProtected(slot.slotId) || !IsHistorySlotRetired(slot, policy))
        {
            ++idx;
            continue;
        }

        const bool matchesKeep = hasKeep && slot.Matches(keepW, keepH, keepFmt, keepUsage);
        if (matchesKeep && keptSpareCount < 2u)
        {
            ++keptSpareCount;
            ++idx;
        }
        else
        {
            if (slot.texture && policy.retireTexture)
            {
                policy.retireTexture(std::move(slot.texture), slot.retirement);
            }
            else
            {
                slot.texture.Reset();
            }
            tracker.pool.erase(tracker.pool.begin() + static_cast<std::ptrdiff_t>(idx));
        }
    }
}

void RetireDestroyedFeatureSlots(FeatureHistoryState& state)
{
    if (state.desc != nullptr)
    {
        const HistoryStoragePolicy& policy = state.desc->historyPolicy;
        for (HistoryResourceTracker& tracker : state.trackers)
        {
            tracker.acceptedSlotId = 0u;
            size_t idx             = 0u;
            while (idx < tracker.pool.size())
            {
                HistorySlot& slot = tracker.pool[idx];
                if (tracker.IsSlotInPending(slot.slotId))
                {
                    ++idx;
                    continue;
                }
                slot.retirement.Resolve();
                if (slot.texture)
                {
                    if (policy.retireTexture)
                    {
                        policy.retireTexture(std::move(slot.texture), slot.retirement);
                    }
                    else
                    {
                        slot.texture.Reset();
                    }
                }
                tracker.pool.erase(tracker.pool.begin() + static_cast<std::ptrdiff_t>(idx));
            }
        }
    }
}

void ApplyHistorySubmissionEvent(FeatureHistoryState&          state,
                                 uint64_t                      frame,
                                 rc::RenderEvent               event,
                                 const rc::ResourceRetirement* explicitRetirement)
{
    if (state.desc != nullptr)
    {
        const HistoryStoragePolicy& policy = state.desc->historyPolicy;
        for (HistoryResourceTracker& tracker : state.trackers)
        {
            size_t foundIdx = kInvalidAstIndex;
            for (size_t i = 0u; i < tracker.pending.size(); ++i)
            {
                if (tracker.pending[i].frame == frame)
                {
                    foundIdx = i;
                    break;
                }
            }
            if (foundIdx == kInvalidAstIndex)
            {
                continue;
            }

            PendingHistoryFrame info     = tracker.pending[foundIdx];
            HistorySlot*        prevSlot = tracker.FindSlot(info.prevSlotId);
            HistorySlot*        nextSlot = tracker.FindSlot(info.nextSlotId);

            if (event == rc::RenderEvent::eDiscarded)
            {
                tracker.pending.erase(tracker.pending.begin() + static_cast<std::ptrdiff_t>(foundIdx));
                if (!state.featureDestroyed)
                {
                    ReclaimUnusedHistorySlots(tracker, policy);
                }
            }
            else if (event == rc::RenderEvent::eQueued)
            {
                const rc::ResourceRetirement ret =
                    (explicitRetirement != nullptr)
                        ? *explicitRetirement
                        : (policy.captureRetirement ? policy.captureRetirement() : rc::ResourceRetirement{});
                if (nextSlot != nullptr)
                {
                    nextSlot->retirement.Extend(ret);
                }
                if (prevSlot != nullptr)
                {
                    prevSlot->retirement.Extend(ret);
                }
                tracker.pending[foundIdx].retirementCaptured = true;
            }
            else if (event == rc::RenderEvent::eAccepted)
            {
                if (!info.retirementCaptured)
                {
                    const rc::ResourceRetirement ret =
                        (explicitRetirement != nullptr)
                            ? *explicitRetirement
                            : (policy.captureRetirement ? policy.captureRetirement() : rc::ResourceRetirement{});
                    if (nextSlot != nullptr)
                    {
                        nextSlot->retirement.Extend(ret);
                    }
                    if (prevSlot != nullptr)
                    {
                        prevSlot->retirement.Extend(ret);
                    }
                }
                else
                {
                    if (nextSlot != nullptr)
                    {
                        nextSlot->retirement.Resolve();
                    }
                    if (prevSlot != nullptr)
                    {
                        prevSlot->retirement.Resolve();
                    }
                }
                if (!state.featureDestroyed)
                {
                    tracker.acceptedSlotId = info.nextSlotId;
                }
                tracker.pending.erase(tracker.pending.begin() + static_cast<std::ptrdiff_t>(foundIdx));
                if (!state.featureDestroyed)
                {
                    ReclaimUnusedHistorySlots(tracker, policy);
                }
            }
            else if (event == rc::RenderEvent::eRejected)
            {
                if (info.retirementCaptured)
                {
                    if (nextSlot != nullptr)
                    {
                        nextSlot->retirement.Resolve();
                    }
                    if (prevSlot != nullptr)
                    {
                        prevSlot->retirement.Resolve();
                    }
                }
                tracker.pending.erase(tracker.pending.begin() + static_cast<std::ptrdiff_t>(foundIdx));
                if (!state.featureDestroyed)
                {
                    ReclaimUnusedHistorySlots(tracker, policy);
                }
            }

            if (policy.onHistoryEvent)
            {
                HistoryEventInfo evInfo;
                evInfo.viewId         = state.viewId;
                evInfo.instancePath   = state.instancePath;
                evInfo.resourceName   = tracker.resourceName;
                evInfo.frame          = frame;
                evInfo.event          = event;
                evInfo.prevTextureId  = info.prevTextureId;
                evInfo.nextTextureId  = info.nextTextureId;
                evInfo.historyValid   = info.historyValid;
                evInfo.reusedNextSlot = info.reusedNextSlot;
                policy.onHistoryEvent(evInfo);
            }
        }

        if (state.featureDestroyed)
        {
            RetireDestroyedFeatureSlots(state);
        }
    }
}

bool MaterializeHistoryResources(RuntimeBuildState&               state,
                                 const EvalContext&               evalCtx,
                                 FeatureHistoryState*             historyState,
                                 HeapVector<PendingHistoryFrame>& outStagedFrames,
                                 std::string&                     outError)
{
    bool ok = true;
    outStagedFrames.clear();

    if (!state.desc.histories.empty())
    {
        const HistoryStoragePolicy& policy = state.desc.historyPolicy;
        if (historyState == nullptr || historyState->featureDestroyed)
        {
            outError = "Internal history state unavailable for feature '" + state.desc.featureName + "'";
            ok       = false;
        }
        else if (!policy.allocateTexture || !policy.captureRetirement || !policy.isRetired || !policy.retireTexture)
        {
            outError = "Incomplete HistoryStoragePolicy for feature '" + state.desc.featureName
                     + "': allocateTexture, captureRetirement, isRetired, and retireTexture are all required";
            ok       = false;
        }
        else if (state.desc.historyMode == HistoryExecutionMode::eHostManaged && !policy.registerHostManagedUpdate)
        {
            outError = "Host-managed history mode requires HistoryStoragePolicy::registerHostManagedUpdate";
            ok       = false;
        }
        else if (historyState->boundToView
                 && (historyState->viewId != state.build.View() || historyState->instancePath != state.build.Instance()))
        {
            outError = "History state isolation violation: instance reused across distinct (view, instancePath)";
            ok       = false;
        }
        else
        {
            if (!historyState->boundToView)
            {
                historyState->viewId       = state.build.View();
                historyState->instancePath = state.build.Instance();
                historyState->boundToView  = true;
            }
            outStagedFrames.resize(state.desc.histories.size());
        }

        for (size_t hIdx = 0u; ok && hIdx < state.desc.histories.size(); ++hIdx)
        {
            const CompiledHistoryResource& hist    = state.desc.histories[hIdx];
            const CompiledResource&        nextRes = state.desc.resources[hist.nextAllocIndex];
            HistoryResourceTracker&        tracker = historyState->trackers[hIdx];

            uint32_t w                             = 0u;
            uint32_t h                             = 0u;
            if (!EvalUInt32Runtime(evalCtx, nextRes.extentXExpr, w, outError)
                || !EvalUInt32Runtime(evalCtx, nextRes.extentYExpr, h, outError))
            {
                ok = false;
            }
            else if (w == 0u || h == 0u || w > state.limits.maxTextureDimension2D || h > state.limits.maxTextureDimension2D)
            {
                outError = "History texture '" + std::string(hist.name.CStr()) + "' extent (" + std::to_string(w) + ", "
                         + std::to_string(h) + ") is invalid or exceeds device limits";
                ok       = false;
            }
            else
            {
                const DataFormat resolvedFmt =
                    nextRes.formatFromResource ? state.texFormats[nextRes.formatSourceAlloc] : nextRes.format;
                if (!IsSupportedV1ColorFormat(resolvedFmt))
                {
                    outError =
                        "History texture '" + std::string(hist.name.CStr()) + "' resolved to unsupported v1 color format";
                    ok = false;
                }
                else
                {
                    bool cutInvalid = false;
                    if (hist.invalidInputSlot != kInvalidAstIndex)
                    {
                        const CompiledInputSlot& inSlot = state.desc.inputs[hist.invalidInputSlot];
                        const bool*              cutPtr = state.build.Input<bool>(inSlot.name);
                        if (cutPtr == nullptr)
                        {
                            outError =
                                "Missing bool input '" + std::string(inSlot.name.CStr()) + "' for history invalidation flag";
                            ok = false;
                        }
                        else
                        {
                            cutInvalid = *cutPtr;
                        }
                    }

                    if (ok)
                    {
                        const uint64_t latestSlotId =
                            tracker.pending.empty() ? tracker.acceptedSlotId : tracker.pending.back().nextSlotId;
                        HistorySlot* prevSlot = cutInvalid ? nullptr : tracker.FindSlot(latestSlotId);
                        const bool   isValid  = (prevSlot != nullptr) && prevSlot->Matches(w, h, resolvedFmt, nextRes.texUsage);
                        if (!isValid)
                        {
                            prevSlot = nullptr;
                        }
                        state.historyValid[hIdx]     = isValid;

                        const uint64_t prevSlotId    = (prevSlot != nullptr) ? prevSlot->slotId : 0u;
                        const uint64_t prevTextureId = (prevSlot != nullptr) ? prevSlot->texture->GetStableId() : 0u;

                        // Reclaim unused retired slots from mismatched extents before acquiring 'next'.
                        ReclaimUnusedHistorySlots(tracker, policy, true, w, h, resolvedFmt, nextRes.texUsage);
                        prevSlot = tracker.FindSlot(prevSlotId);

                        // Select a safe retired slot for 'next', never aliasing prev, accepted, or any in-flight slot.
                        HistorySlot* nextSlot   = nullptr;
                        bool         reusedNext = false;
                        for (HistorySlot& candidate : tracker.pool)
                        {
                            if (candidate.slotId == prevSlotId || tracker.IsSlotProtected(candidate.slotId))
                            {
                                continue;
                            }
                            if (candidate.Matches(w, h, resolvedFmt, nextRes.texUsage)
                                && IsHistorySlotRetired(candidate, policy))
                            {
                                nextSlot   = &candidate;
                                reusedNext = true;
                                break;
                            }
                        }

                        if (nextSlot == nullptr)
                        {
                            HistoryTextureRequest req;
                            req.viewId                           = historyState->viewId;
                            req.instancePath                     = historyState->instancePath;
                            req.resourceName                     = hist.name;
                            req.width                            = w;
                            req.height                           = h;
                            req.format                           = resolvedFmt;
                            req.usageFlags                       = nextRes.texUsage;

                            RHIResourcePtr<RHITexture> allocated = policy.allocateTexture(req);
                            if (!allocated)
                            {
                                outError =
                                    "Host history allocator returned null texture for '" + std::string(hist.name.CStr()) + "'";
                                ok = false;
                            }
                            else
                            {
                                const RHITextureCreateInfo& info = allocated->GetBaseInfo();
                                if (!ValidateV1SingleColor2DTexture(hist.name.CStr(), info.type == RHITextureType::e2D,
                                                                    info.width, info.height, info.depth, info.mipmaps,
                                                                    info.arrayLayers, info.samples, info.format, outError))
                                {
                                    ok = false;
                                }
                                else if (info.width != w || info.height != h || info.format != resolvedFmt)
                                {
                                    outError = "Host history allocator returned texture with mismatched extent or format for '"
                                             + std::string(hist.name.CStr()) + "'";
                                    ok       = false;
                                }
                                else if (allocated->GetStableId() == 0u
                                         || HasLiveHistoryTextureId(*historyState, allocated->GetStableId()))
                                {
                                    outError = "Host history allocator returned a live or aliased history texture for '"
                                             + std::string(hist.name.CStr()) + "'";
                                    ok       = false;
                                }
                                else
                                {
                                    HistorySlot newSlot;
                                    newSlot.slotId     = tracker.nextSlotIdCounter++;
                                    newSlot.texture    = std::move(allocated);
                                    newSlot.width      = w;
                                    newSlot.height     = h;
                                    newSlot.format     = resolvedFmt;
                                    newSlot.usageFlags = nextRes.texUsage;
                                    tracker.pool.push_back(std::move(newSlot));
                                    nextSlot = &tracker.pool.back();
                                    // Re-fetch prevSlot after possible pool reallocation.
                                    prevSlot = tracker.FindSlot(prevSlotId);
                                }
                            }
                        }

                        if (ok && nextSlot != nullptr)
                        {
                            // Populate prev allocation metadata and handle.
                            const size_t prevAlloc                          = hist.prevAllocIndex;
                            state.texWidths[prevAlloc]                      = w;
                            state.texHeights[prevAlloc]                     = h;
                            state.texDepths[prevAlloc]                      = 1u;
                            state.texMipmaps[prevAlloc]                     = 1u;
                            state.texArrayLayers[prevAlloc]                 = 1u;
                            state.texIs2D[prevAlloc]                        = true;
                            state.texFormats[prevAlloc]                     = resolvedFmt;
                            state.texSamples[prevAlloc]                     = SampleCount::e1;
                            state.texUsages[prevAlloc]                      = nextRes.texUsage;
                            state.versionDefined[hist.prevBaseVersionIndex] = true;

                            if (isValid && prevSlot != nullptr)
                            {
                                const rc::RDGTexture importedPrev =
                                    state.resMgr.ImportTexture(prevSlot->texture.Get(), rc::RDGImportContents::ePreserve);
                                if (!importedPrev)
                                {
                                    outError =
                                        "Failed to import previous history texture '" + std::string(hist.name.CStr()) + "'";
                                    ok = false;
                                }
                                else
                                {
                                    state.versionTextures[hist.prevBaseVersionIndex] = importedPrev;
                                    state.allocPhysicalIds[prevAlloc]                = prevSlot->texture->GetStableId();
                                    state.allocLogicalHandles[prevAlloc]             = rc::RDGResource(importedPrev);
                                }
                            }
                            else if (hist.readsPrev)
                            {
                                // Invalid-history path: bind a distinct cleared transient texture so RDG sees defined
                                // non-aliasing input while the shader executes its explicit invalid-history branch.
                                rc::RDGTextureDesc fbDesc{};
                                fbDesc.name                  = NameID(std::string(hist.name.CStr()) + ".invalid_prev");
                                fbDesc.texFormat.format      = resolvedFmt;
                                fbDesc.texFormat.dimension   = rc::TextureDimension::e2D;
                                fbDesc.texFormat.sampleCount = SampleCount::e1;
                                fbDesc.texFormat.width       = w;
                                fbDesc.texFormat.height      = h;
                                fbDesc.texFormat.depth       = 1u;
                                fbDesc.texFormat.arrayLayers = 1u;
                                fbDesc.texFormat.mipmaps     = 1u;
                                fbDesc.usageFlags            = nextRes.texUsage;
                                fbDesc.usageFlags.SetFlag(RHITextureUsageFlagBits::eTransferDst);

                                const rc::RDGTexture fbBase    = state.resMgr.CreateTexture(fbDesc);
                                const rc::RDGTexture fbCleared = fbBase ? state.resMgr.CreateVersion(fbBase) : rc::RDGTexture{};
                                if (!fbCleared)
                                {
                                    outError = "Failed to create invalid-history fallback texture for '"
                                             + std::string(hist.name.CStr()) + "'";
                                    ok       = false;
                                }
                                else
                                {
                                    state.versionTextures[hist.prevBaseVersionIndex] = fbCleared;
                                    state.allocPhysicalIds[prevAlloc]                = 0u;
                                    state.allocLogicalHandles[prevAlloc]             = rc::RDGResource(fbCleared);
                                    state.pendingFallbackClears.push_back(
                                        {NameID("InitHistoryPrev_" + std::string(hist.name.CStr())), fbCleared});
                                }
                            }

                            if (ok)
                            {
                                const size_t         nextAlloc = hist.nextAllocIndex;
                                const rc::RDGTexture importedNext =
                                    state.resMgr.ImportTexture(nextSlot->texture.Get(), rc::RDGImportContents::eUndefined);
                                if (!importedNext)
                                {
                                    outError = "Failed to import next history texture '" + std::string(hist.name.CStr()) + "'";
                                    ok       = false;
                                }
                                else
                                {
                                    state.versionTextures[hist.nextBaseVersionIndex] = importedNext;
                                    state.texWidths[nextAlloc]                       = w;
                                    state.texHeights[nextAlloc]                      = h;
                                    state.texDepths[nextAlloc]                       = 1u;
                                    state.texMipmaps[nextAlloc]                      = 1u;
                                    state.texArrayLayers[nextAlloc]                  = 1u;
                                    state.texIs2D[nextAlloc]                         = true;
                                    state.texFormats[nextAlloc]                      = resolvedFmt;
                                    state.texSamples[nextAlloc]                      = SampleCount::e1;
                                    state.texUsages[nextAlloc]                       = nextRes.texUsage;
                                    state.allocPhysicalIds[nextAlloc]                = nextSlot->texture->GetStableId();
                                    state.allocLogicalHandles[nextAlloc]             = rc::RDGResource(importedNext);
                                    state.versionDefined[hist.nextBaseVersionIndex]  = false;

                                    PendingHistoryFrame staged;
                                    staged.frame          = state.build.Frame();
                                    staged.prevSlotId     = prevSlotId;
                                    staged.nextSlotId     = nextSlot->slotId;
                                    staged.prevTextureId  = prevTextureId;
                                    staged.nextTextureId  = nextSlot->texture->GetStableId();
                                    staged.historyValid   = isValid;
                                    staged.reusedNextSlot = reusedNext;
                                    outStagedFrames[hIdx] = staged;
                                }
                            }
                        }
                    }
                }
            }
        }

        if (ok)
        {
            ok = ValidateResourceAliasing(state, outError);
        }
    }
    return ok;
}

class AuthoredRenderFeature final : public rc::RenderFeature
{
public:
    AuthoredRenderFeature(std::shared_ptr<const AuthoredFeatureDesc>              desc,
                          HeapVector<std::variant<bool, uint32_t, float, NameID>> settings) :
        m_desc(std::move(desc)), m_settings(std::move(settings))
    {
        if (m_desc != nullptr && !m_desc->histories.empty())
        {
            m_historyState = std::make_shared<FeatureHistoryState>(m_desc);
        }
    }

    ~AuthoredRenderFeature() override
    {
        if (m_historyState != nullptr)
        {
            m_historyState->featureDestroyed = true;
            RetireDestroyedFeatureSlots(*m_historyState);
        }
    }

    bool Build(rc::RenderBuild& build) override
    {
        bool                    ok     = false;
        rc::RDGResourceManager* resMgr = build.Graph().GetResourceManager();
        if (resMgr != nullptr)
        {
            const AuthoredFeatureDesc&                                         desc   = *m_desc;
            const DeviceLimits                                                 limits = ResolveLiveLimits(desc);
            RuntimeBuildState                                                  state(desc, build, *resMgr, limits);
            const std::span<const std::variant<bool, uint32_t, float, NameID>> settingSpan(m_settings.data(),
                                                                                           m_settings.size());
            EvalContext                                                        evalCtx{
                desc, settingSpan, &build, &state.texWidths, &state.texHeights, &state.bufSizes, &state.historyValid, true};

            std::string                      err;
            HeapVector<PendingHistoryFrame>  stagedHistoryFrames;
            HeapVector<PreparedComputePass>  preparedComputes(desc.passes.size());
            HeapVector<PreparedTransferPass> preparedTransfers(desc.passes.size());
            HeapVector<PreparedRasterPass>   preparedRasters(desc.passes.size());

            bool valid = MaterializeInputsAndImports(state, err) && CreateTransientResources(state, evalCtx, err)
                      && MaterializeHistoryResources(state, evalCtx, m_historyState.get(), stagedHistoryFrames, err)
                      && CreateExplicitVersions(state, err);

            for (size_t pIdx = 0u; valid && pIdx < desc.passes.size(); ++pIdx)
            {
                const CompiledPass& pass = desc.passes[pIdx];
                if (pass.kind == CompiledPassKind::eTransfer)
                {
                    valid = PrepareTransferPass(state, evalCtx, pass, preparedTransfers[pIdx], err);
                }
                else if (pass.kind == CompiledPassKind::eRaster)
                {
                    valid = PrepareRasterPass(state, evalCtx, pass, preparedRasters[pIdx], err);
                }
                else
                {
                    valid = PrepareComputePass(state, evalCtx, pass, preparedComputes[pIdx], err);
                }
            }

            for (const CompiledOutputBinding& out : desc.outputs)
            {
                if (!valid)
                {
                    break;
                }
                if (!state.versionDefined[out.versionIndex])
                {
                    err   = "Output '" + std::string(out.portName.CStr()) + "' publishes an undefined resource";
                    valid = false;
                }
                else if (out.isTexture && out.expectedFormat != DataFormat::eUndefined)
                {
                    const size_t allocIdx = desc.versions[out.versionIndex].allocIndex;
                    if (state.texFormats[allocIdx] != out.expectedFormat)
                    {
                        err   = "Output '" + std::string(out.portName.CStr()) + "' texture format disagrees with declared port";
                        valid = false;
                    }
                }
            }

            // In standalone mode, register TrackHistory BEFORE recording any passes so embedded
            // Renderer::Build rejects automatic history before recording into the host graph.
            bool anyTrackedInRenderer = false;
            if (valid && !desc.histories.empty() && desc.historyMode == HistoryExecutionMode::eStandalone)
            {
                for (const CompiledHistoryResource& hist : desc.histories)
                {
                    if (!build.TrackHistory(state.versionTextures[hist.finalNextVersionIndex]))
                    {
                        err   = "TrackHistory rejected for history resource '" + std::string(hist.name.CStr()) + "'";
                        valid = false;
                        break;
                    }
                    anyTrackedInRenderer = true;
                }
            }

            if (valid)
            {
                for (const RuntimeBuildState::PendingFallbackClear& fbClear : state.pendingFallbackClears)
                {
                    build.Graph().AddTransferPass(fbClear.passName).ClearTexture(fbClear.texture, {});
                }

                for (size_t pIdx = 0u; pIdx < desc.passes.size(); ++pIdx)
                {
                    const CompiledPass& pass = desc.passes[pIdx];
                    if (pass.kind == CompiledPassKind::eTransfer)
                    {
                        RecordTransferPass(state, pass, preparedTransfers[pIdx]);
                    }
                    else if (pass.kind == CompiledPassKind::eRaster)
                    {
                        RecordRasterPass(state, pass, preparedRasters[pIdx]);
                    }
                    else
                    {
                        RecordComputePass(state, pass, preparedComputes[pIdx]);
                    }
                }

                bool outputsOk = static_cast<bool>(build.Graph().GetResult());
                for (const CompiledOutputBinding& out : desc.outputs)
                {
                    if (!outputsOk)
                    {
                        break;
                    }
                    outputsOk = out.isTexture ? build.Output(out.portName, state.versionTextures[out.versionIndex])
                                              : build.Output(out.portName, state.versionBuffers[out.versionIndex]);
                }

                if (!desc.histories.empty() && m_historyState != nullptr)
                {
                    if (desc.historyMode == HistoryExecutionMode::eStandalone)
                    {
                        for (size_t hIdx = 0u; hIdx < stagedHistoryFrames.size(); ++hIdx)
                        {
                            m_historyState->trackers[hIdx].pending.push_back(stagedHistoryFrames[hIdx]);
                        }
                    }
                    else if (outputsOk)
                    {
                        for (size_t hIdx = 0u; hIdx < stagedHistoryFrames.size(); ++hIdx)
                        {
                            m_historyState->trackers[hIdx].pending.push_back(stagedHistoryFrames[hIdx]);
                        }
                        // Strong ownership keeps pending embedded slots alive across RemoveView / feature teardown
                        // until the host settles eDiscarded / eQueued -> eAccepted / eRejected and merges retirement.
                        std::shared_ptr<FeatureHistoryState> strongState = m_historyState;
                        const uint64_t                       frameId     = build.Frame();
                        const bool                           registered  = desc.historyPolicy.registerHostManagedUpdate(
                            build.View(), build.Instance(), frameId,
                            [strongState, frameId](rc::RenderEvent event, const rc::ResourceRetirement* retirement) {
                                ApplyHistorySubmissionEvent(*strongState, frameId, event, retirement);
                            });
                        if (!registered)
                        {
                            ApplyHistorySubmissionEvent(*m_historyState, frameId, rc::RenderEvent::eDiscarded, nullptr);
                            outputsOk = false;
                        }
                    }
                    else
                    {
                        for (HistoryResourceTracker& tracker : m_historyState->trackers)
                        {
                            ReclaimUnusedHistorySlots(tracker, desc.historyPolicy);
                        }
                    }
                }

                ok = outputsOk;
            }
            else
            {
                if (m_historyState != nullptr)
                {
                    if (anyTrackedInRenderer)
                    {
                        for (size_t hIdx = 0u; hIdx < stagedHistoryFrames.size(); ++hIdx)
                        {
                            m_historyState->trackers[hIdx].pending.push_back(stagedHistoryFrames[hIdx]);
                        }
                    }
                    else
                    {
                        for (HistoryResourceTracker& tracker : m_historyState->trackers)
                        {
                            ReclaimUnusedHistorySlots(tracker, desc.historyPolicy);
                        }
                    }
                }
                if (!err.empty())
                {
                    std::fprintf(stderr, "zrl runtime[%s/%s]: %s\n", desc.featureName.c_str(), build.Instance().CStr(),
                                 err.c_str());
                }
            }
        }
        return ok;
    }

    void OnSubmission(uint64_t frame, rc::RenderEvent event) override
    {
        if (m_historyState != nullptr)
        {
            ApplyHistorySubmissionEvent(*m_historyState, frame, event, nullptr);
        }
    }

private:
    std::shared_ptr<const AuthoredFeatureDesc>              m_desc;
    HeapVector<std::variant<bool, uint32_t, float, NameID>> m_settings;
    std::shared_ptr<FeatureHistoryState>                    m_historyState;
};
} // namespace

UniquePtr<rc::RenderFeature> AuthoredFeatureFactory::operator()(std::span<const rc::RenderParameter> params) const
{
    UniquePtr<rc::RenderFeature> instance;
    if (desc != nullptr && params.size() == desc->settings.size())
    {
        HeapVector<std::variant<bool, uint32_t, float, NameID>> values;
        values.reserve(params.size());
        for (const rc::RenderParameter& param : params)
        {
            values.push_back(param.value);
        }
        if (ValidateResolvedSettings(*desc, {values.data(), values.size()}))
        {
            instance = MakeUnique<AuthoredRenderFeature>(desc, std::move(values));
        }
    }
    return instance;
}

bool IsAuthoredFeatureType(const rc::RenderFeatureType& type)
{
    return type.create.target<AuthoredFeatureFactory>() != nullptr;
}
} // namespace zen::zrl::detail
