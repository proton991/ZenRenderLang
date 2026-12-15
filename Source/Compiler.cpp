#include "ZenRenderLang/Compiler.h"
#include "DiagnosticSink.h"
#include "ModuleLoader.h"
#include "SyntaxChecker.h"
#include <array>
#include <utility>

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
    result.syntaxOnly = true;

    FileSystemSourceResolver defaultResolver;
    const SourceResolver&    activeResolver = options.resolver != nullptr ? *options.resolver : defaultResolver;
    detail::DiagnosticSink   sink(result.diagnostics, options.limits.maxDiagnostics);

    {
        detail::LoadedProgram program = detail::LoadProgram(input, options, activeResolver, sink);
        result.dependencies           = std::move(program.dependencies);
        if (!sink.ShouldStop() && !program.modules.empty())
        {
            detail::CheckProgramSyntaxAndNames(program, options, sink);
        }
    }

    result.diagnosticsTruncated = sink.IsTruncated();
    result.status               = sink.HasErrors() ? CompileStatus::eFailed : CompileStatus::eSuccess;
    return result;
}

CompileResult Compiler::CheckSyntaxOnlyFile(std::string_view filePath, const CompileOptions& options) const
{
    CompileResult result;
    result.syntaxOnly = true;

    FileSystemSourceResolver  defaultResolver;
    const SourceResolver&     activeResolver = options.resolver != nullptr ? *options.resolver : defaultResolver;
    const SourceResolveResult loaded         = activeResolver.ReadFile(filePath, options.limits.maxFileBytes);

    if (loaded.status != SourceResolveStatus::eOk)
    {
        detail::DiagnosticSink sink(result.diagnostics, options.limits.maxDiagnostics);
        SourceSpan             span;
        span.file           = loaded.canonicalPath.empty() ? std::string(filePath) : loaded.canonicalPath;
        std::string_view id = "ZRL0010";
        if (loaded.status == SourceResolveStatus::eTooLarge)
        {
            id = "ZRL0002";
        }
        else if (loaded.status == SourceResolveStatus::eNotFound)
        {
            id = "ZRL0013";
        }
        else if (loaded.status == SourceResolveStatus::eInvalidPath)
        {
            id = "ZRL0014";
        }
        sink.EmitError(DiagnosticPhase::eInput, id, span,
                       loaded.errorMessage.empty() ? "Failed to read source file" : loaded.errorMessage);
        result.diagnosticsTruncated = sink.IsTruncated();
        result.status               = CompileStatus::eFailed;
    }
    else
    {
        SourceInput input;
        input.path = loaded.canonicalPath;
        input.text = loaded.text;
        result     = CheckSyntaxOnly(input, options);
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
    if (options.syntaxOnly)
    {
        result = CheckSyntaxOnly(input, options);
    }
    else
    {
        detail::DiagnosticSink sink(result.diagnostics, options.limits.maxDiagnostics);
        if (input.text.size() > options.limits.maxFileBytes)
        {
            SourceSpan span;
            span.file = input.path;
            sink.EmitError(DiagnosticPhase::eInput, "ZRL0002", span, "Source input exceeds configured byte limit");
            result.diagnosticsTruncated = sink.IsTruncated();
            result.status               = CompileStatus::eFailed;
        }
        else
        {
            sink.Emit(MakeNotImplementedDiagnostic(
                input, DiagnosticPhase::eLower,
                "Full compilation and lowering to RenderPipeline are not implemented in M1; use CheckSyntaxOnly or wait for M2"));
            result.diagnosticsTruncated = sink.IsTruncated();
            result.status               = CompileStatus::eNotImplemented;
        }
    }
    return result;
}
} // namespace zen::zrl
