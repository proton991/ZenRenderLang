#pragma once

#include "ZenFoundation/Templates/HeapVector.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace zen::zrl
{
enum class DiagnosticPhase : uint8_t
{
    eInput    = 0,
    eLex      = 1,
    eParse    = 2,
    eImport   = 3,
    eResolve  = 4,
    eLower    = 5,
    eValidate = 6,
    eEmit     = 7
};

enum class DiagnosticSeverity : uint8_t
{
    eError   = 0,
    eWarning = 1,
    eNote    = 2
};

struct SourceSpan
{
    std::string file;
    uint32_t    line{0};
    uint32_t    column{0};
    size_t      byteOffset{0};
    size_t      byteLength{0};
};

struct DiagnosticNote
{
    SourceSpan  location;
    std::string message;
};

struct Diagnostic
{
    DiagnosticPhase            phase{DiagnosticPhase::eInput};
    DiagnosticSeverity         severity{DiagnosticSeverity::eError};
    std::string                id;
    SourceSpan                 location;
    std::string                featurePath;
    std::string                pin;
    std::string                message;
    HeapVector<DiagnosticNote> notes;
};

struct CompileLimits
{
    size_t   maxFileBytes{8u * 1024u * 1024u};
    size_t   maxTotalBytes{16u * 1024u * 1024u};
    uint32_t maxImportedFiles{256u};
    uint32_t maxTokensPerFile{262144u};
    size_t   maxIdentifierBytes{4096u};
    uint32_t maxNestingDepth{32u};
    uint32_t maxSubgraphDepth{32u};
    uint32_t maxExpandedSteps{4096u};
    uint32_t maxSlots{65536u};
    uint32_t maxResourcesPerFeature{256u};
    uint32_t maxDiagnostics{256u};
};

std::string_view ToString(DiagnosticPhase phase);
std::string_view ToString(DiagnosticSeverity severity);
std::string      FormatDiagnostic(const Diagnostic& diagnostic);
} // namespace zen::zrl
