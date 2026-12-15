#include <ZenRenderLang/Compiler.h>
#include <cstdio>

namespace
{
class StubFeature final : public zen::rc::RenderFeature
{
public:
    static zen::rc::RenderFeatureType Type()
    {
        zen::rc::RenderFeatureType type;
        type.name    = zen::NameID("StubProducer");
        type.inputs  = {zen::rc::RenderPort::Host<bool>("enabled")};
        type.outputs = {zen::rc::RenderPort::Texture("color")};
        type.create  = [](std::span<const zen::rc::RenderParameter>) -> zen::UniquePtr<zen::rc::RenderFeature> {
            return zen::MakeUnique<StubFeature>();
        };
        return type;
    }

    bool Build(zen::rc::RenderBuild& build) override
    {
        static_cast<void>(build);
        return true;
    }
};
} // namespace

int main()
{
    zen::rc::RenderPipeline     pipeline;
    zen::rc::RenderDiagnostic   diagnostic;
    const zen::rc::RenderSource enabled  = pipeline.AddInput<bool>("enabled");
    const bool                  added    = pipeline.AddFeature<StubFeature>("Produce", {{"enabled", enabled}});
    pipeline.results                     = {{"Produce", "color"}};

    const zen::zrl::CompileLimits limits = zen::zrl::Compiler::DefaultLimits();
    const bool valid = added && pipeline.Validate(diagnostic) && limits.maxFileBytes == zen::rc::RenderPipeline::kMaxAssetBytes
                    && zen::zrl::Compiler::IsBuiltinPortType("image") && zen::zrl::Compiler::IsBuiltinPortType("texture")
                    && zen::zrl::Compiler::IsBuiltinPortType("buffer");

    if (valid)
    {
        std::printf("ZenRenderLang %.*s CPU-only minimal consumer validated successfully.\n",
                    static_cast<int>(zen::zrl::kVersionString.size()), zen::zrl::kVersionString.data());
    }
    else
    {
        std::fprintf(stderr, "Minimal consumer validation failed: %s\n", diagnostic.message.c_str());
    }
    return valid ? 0 : 1;
}
