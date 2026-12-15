#include "HostProfiles.h"
#include <ZenRender/Features/CopyTexture.h>

#if defined(ZRL_HAS_STOCK_PROFILE)
#    include <ZenRender/Renderer/ScenePipeline.h>
#endif

namespace zen::zrl::profiles
{
namespace
{
ProgramContract MakeWritePatternContract()
{
    ProgramContract prog;
    prog.name           = "WritePattern";
    prog.stages         = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
    prog.workgroupSize  = {64u, 1u, 1u};
    prog.dispatchDomain = DispatchDomain::e1D;
    prog.boundsChecked  = false;
    prog.revision       = 1u;

    ProgramBindingContract pattern;
    pattern.name            = "Pattern";
    pattern.kind            = ProgramBindingKind::eStorageBuffer;
    pattern.readable        = false;
    pattern.writable        = true;
    pattern.elementByteSize = 4u;
    prog.bindings.push_back(std::move(pattern));
    return prog;
}

ProgramContract MakeWritePatternGuardedContract()
{
    ProgramContract prog;
    prog.name                = "WritePatternGuarded";
    prog.stages              = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
    prog.workgroupSize       = {64u, 1u, 1u};
    prog.dispatchDomain      = DispatchDomain::e1D;
    prog.boundsChecked       = true;
    prog.elementCountBinding = "Params";
    prog.revision            = 1u;

    ProgramBindingContract pattern;
    pattern.name            = "Pattern";
    pattern.kind            = ProgramBindingKind::eStorageBuffer;
    pattern.readable        = false;
    pattern.writable        = true;
    pattern.elementByteSize = 4u;
    prog.bindings.push_back(std::move(pattern));

    ProgramBindingContract params;
    params.name            = "Params";
    params.kind            = ProgramBindingKind::eValue;
    params.readable        = true;
    params.writable        = false;
    params.valueByteSize   = 4u;
    params.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(params));
    return prog;
}

ProgramContract MakeAddOffsetGuardedContract()
{
    ProgramContract prog;
    prog.name                = "AddOffsetGuarded";
    prog.stages              = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
    prog.workgroupSize       = {64u, 1u, 1u};
    prog.dispatchDomain      = DispatchDomain::e1D;
    prog.boundsChecked       = true;
    prog.elementCountBinding = "Params";
    prog.revision            = 1u;

    ProgramBindingContract src;
    src.name            = "InputPattern";
    src.kind            = ProgramBindingKind::eStorageBuffer;
    src.readable        = true;
    src.writable        = false;
    src.elementByteSize = 4u;
    prog.bindings.push_back(std::move(src));

    ProgramBindingContract dst;
    dst.name            = "OutputPattern";
    dst.kind            = ProgramBindingKind::eStorageBuffer;
    dst.readable        = false;
    dst.writable        = true;
    dst.elementByteSize = 4u;
    prog.bindings.push_back(std::move(dst));

    ProgramBindingContract count;
    count.name            = "Params";
    count.kind            = ProgramBindingKind::eValue;
    count.readable        = true;
    count.writable        = false;
    count.valueByteSize   = 4u;
    count.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(count));

    ProgramBindingContract offset;
    offset.name            = "OffsetParams";
    offset.kind            = ProgramBindingKind::eValue;
    offset.readable        = true;
    offset.writable        = false;
    offset.valueByteSize   = 4u;
    offset.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(offset));
    return prog;
}

ProgramContract MakeFillImageGuardedContract()
{
    ProgramContract prog;
    prog.name           = "FillImageGuarded";
    prog.stages         = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
    prog.workgroupSize  = {8u, 8u, 1u};
    prog.dispatchDomain = DispatchDomain::e2D;
    prog.boundsChecked  = true;
    prog.revision       = 1u;

    ProgramBindingContract img;
    img.name               = "OutImage";
    img.kind               = ProgramBindingKind::eStorageImage;
    img.readable           = false;
    img.writable           = true;
    img.storageImageFormat = DataFormat::eR8G8B8A8UNORM;
    prog.bindings.push_back(std::move(img));

    ProgramBindingContract bias;
    bias.name            = "BiasParams";
    bias.kind            = ProgramBindingKind::eValue;
    bias.readable        = true;
    bias.writable        = false;
    bias.valueByteSize   = 4u;
    bias.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(bias));
    return prog;
}

