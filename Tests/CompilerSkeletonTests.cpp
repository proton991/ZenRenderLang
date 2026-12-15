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

bool TestM0StubAndBudgetDiagnostics()
{
    zen::zrl::Compiler    compiler;
    zen::zrl::SourceInput sample;
    sample.path                        = "Examples/Spec/01_gate_with_bypass.zrl";
    sample.text                        = "pipeline Empty {}";

    const zen::zrl::CompileResult stub = compiler.CheckSyntaxOnly(sample);
    bool ok = Expect(stub.status == zen::zrl::CompileStatus::eNotImplemented, "M0 CheckSyntaxOnly reports eNotImplemented")
           && Expect(!stub.Succeeded(), "M0 CheckSyntaxOnly does not report Succeeded")
           && Expect(stub.diagnostics.size() == 1u, "M0 CheckSyntaxOnly emits one diagnostic")
           && Expect(stub.candidate.steps.empty(), "Failed compile leaves candidate empty");

    if (ok)
    {
        const std::string formatted = zen::zrl::FormatDiagnostic(stub.diagnostics[0]);
        ok = Expect(formatted.find("ZRL0001/parse") != std::string::npos, "Formatted diagnostic includes ID and phase");
    }

    zen::zrl::CompileOptions tightOptions;
    tightOptions.limits.maxFileBytes        = 4u;
    const zen::zrl::CompileResult oversized = compiler.CheckSyntaxOnly(sample, tightOptions);
    ok = ok && Expect(oversized.status == zen::zrl::CompileStatus::eFailed, "Oversized input fails before parsing")
      && Expect(oversized.diagnostics.size() == 1u && oversized.diagnostics[0].id == "ZRL0002",
                "Oversized input emits ZRL0002");

    zen::rc::RenderFeatureRegistry emptyRegistry;
    const zen::zrl::CompileResult  compiled = compiler.Compile(sample, emptyRegistry);
    ok = ok && Expect(compiled.status == zen::zrl::CompileStatus::eNotImplemented, "M0 Compile reports eNotImplemented");
    return ok;
}
} // namespace

int main()
{
    const bool passed = TestVersionAndLimits() && TestBuiltinPortTypesMatchRegistry() && TestM0StubAndBudgetDiagnostics();
    return passed ? 0 : 1;
}
