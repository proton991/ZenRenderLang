#include <ZenRenderLang/Compiler.h>
#include <cstdio>
#include <string>

namespace
{
bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
}

bool TestVersionAndLimits()
{
    const zen::zrl::CompileLimits limits = zen::zrl::Compiler::DefaultLimits();
    const bool ok = Expect(zen::zrl::kVersionMajor == 0u && zen::zrl::kVersionMinor == 2u && zen::zrl::kVersionPatch == 0u,
                           "Version matches Zen 0.2.0 release series")
                 && Expect(zen::zrl::kSourceExtension == ".zrl", "Source extension is .zrl")
                 && Expect(limits.maxFileBytes == zen::rc::RenderPipeline::kMaxAssetBytes,
                           "Max file bytes matches RenderPipeline::kMaxAssetBytes")
                 && Expect(limits.maxNestingDepth == 32u, "Max nesting depth is 32")
                 && Expect(limits.maxSubgraphDepth == 32u, "Max subgraph nesting depth is 32")
                 && Expect(limits.maxExpandedSteps == 4096u, "Max expanded steps is 4096")
                 && Expect(limits.maxSlots == 65536u, "Max slots is 65536")
                 && Expect(limits.maxIdentifierBytes == 4096u, "Max identifier length is 4096");
    return ok;
}

bool TestBuiltinPortTypesMatchRegistry()
{
    zen::rc::RenderFeatureRegistry          registry;
    const std::span<const std::string_view> builtins = zen::zrl::Compiler::BuiltinPortTypeNames();
    bool                                    ok       = Expect(builtins.size() == 7u, "Exactly 7 built-in port types");
    for (const std::string_view name : builtins)
    {
        const zen::NameID     id(name);
        const std::type_index resolved = registry.HostType(id);
        const bool            known    = resolved != std::type_index(typeid(void));
        ok                             = ok && Expect(known, "Built-in port type resolves in RenderFeatureRegistry")
                                      && Expect(zen::zrl::Compiler::IsBuiltinPortType(name), "IsBuiltinPortType agrees with BuiltinPortTypeNames");
    }
    ok = ok && Expect(!zen::zrl::Compiler::IsBuiltinPortType("CustomHostBundle"), "Unknown type is not built-in");
    return ok;
}

bool TestSyntaxOnlyAndCompileBoundary()
{
    zen::zrl::Compiler    compiler;
    zen::zrl::SourceInput sample;
    sample.path                           = "empty_pipeline.zrl";
    sample.text                           = "pipeline Empty {}";

    const zen::zrl::CompileResult checked = compiler.CheckSyntaxOnly(sample);
    bool ok                               = Expect(checked.Succeeded(), "CheckSyntaxOnly accepts valid empty pipeline")
                                         && Expect(checked.syntaxOnly, "CheckSyntaxOnly marks result as syntax-only")
                                         && Expect(checked.diagnostics.empty(), "Valid pipeline produces zero diagnostics")
                                         && Expect(checked.candidate.steps.empty(), "Syntax-only check leaves RenderPipeline candidate empty");

    zen::zrl::CompileOptions tightOptions;
    tightOptions.limits.maxFileBytes        = 4u;
    const zen::zrl::CompileResult oversized = compiler.CheckSyntaxOnly(sample, tightOptions);
    ok = ok && Expect(oversized.status == zen::zrl::CompileStatus::eFailed, "Oversized input fails before lexing")
      && Expect(oversized.diagnostics.size() == 1u && oversized.diagnostics[0].id == "ZRL0002",
                "Oversized input emits ZRL0002");

    zen::rc::RenderFeatureRegistry emptyRegistry;
    const zen::zrl::CompileResult  compiled = compiler.Compile(sample, emptyRegistry);
    ok                                      = ok
                                           && Expect(compiled.status == zen::zrl::CompileStatus::eFailed && !compiled.syntaxOnly && !compiled.diagnostics.empty()
                                                         && compiled.diagnostics[0].id == "ZRL6001" && compiled.candidate.steps.empty(),
                                                     "Full Compile validates empty pipeline via RenderPipeline::Validate and reports ZRL6001");

    zen::zrl::CompileOptions syntaxOpt;
    syntaxOpt.syntaxOnly                         = true;
    const zen::zrl::CompileResult compiledSyntax = compiler.Compile(sample, emptyRegistry, {}, syntaxOpt);
    ok                                           = ok
                                                && Expect(compiledSyntax.Succeeded() && compiledSyntax.syntaxOnly,
                                                          "Compile with syntaxOnly=true delegates cleanly to CheckSyntaxOnly");
    return ok;
}
} // namespace

int main()
{
    const bool passed = TestVersionAndLimits() && TestBuiltinPortTypesMatchRegistry() && TestSyntaxOnlyAndCompileBoundary();
    return passed ? 0 : 1;
}