ProgramContract MakeGenerateGradientContract()
{
    ProgramContract prog;
    prog.name           = "GenerateGradient";
    prog.stages         = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
    prog.workgroupSize  = {8u, 8u, 1u};
    prog.dispatchDomain = DispatchDomain::e2D;
    prog.boundsChecked  = true;
    prog.revision       = 1u;

    ProgramBindingContract img;
    img.name               = "OutImage";
    img.kind               = ProgramBindingKind::eStorageImage;
    img.readable           = false;
    img.writable           = true;
    img.storageImageFormat = DataFormat::eR8G8B8A8UNORM;
    prog.bindings.push_back(std::move(img));

    ProgramBindingContract gain;
    gain.name            = "Gain";
    gain.kind            = ProgramBindingKind::eValue;
    gain.readable        = true;
    gain.writable        = false;
    gain.valueByteSize   = 4u;
    gain.valueScalarKind = ProgramValueScalarKind::eFloat;
    prog.bindings.push_back(std::move(gain));
    return prog;
}

ProgramContract MakeFullscreenGradientContract()
{
    ProgramContract prog;
    prog.name = "Gradient";
    prog.stages.SetFlags(RHIShaderStageFlagBits::eVertex, RHIShaderStageFlagBits::eFragment);
    prog.guaranteesFullRasterCoverage = true;
    prog.hasVertexInputs              = false;
    prog.hasColorOutputInfo           = true;
    prog.colorOutputs.push_back({0u, FragmentOutputType::eFloat});
    prog.revision = 1u;
    return prog;
}

ProgramContract MakeFullscreenCompositeContract(std::string_view name)
{
    ProgramContract prog;
    prog.name = std::string(name);
    prog.stages.SetFlags(RHIShaderStageFlagBits::eVertex, RHIShaderStageFlagBits::eFragment);
    prog.guaranteesFullRasterCoverage = true;
    prog.hasVertexInputs              = false;
    prog.hasColorOutputInfo           = true;
    prog.colorOutputs.push_back({0u, FragmentOutputType::eFloat});
    prog.revision = 1u;

    ProgramBindingContract sampled;
    sampled.name            = "gradient";
    sampled.kind            = ProgramBindingKind::eSampledTexture;
    sampled.readable        = true;
    sampled.writable        = false;
    sampled.combinedSampler = true;
    prog.bindings.push_back(std::move(sampled));
    return prog;
}

ProgramContract MakeTemporalStepContract()
{
    ProgramContract prog;
    prog.name           = "TemporalStep";
    prog.stages         = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
    prog.workgroupSize  = {8u, 8u, 1u};
    prog.dispatchDomain = DispatchDomain::e2D;
    prog.boundsChecked  = true;
    prog.revision       = 1u;

    ProgramBindingContract prevImg;
    prevImg.name               = "PrevHistory";
    prevImg.kind               = ProgramBindingKind::eStorageImage;
    prevImg.readable           = true;
    prevImg.writable           = false;
    prevImg.storageImageFormat = DataFormat::eR8G8B8A8UNORM;
    prog.bindings.push_back(std::move(prevImg));

    ProgramBindingContract nextImg;
    nextImg.name               = "NextHistory";
    nextImg.kind               = ProgramBindingKind::eStorageImage;
    nextImg.readable           = false;
    nextImg.writable           = true;
    nextImg.storageImageFormat = DataFormat::eR8G8B8A8UNORM;
    prog.bindings.push_back(std::move(nextImg));

    ProgramBindingContract validParam;
    validParam.name            = "HistoryValidParam";
    validParam.kind            = ProgramBindingKind::eValue;
    validParam.readable        = true;
    validParam.writable        = false;
    validParam.valueByteSize   = 4u;
    validParam.valueScalarKind = ProgramValueScalarKind::eBool;
    prog.bindings.push_back(std::move(validParam));

    ProgramBindingContract stepParam;
    stepParam.name            = "StepParam";
    stepParam.kind            = ProgramBindingKind::eValue;
    stepParam.readable        = true;
    stepParam.writable        = false;
    stepParam.valueByteSize   = 4u;
    stepParam.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(stepParam));

    ProgramBindingContract seedParam;
    seedParam.name            = "SeedParam";
    seedParam.kind            = ProgramBindingKind::eValue;
    seedParam.readable        = true;
    seedParam.writable        = false;
    seedParam.valueByteSize   = 4u;
    seedParam.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(seedParam));
    return prog;
}

