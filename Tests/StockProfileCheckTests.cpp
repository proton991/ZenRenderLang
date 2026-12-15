#include <ZenRenderLang/Compiler.h>
#include <ZenRender/Renderer/ScenePipeline.h>
#include <cstdio>

int main()
{
    zen::rc::RenderPipeline   stock;
    zen::rc::RenderDiagnostic diagnostic;
    bool ok = zen::rc::CreateScenePipeline(stock) && stock.Validate(diagnostic) && stock.inputs.size() == 10u
           && stock.steps.size() == 18u && stock.results.size() == 1u;

    if (ok)
    {
        zen::zrl::Compiler    compiler;
        zen::zrl::SourceInput sample;
        sample.path                          = "stock_probe.zrl";
        sample.text                          = "pipeline StockProbe {}";
        const zen::zrl::CompileResult result = compiler.Compile(sample, stock.registry);
        ok                                   = result.status == zen::zrl::CompileStatus::eFailed && !result.diagnostics.empty()
                                            && result.diagnostics[0].id == "ZRL6001" && result.candidate.steps.empty();
    }

    if (!ok)
    {
        std::fprintf(stderr, "Stock profile coexistence check failed: %s\n", diagnostic.message.c_str());
    }
    return ok ? 0 : 1;
}
