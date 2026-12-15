#pragma once

#include "ZenRenderLang/Diagnostics.h"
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

struct CompileOptions
{
    std::string             entryPipeline;
    HeapVector<std::string> importRoots;
    CompileLimits           limits;
    const SourceResolver*   resolver{nullptr};
    bool                    syntaxOnly{false};
};

struct CompileResult
{
    CompileStatus           status{CompileStatus::eFailed};
    bool                    syntaxOnly{false};
    bool                    diagnosticsTruncated{false};
    rc::RenderPipeline      candidate;
    HeapVector<Diagnostic>  diagnostics;
    HeapVector<std::string> dependencies;

    bool Succeeded() const
    {
        return status == CompileStatus::eSuccess;
    }
};

// CPU-only compiler interface linking solely against ZenRender::Renderer.
// M1 provides bounded lexing, parsing, import resolution, syntax/name checking and diagnostics.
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
};
} // namespace zen::zrl
