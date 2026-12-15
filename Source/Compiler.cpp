#include "ZenRenderLang/Compiler.h"
#include <array>

namespace zen::zrl
{
namespace
{
constexpr std::array<std::string_view, 7> kBuiltinPortTypes = {"bool", "uint32", "float", "name", "image", "texture", "buffer"};

Diagnostic MakeNotImplementedDiagnostic(const SourceInput& input, DiagnosticPhase phase, std::string_view message)
{
    Diagnostic diagnostic;
    diagnostic.phase         = phase;
    diagnostic.severity      = DiagnosticSeverity::eError;
    diagnostic.id            = "ZRL0001";
    diagnostic.location.file = input.path;
    diagnostic.message       = std::string(message);
    return diagnostic;
}

bool ValidateInputBudget(const SourceInput& input, const CompileLimits& limits, HeapVector<Diagnostic>& diagnostics)
{
    bool valid = true;
    if (input.text.size() > limits.maxFileBytes)
    {
        Diagnostic diagnostic;
        diagnostic.phase         = DiagnosticPhase::eInput;
        diagnostic.severity      = DiagnosticSeverity::eError;
        diagnostic.id            = "ZRL0002";
        diagnostic.location.file = input.path;
        diagnostic.message       = "Source input exceeds configured byte limit";
        diagnostics.push_back(std::move(diagnostic));
        valid = false;
    }
    return valid;
}
} // namespace

CompileLimits Compiler::DefaultLimits()
{
    CompileLimits limits;
    limits.maxFileBytes = rc::RenderPipeline::kMaxAssetBytes;
    return limits;
}

std::span<const std::string_view> Compiler::BuiltinPortTypeNames()
{
    return std::span<const std::string_view>(kBuiltinPortTypes.data(), kBuiltinPortTypes.size());
}

bool Compiler::IsBuiltinPortType(std::string_view typeName)
{
    bool found = false;
    for (const std::string_view builtin : kBuiltinPortTypes)
    {
        if (builtin == typeName)
        {
            found = true;
            break;
        }
    }
    return found;
}

CompileResult Compiler::CheckSyntaxOnly(const SourceInput& input, const CompileOptions& options) const
{
    CompileResult result;
    if (!ValidateInputBudget(input, options.limits, result.diagnostics))
    {
        result.status = CompileStatus::eFailed;
    }
    else
    {
        result.status = CompileStatus::eNotImplemented;
        result.diagnostics.push_back(MakeNotImplementedDiagnostic(
            input, DiagnosticPhase::eParse, "Parser is not implemented in M0; syntax checking begins in M1"));
    }
    return result;
}

CompileResult Compiler::Compile(const SourceInput&               input,
                                const rc::RenderFeatureRegistry& hostRegistry,
                                std::span<const NameID>          availableCapabilities,
                                const CompileOptions&            options) const
{
    static_cast<void>(hostRegistry);
    static_cast<void>(availableCapabilities);
    CompileResult result;
    if (!ValidateInputBudget(input, options.limits, result.diagnostics))
    {
        result.status = CompileStatus::eFailed;
    }
    else
    {
        result.status = CompileStatus::eNotImplemented;
        result.diagnostics.push_back(MakeNotImplementedDiagnostic(
            input, DiagnosticPhase::eParse, "Compilation is not implemented in M0; parser and lowering begin in M1-M2"));
    }
    return result;
}
} // namespace zen::zrl
