#pragma once

#include "ZenRenderLang/HostContracts.h"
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

// Registers the M4 Compute/Transfer host profile (offline CPU metadata + ReadbackBuffer/RawBuffer host types):
// - Custom host types: "ReadbackBuffer" (RHIResourcePtr<RHIBuffer>), "RawBuffer" (RHIBuffer*)
// - Programs: "WritePattern" (unguarded 64x1x1), "WritePatternGuarded" (guarded 64x1x1 + Params),
//             "AddOffsetGuarded" (guarded 64x1x1 + Params + OffsetParams), "FillImageGuarded" (guarded 8x8x1 + Params)
bool RegisterComputeProfile(rc::RenderFeatureRegistry& registry, HostContract& outHostContract, std::string& outError);

// Registers the M5 Raster & Mixed host profile (offline CPU metadata + samplers + compute/raster contracts):
// - Includes compute/transfer host types and native CopyTexture / TextureInput
// - Programs: "Gradient", "Composite", "CompositeFullscreen", "GenerateGradient", "FillImageGuarded",
//             plus M4 compute programs ("WritePattern", "WritePatternGuarded", "AddOffsetGuarded")
// - Samplers: "LinearClamp", "NearestClamp"
bool RegisterRasterProfile(rc::RenderFeatureRegistry& registry, HostContract& outHostContract, std::string& outError);

// Resolves a named CLI/test profile ("minimal", "two-views", "compute", "compute-readback", "raster", "mixed",
// "presentation", and optionally "stock").
bool BuildHostProfileRegistry(std::string_view           profileName,
                              rc::RenderFeatureRegistry& outRegistry,
                              std::string&               outCanonicalName,
                              std::string&               outError,
                              HostContract*              outHostContract = nullptr);

bool HasStockProfileSupport();
} // namespace zen::zrl::profiles