ProgramContract MakeTemporalPostContract()
{
    ProgramContract prog;
    prog.name           = "TemporalPost";
    prog.stages         = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
    prog.workgroupSize  = {8u, 8u, 1u};
    prog.dispatchDomain = DispatchDomain::e2D;
    prog.boundsChecked  = true;
    prog.revision       = 1u;

    ProgramBindingContract inImg;
    inImg.name               = "InImage";
    inImg.kind               = ProgramBindingKind::eStorageImage;
    inImg.readable           = true;
    inImg.writable           = false;
    inImg.storageImageFormat = DataFormat::eR8G8B8A8UNORM;
    prog.bindings.push_back(std::move(inImg));

    ProgramBindingContract outImg;
    outImg.name               = "OutImage";
    outImg.kind               = ProgramBindingKind::eStorageImage;
    outImg.readable           = false;
    outImg.writable           = true;
    outImg.storageImageFormat = DataFormat::eR8G8B8A8UNORM;
    prog.bindings.push_back(std::move(outImg));

    ProgramBindingContract postParam;
    postParam.name            = "PostParam";
    postParam.kind            = ProgramBindingKind::eValue;
    postParam.readable        = true;
    postParam.writable        = false;
    postParam.valueByteSize   = 4u;
    postParam.valueScalarKind = ProgramValueScalarKind::eUInt32;
    prog.bindings.push_back(std::move(postParam));
    return prog;
}
} // namespace

rc::RenderFeatureType ClearTargetFeature::Type()
{
    return {
        "ClearTarget",
        {rc::RenderPort::Host<RHITexture*>("target"), rc::RenderPort::Host<Color>("tint")},
        {rc::RenderPort::Texture("color")},
        {},
        {},
        [](std::span<const rc::RenderParameter>) -> UniquePtr<rc::RenderFeature> { return MakeUnique<ClearTargetFeature>(); }};
}

bool ClearTargetFeature::Build(rc::RenderBuild& build)
{
    RHITexture* const* target = build.Input<RHITexture*>("target");
    const Color*       tint   = build.Input<Color>("tint");
    bool               valid  = target != nullptr && *target != nullptr && tint != nullptr;
    if (valid)
    {
        rc::RDGResourceManager& resources = *build.Graph().GetResourceManager();
        const rc::RDGTexture    output =
            resources.CreateVersion(resources.ImportTexture(*target, rc::RDGImportContents::eUndefined));
        build.Graph().AddTransferPass(build.Instance()).ClearTexture(output, *tint);
        valid = build.Output("color", output);
    }
    return valid;
}

bool RegisterTwoViewsProfile(rc::RenderFeatureRegistry& registry, std::string& outError)
{
    outError.clear();
    const bool ok = registry.RegisterHost<RHITexture*>("RawTexture") && registry.RegisterHost<Color>("Color")
                 && registry.Register(ClearTargetFeature::Type()) && rc::features::RegisterCopyTexture(registry)
                 && rc::features::RegisterTextureInput(registry);
    if (!ok)
    {
        outError = "Failed to register TwoViews/minimal host profile contracts";
    }
    return ok;
}

bool RegisterComputeProfile(rc::RenderFeatureRegistry& registry, HostContract& outHostContract, std::string& outError)
{
    outError.clear();
    outHostContract = HostContract{};

    const bool ok   = registry.RegisterHost<RHIResourcePtr<RHIBuffer>>("ReadbackBuffer")
                   && registry.RegisterHost<RHIBuffer*>("RawBuffer") && registry.RegisterHost<RHITexture*>("RawTexture")
                   && registry.RegisterHost<Color>("Color") && rc::features::RegisterCopyTexture(registry)
                   && rc::features::RegisterTextureInput(registry);
    if (!ok)
    {
        outError = "Failed to register Compute host profile registry contracts";
    }
    else
    {
        outHostContract.programs.push_back(MakeWritePatternContract());
        outHostContract.programs.push_back(MakeWritePatternGuardedContract());
        outHostContract.programs.push_back(MakeAddOffsetGuardedContract());
        outHostContract.programs.push_back(MakeFillImageGuardedContract());
        outHostContract.requireProgramContracts = true;
    }
    return ok;
}

