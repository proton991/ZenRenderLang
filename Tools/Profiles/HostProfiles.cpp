#include "HostProfiles.h"
#include <ZenRender/Features/CopyTexture.h>

#if defined(ZRL_HAS_STOCK_PROFILE)
#    include <ZenRender/Renderer/ScenePipeline.h>
#endif

namespace zen::zrl::profiles
{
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

bool BuildHostProfileRegistry(std::string_view           profileName,
                              rc::RenderFeatureRegistry& outRegistry,
                              std::string&               outCanonicalName,
                              std::string&               outError)
{
    bool ok     = false;
    outRegistry = rc::RenderFeatureRegistry{};
    outCanonicalName.clear();
    outError.clear();

    if (profileName.empty() || profileName == "minimal" || profileName == "two-views")
    {
        outCanonicalName = (profileName == "two-views") ? "two-views" : "minimal";
        ok               = RegisterTwoViewsProfile(outRegistry, outError);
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
                 + "'; supported profiles are 'minimal' (alias 'two-views')"
#if defined(ZRL_HAS_STOCK_PROFILE)
                 + " and 'stock'"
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
