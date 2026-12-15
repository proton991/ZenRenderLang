#pragma once

#include "DiagnosticSink.h"
#include "ZenRenderLang/Diagnostics.h"
#include "ZenFoundation/Templates/HeapVector.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace zen::zrl::detail
{
enum class TokenKind : uint8_t
{
    eEof = 0,
    eInvalid,
    eIdentifier,
    eUIntLiteral,
    eFloatLiteral,
    eStringLiteral,

    // Reserved keywords
    eKwImport,
    eKwAs,
    eKwPipeline,
    eKwFeature,
    eKwInput,
    eKwOutput,
    eKwSetting,
    eKwRange,
    eKwExpose,
    eKwRequires,
    eKwAllowCulling,
    eKwStep,
    eKwWhen,
    eKwDisabled,
    eKwBypass,
    eKwResult,
    eKwTransient,
    eKwHistory,
    eKwVersion,
    eKwNext,
    eKwPass,
    eKwCompute,
    eKwTransfer,
    eKwRaster,
    eKwProgram,
    eKwBind,
    eKwDispatch,
    eKwWorkgroup,
    eKwCopyBuffer,
    eKwCopyTexture,
    eKwColorAttachment,
    eKwViewport,
    eKwDrawFullscreen,
    eKwNeverCull,
    eKwFullWrite,
    eKwTrue,
    eKwFalse,

    // Punctuation & operators
    eLBrace,
    eRBrace,
    eLParen,
    eRParen,
    eLBracket,
    eRBracket,
    eLAngle,
    eRAngle,
    eSemicolon,
    eComma,
    eEquals,
    eColon,
    eColonColon,
    eDot,
    eDotDot,
    eArrow,
    ePlus,
    eMinus,
    eStar,
    eSlash
};

struct Token
{
    TokenKind   kind{TokenKind::eEof};
    std::string text;
    uint32_t    uintValue{0u};
    float       floatValue{0.0f};
    bool        literalValid{true};
    SourceSpan  span;
};

std::string_view  TokenKindName(TokenKind kind);
HeapVector<Token> LexSource(std::string_view     filePath,
                            std::string_view     sourceText,
                            const CompileLimits& limits,
                            DiagnosticSink&      sink);
} // namespace zen::zrl::detail