bool RegisterRasterProfile(rc::RenderFeatureRegistry& registry, HostContract& outHostContract, std::string& outError)
{
    const bool ok = RegisterComputeProfile(registry, outHostContract, outError);
    if (ok)
    {
        outHostContract.programs.push_back(MakeGenerateGradientContract());
        outHostContract.programs.push_back(MakeFullscreenGradientContract());
        outHostContract.programs.push_back(MakeFullscreenCompositeContract("Composite"));
        outHostContract.programs.push_back(MakeFullscreenCompositeContract("CompositeFullscreen"));
        outHostContract.samplers.push_back("LinearClamp");
        outHostContract.samplers.push_back("NearestClamp");
        outHostContract.requireProgramContracts = true;
    }
    return ok;
}

bool BuildHostProfileRegistry(std::string_view           profileName,
                              rc::RenderFeatureRegistry& outRegistry,
                              std::string&               outCanonicalName,
                              std::string&               outError,
                              HostContract*              outHostContract)
{
    bool ok     = false;
    outRegistry = rc::RenderFeatureRegistry{};
    outCanonicalName.clear();
    outError.clear();
    if (outHostContract != nullptr)
    {
        *outHostContract = HostContract{};
    }

    if (profileName.empty() || profileName == "minimal" || profileName == "two-views")
    {
        outCanonicalName = (profileName == "two-views") ? "two-views" : "minimal";
        ok               = RegisterTwoViewsProfile(outRegistry, outError);
    }
    else if (profileName == "compute" || profileName == "compute-readback")
    {
        outCanonicalName = "compute";
        HostContract localContract;
        ok = RegisterComputeProfile(outRegistry, localContract, outError);
        if (ok && outHostContract != nullptr)
        {
            *outHostContract = std::move(localContract);
        }
    }
    else if (profileName == "raster" || profileName == "mixed" || profileName == "presentation")
    {
        outCanonicalName = "raster";
        HostContract localContract;
        ok = RegisterRasterProfile(outRegistry, localContract, outError);
        if (ok && outHostContract != nullptr)
        {
            *outHostContract = std::move(localContract);
        }
    }
    else if (profileName == "temporal")
    {
        outCanonicalName = "temporal";
        HostContract localContract;
        ok = RegisterRasterProfile(outRegistry, localContract, outError);
        if (ok)
        {
            localContract.programs.push_back(MakeTemporalStepContract());
            localContract.programs.push_back(MakeTemporalPostContract());
            if (outHostContract != nullptr)
            {
                *outHostContract = std::move(localContract);
            }
        }
    }
    else if (profileName == "stock")
    {
#if defined(ZRL_HAS_STOCK_PROFILE)
        rc::RenderPipeline stock;
        if (rc::CreateScenePipeline(stock))
        {
            outRegistry      = std::move(stock.registry);
            outCanonicalName = "stock";
            ok               = true;
        }
        else
        {
            outError = "CreateScenePipeline failed while initializing stock profile registry";
        }
#else
        outError = "Host profile 'stock' requires building with ZRL_BUILD_STOCK_PROFILE=ON (ZenRender::RenderCore)";
#endif
    }
    else
    {
        outError = "Unknown host profile '" + std::string(profileName)
                 + "'; supported profiles are 'minimal' (alias 'two-views'), 'compute' (alias 'compute-readback'), 'raster' "
                   "(aliases 'mixed', 'presentation')"
#if defined(ZRL_HAS_STOCK_PROFILE)
                 + ", and 'stock'"
#endif
            ;
    }

    return ok;
}

bool HasStockProfileSupport()
{
#if defined(ZRL_HAS_STOCK_PROFILE)
    const bool enabled = true;
#else
    const bool enabled = false;
#endif
    return enabled;
}
} // namespace zen::zrl::profiles
