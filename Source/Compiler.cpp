#include "ZenRenderLang/Compiler.h"
#include "DiagnosticSink.h"
#include "ModuleLoader.h"
#include "PipelineLowerer.h"
#include "SyntaxChecker.h"
#include <array>
#include <utility>

namespace zen::zrl
{
namespace
{
constexpr std::array<std::string_view, 7> kBuiltinPortTypes = {"bool", "uint32", "float", "name", "image", "texture", "buffer"};

void EmitResolveFailure(const SourceResolveResult& loaded, std::string_view filePath, detail::DiagnosticSink& sink)
{
    SourceSpan span;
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
}
} // namespace

uint64_t HashSourceBytes(std::string_view bytes)
{
    uint64_t hash = 14695981039346656037ull;
    for (const char ch : bytes)
    {
        hash ^= static_cast<uint64_t>(static_cast<uint8_t>(ch));
        hash *= 1099511628211ull;
    }
    return hash;
}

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
        result.dependencyDigests      = std::move(program.dependencyDigests);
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
        EmitResolveFailure(loaded, filePath, sink);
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
    CompileResult result;
    if (options.syntaxOnly)
    {
        result = CheckSyntaxOnly(input, options);
    }
    else
    {
        result.syntaxOnly = false;
        FileSystemSourceResolver defaultResolver;
        const SourceResolver&    activeResolver = options.resolver != nullptr ? *options.resolver : defaultResolver;
        detail::DiagnosticSink   sink(result.diagnostics, options.limits.maxDiagnostics);

        {
            detail::LoadedProgram     program = detail::LoadProgram(input, options, activeResolver, sink);
            detail::ProgramResolution resolution;
            result.dependencies      = std::move(program.dependencies);
            result.dependencyDigests = std::move(program.dependencyDigests);
            if (!sink.ShouldStop() && !program.modules.empty())
            {
                detail::CheckProgramSyntaxAndNames(program, options, sink, &resolution);
            }
            if (!sink.HasErrors() && !sink.ShouldStop() && !program.modules.empty())
            {
                detail::LoweredArtifacts artifacts;
                if (detail::LowerAndValidatePipeline(program, resolution, hostRegistry, availableCapabilities, options, sink,
                                                     artifacts))
                {
                    result.candidate           = std::move(artifacts.pipeline);
                    result.entryPipelineName   = std::move(artifacts.entryPipelineName);
                    result.hasAuthoredFeatures = artifacts.hasAuthoredFeatures;
                    result.authoredFeatures    = std::move(artifacts.authoredFeatures);
                    result.requiredPrograms    = std::move(artifacts.requiredPrograms);
                    result.deferredChecks      = std::move(artifacts.deferredChecks);
                }
            }
        }

        result.diagnosticsTruncated = sink.IsTruncated();
        result.status               = sink.HasErrors() ? CompileStatus::eFailed : CompileStatus::eSuccess;
    }
    return result;
}

CompileResult Compiler::CompileFile(std::string_view                 filePath,
                                    const rc::RenderFeatureRegistry& hostRegistry,
                                    std::span<const NameID>          availableCapabilities,
                                    const CompileOptions&            options) const
{
    CompileResult result;
    if (options.syntaxOnly)
    {
        result = CheckSyntaxOnlyFile(filePath, options);
    }
    else
    {
        result.syntaxOnly = false;
        FileSystemSourceResolver  defaultResolver;
        const SourceResolver&     activeResolver = options.resolver != nullptr ? *options.resolver : defaultResolver;
        const SourceResolveResult loaded         = activeResolver.ReadFile(filePath, options.limits.maxFileBytes);

        if (loaded.status != SourceResolveStatus::eOk)
        {
            detail::DiagnosticSink sink(result.diagnostics, options.limits.maxDiagnostics);
            EmitResolveFailure(loaded, filePath, sink);
            result.diagnosticsTruncated = sink.IsTruncated();
            result.status               = CompileStatus::eFailed;
        }
        else
        {
            SourceInput input;
            input.path = loaded.canonicalPath;
            input.text = loaded.text;
            result     = Compile(input, hostRegistry, availableCapabilities, options);
        }
    }
    return result;
}

CompileResult Compiler::CompileFeatureLibrary(const SourceInput&               input,
                                              const rc::RenderFeatureRegistry& hostRegistry,
                                              const CompileOptions&            options) const
{
    CompileResult result;
    result.syntaxOnly = false;
    FileSystemSourceResolver defaultResolver;
    const SourceResolver&    activeResolver = options.resolver != nullptr ? *options.resolver : defaultResolver;
    detail::DiagnosticSink   sink(result.diagnostics, options.limits.maxDiagnostics);

    {
        detail::LoadedProgram     program = detail::LoadProgram(input, options, activeResolver, sink);
        detail::ProgramResolution resolution;
        result.dependencies      = std::move(program.dependencies);
        result.dependencyDigests = std::move(program.dependencyDigests);
        if (!sink.ShouldStop() && !program.modules.empty())
        {
            detail::CheckProgramSyntaxAndNames(program, options, sink, &resolution);
        }
        if (!sink.HasErrors() && !sink.ShouldStop() && !program.modules.empty())
        {
            detail::LoweredArtifacts artifacts;
            if (detail::LowerFeatureLibrary(program, resolution, hostRegistry, options, sink, artifacts))
            {
                result.candidate           = std::move(artifacts.pipeline);
                result.hasAuthoredFeatures = artifacts.hasAuthoredFeatures;
                result.authoredFeatures    = std::move(artifacts.authoredFeatures);
                result.requiredPrograms    = std::move(artifacts.requiredPrograms);
                result.deferredChecks      = std::move(artifacts.deferredChecks);
            }
        }
    }

    result.diagnosticsTruncated = sink.IsTruncated();
    result.status               = sink.HasErrors() ? CompileStatus::eFailed : CompileStatus::eSuccess;
    return result;
}

CompileResult Compiler::CompileFeatureLibraryFile(std::string_view                 filePath,
                                                  const rc::RenderFeatureRegistry& hostRegistry,
                                                  const CompileOptions&            options) const
{
    CompileResult             result;
    FileSystemSourceResolver  defaultResolver;
    const SourceResolver&     activeResolver = options.resolver != nullptr ? *options.resolver : defaultResolver;
    const SourceResolveResult loaded         = activeResolver.ReadFile(filePath, options.limits.maxFileBytes);

    if (loaded.status != SourceResolveStatus::eOk)
    {
        detail::DiagnosticSink sink(result.diagnostics, options.limits.maxDiagnostics);
        EmitResolveFailure(loaded, filePath, sink);
        result.diagnosticsTruncated = sink.IsTruncated();
        result.status               = CompileStatus::eFailed;
    }
    else
    {
        SourceInput input;
        input.path = loaded.canonicalPath;
        input.text = loaded.text;
        result     = CompileFeatureLibrary(input, hostRegistry, options);
    }

    return result;
}
} // namespace zen::zrl
