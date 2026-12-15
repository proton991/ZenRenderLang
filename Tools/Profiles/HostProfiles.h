#pragma once

#include "ZenRender/Renderer/Renderer.h"
#include <string>
#include <string_view>

namespace zen::zrl::profiles
{
// Public-Renderer equivalent of ZenRender/Example/ClearTarget.h.
class ClearTargetFeature final : public rc::RenderFeature
{
public:
    static rc::RenderFeatureType Type();
    bool                         Build(rc::RenderBuild& build) override;
};

// Registers the shared TwoViews/minimal host profile:
// - Custom host types: "RawTexture" (RHITexture*), "Color" (zen::Color)
// - Built-in "image" (RHIResourcePtr<RHITexture>) and "bool" remain built-ins
// - Features: ClearTarget plus native ZenRender::Features CopyTexture and TextureInput
bool RegisterTwoViewsProfile(rc::RenderFeatureRegistry& registry, std::string& outError);

// Resolves a named CLI/test profile ("minimal", "two-views", and optionally "stock").
bool BuildHostProfileRegistry(std::string_view           profileName,
                              rc::RenderFeatureRegistry& outRegistry,
                              std::string&               outCanonicalName,
                              std::string&               outError);

bool HasStockProfileSupport();
} // namespace zen::zrl::profiles
