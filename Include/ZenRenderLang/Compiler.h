#pragma once

#include "ZenRenderLang/Diagnostics.h"
#include "ZenRenderLang/HistoryStorage.h"
#include "ZenRenderLang/HostContracts.h"
#include "ZenRenderLang/SourceResolver.h"
#include "ZenRenderLang/Version.h"
#include "ZenRender/Renderer/RenderPipeline.h"
#include <span>
#include <string>
#include <string_view>

namespace zen::zrl
{
enum class CompileStatus : uint8_t
{
    eSuccess        = 0,
    eFailed         = 1,
    eNotImplemented = 2
};

struct SourceInput
{
    std::string path;
    std::string text;
};

struct SourceDependencyDigest
{
    std::string canonicalPath;
    uint64_t    contentHash{0u};
    size_t      byteLength{0u};
};

// Deterministic 64-bit FNV-1a content hash for bounded source bytes.
uint64_t HashSourceBytes(std::string_view bytes);

struct CompileOptions
{
    std::string             entryPipeline;
    HeapVector<std::string> importRoots;
    CompileLimits           limits;
    const SourceResolver*   resolver{nullptr};
    bool                    syntaxOnly{false};
    HostContract            host;
};

struct CompileResult
{
    CompileStatus                      status{CompileStatus::eFailed};
    bool                               syntaxOnly{false};
    bool                               diagnosticsTruncated{false};
    bool                               hasAuthoredFeatures{false};
    std::string                        entryPipelineName;
    rc::RenderPipeline                 candidate;
    HeapVector<Diagnostic>             diagnostics;
    HeapVector<std::string>            dependencies;
    HeapVector<SourceDependencyDigest> dependencyDigests;
    HeapVector<std::string>            authoredFeatures;
    HeapVector<std::string>            requiredPrograms;
    HeapVector<std::string>            deferredChecks;

    bool Succeeded() const
    {
        return status == CompileStatus::eSuccess;
    }
};

// CPU-only compiler interface linking solely against ZenRender::Renderer.
// Compiles composition pipelines and authored pass-defined features against a host-supplied
// RenderFeatureRegistry and HostContract, maps ZenRender validation diagnostics back to source
// locations, exports versioned composition-only .zenpipeline binaries atomically, and formats
// offline inspections.
class Compiler
{
public:
    static CompileLimits                     DefaultLimits();
    static std::span<const std::string_view> BuiltinPortTypeNames();
    static bool                              IsBuiltinPortType(std::string_view typeName);

    CompileResult CheckSyntaxOnly(const SourceInput& input, const CompileOptions& options = {}) const;
    CompileResult CheckSyntaxOnlyFile(std::string_view filePath, const CompileOptions& options = {}) const;
    CompileResult Compile(const SourceInput&               input,
                          const rc::RenderFeatureRegistry& hostRegistry,
                          std::span<const NameID>          availableCapabilities = {},
                          const CompileOptions&            options               = {}) const;
    CompileResult CompileFile(std::string_view                 filePath,
                              const rc::RenderFeatureRegistry& hostRegistry,
                              std::span<const NameID>          availableCapabilities = {},
                              const CompileOptions&            options               = {}) const;

    // Compiles pass-defined features (including imports) from a feature library or module into
    // CompileResult::candidate.registry without requiring an entry pipeline, making them callable
    // from native C++ RenderPipeline graphs.
    CompileResult CompileFeatureLibrary(const SourceInput&               input,
                                        const rc::RenderFeatureRegistry& hostRegistry,
                                        const CompileOptions&            options = {}) const;
    CompileResult CompileFeatureLibraryFile(std::string_view                 filePath,
                                            const rc::RenderFeatureRegistry& hostRegistry,
                                            const CompileOptions&            options = {}) const;
};

bool        SavePipelineAtomic(const rc::RenderPipeline& pipeline, std::string_view outputPath, Diagnostic& outError);
bool        LoadPipelineBinary(std::string_view                 inputPath,
                               const rc::RenderFeatureRegistry& registry,
                               rc::RenderPipeline&              outPipeline,
                               Diagnostic&                      outError);
std::string FormatPipelineInspection(const rc::RenderPipeline&    pipeline,
                                     std::string_view             pipelineName,
                                     std::string_view             profileName,
                                     std::span<const std::string> dependencies,
                                     bool                         fromBinary       = false,
                                     std::span<const std::string> requiredPrograms = {},
                                     std::span<const std::string> authoredFeatures = {},
                                     std::span<const std::string> deferredChecks   = {});
} // namespace zen::zrl
