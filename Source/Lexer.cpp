#include "Lexer.h"
#include "Utf8.h"
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace zen::zrl::detail
{
namespace
{
struct KeywordEntry
{
    std::string_view text;
    TokenKind        kind;
};

constexpr std::array<KeywordEntry, 37> kReservedKeywords = {{
    {"import", TokenKind::eKwImport},
    {"as", TokenKind::eKwAs},
    {"pipeline", TokenKind::eKwPipeline},
    {"feature", TokenKind::eKwFeature},
    {"input", TokenKind::eKwInput},
    {"output", TokenKind::eKwOutput},
    {"setting", TokenKind::eKwSetting},
    {"range", TokenKind::eKwRange},
    {"expose", TokenKind::eKwExpose},
    {"requires", TokenKind::eKwRequires},
    {"allow_culling", TokenKind::eKwAllowCulling},
    {"step", TokenKind::eKwStep},
    {"when", TokenKind::eKwWhen},
    {"disabled", TokenKind::eKwDisabled},
    {"bypass", TokenKind::eKwBypass},
    {"result", TokenKind::eKwResult},
    {"transient", TokenKind::eKwTransient},
    {"history", TokenKind::eKwHistory},
    {"version", TokenKind::eKwVersion},
    {"next", TokenKind::eKwNext},
    {"pass", TokenKind::eKwPass},
    {"compute", TokenKind::eKwCompute},
    {"transfer", TokenKind::eKwTransfer},
    {"raster", TokenKind::eKwRaster},
    {"program", TokenKind::eKwProgram},
    {"bind", TokenKind::eKwBind},
    {"dispatch", TokenKind::eKwDispatch},
    {"workgroup", TokenKind::eKwWorkgroup},
    {"copy_buffer", TokenKind::eKwCopyBuffer},
    {"copy_texture", TokenKind::eKwCopyTexture},
    {"color_attachment", TokenKind::eKwColorAttachment},
    {"viewport", TokenKind::eKwViewport},
    {"draw_fullscreen", TokenKind::eKwDrawFullscreen},
    {"never_cull", TokenKind::eKwNeverCull},
    {"full_write", TokenKind::eKwFullWrite},
    {"true", TokenKind::eKwTrue},
    {"false", TokenKind::eKwFalse},
}};

bool IsAsciiIdentStart(unsigned char ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_';
}

bool IsAsciiIdentContinue(unsigned char ch)
{
    return IsAsciiIdentStart(ch) || (ch >= '0' && ch <= '9');
}

bool IsAsciiDigit(unsigned char ch)
{
    return ch >= '0' && ch <= '9';
}

bool IsAsciiHexDigit(unsigned char ch)
{
    return IsAsciiDigit(ch) || (ch >= 'A' && ch <= 'F') || (ch >= 'a' && ch <= 'f');
}

uint32_t HexDigitValue(unsigned char ch)
{
    uint32_t value = 0u;
    if (ch >= '0' && ch <= '9')
    {
        value = static_cast<uint32_t>(ch - '0');
    }
    else if (ch >= 'A' && ch <= 'F')
    {
        value = 10u + static_cast<uint32_t>(ch - 'A');
    }
    else if (ch >= 'a' && ch <= 'f')
    {
        value = 10u + static_cast<uint32_t>(ch - 'a');
    }
    return value;
}

TokenKind LookupKeyword(std::string_view text)
{
    TokenKind kind = TokenKind::eIdentifier;
    for (const KeywordEntry& entry : kReservedKeywords)
    {
        if (entry.text == text)
        {
            kind = entry.kind;
            break;
        }
    }
    return kind;
}

class LexerState
{
public:
    LexerState(std::string_view filePath, std::string_view text, const CompileLimits& limits, DiagnosticSink& sink) :
        m_filePath(filePath), m_text(text), m_limits(limits), m_sink(sink)
    {
        if (m_text.size() >= 3u && static_cast<uint8_t>(m_text[0]) == 0xEFu && static_cast<uint8_t>(m_text[1]) == 0xBBu
            && static_cast<uint8_t>(m_text[2]) == 0xBFu)
        {
            m_offset          = 3u;
            m_lineStartOffset = 3u;
        }
    }

    HeapVector<Token> Run()
    {
        HeapVector<Token> tokens;
        bool              tokenLimitHit = false;

        while (!tokenLimitHit && !m_sink.ShouldStop() && m_offset < m_text.size())
        {
            const unsigned char ch = static_cast<unsigned char>(m_text[m_offset]);
            if (ch == ' ' || ch == '\t')
            {
                ++m_offset;
            }
            else if (ch == '\n')
            {
                ++m_offset;
                ++m_line;
                m_lineStartOffset = m_offset;
            }
            else if (ch == '\r')
            {
                ConsumeCarriageReturn();
            }
            else if (ch == '\0')
            {
                EmitByteError("ZRL1003", "Embedded NUL byte is not allowed in source", 1u);
                ++m_offset;
            }
            else if (ch == '/' && m_offset + 1u < m_text.size() && m_text[m_offset + 1u] == '/')
            {
                ConsumeLineComment();
            }
            else if (ch == '/' && m_offset + 1u < m_text.size() && m_text[m_offset + 1u] == '*')
            {
                ConsumeBlockComment();
            }
            else if (ch >= 0x80u)
            {
                ConsumeUnexpectedNonAscii();
            }
            else
            {
                if (tokens.size() >= m_limits.maxTokensPerFile)
                {
                    EmitByteError("ZRL0004", "Token count exceeds configured limit", 1u);
                    tokenLimitHit = true;
                }
                else
                {
                    Token token;
                    bool  emitToken = true;
                    if (IsAsciiIdentStart(ch))
                    {
                        token = LexIdentifierOrKeyword();
                    }
                    else if (IsAsciiDigit(ch))
                    {
                        token = LexNumber();
                    }
                    else if (ch == '"')
                    {
                        token = LexString();
                    }
                    else
                    {
                        emitToken = LexPunctuation(token);
                    }

                    if (emitToken)
                    {
                        tokens.push_back(std::move(token));
                    }
                }
            }
        }

        Token eofToken;
        eofToken.kind = TokenKind::eEof;
        eofToken.span = MakeSpan(m_line, CurrentColumn(), m_offset, 0u);
        tokens.push_back(std::move(eofToken));
        return tokens;
    }

private:
    uint32_t CurrentColumn() const
    {
        return static_cast<uint32_t>((m_offset - m_lineStartOffset) + 1u);
    }

    SourceSpan MakeSpan(uint32_t line, uint32_t column, size_t byteOffset, size_t byteLength) const
    {
        SourceSpan span;
        span.file       = m_filePath;
        span.line       = line;
        span.column     = column;
        span.byteOffset = byteOffset;
        span.byteLength = byteLength;
        return span;
    }

    void EmitByteError(std::string_view id, std::string_view message, size_t byteLength)
    {
        const SourceSpan span = MakeSpan(m_line, CurrentColumn(), m_offset, byteLength);
        m_sink.EmitError(DiagnosticPhase::eLex, id, span, message);
    }

    void ConsumeCarriageReturn()
    {
        if (m_offset + 1u < m_text.size() && m_text[m_offset + 1u] == '\n')
        {
            m_offset += 2u;
        }
        else
        {
            EmitByteError("ZRL1004", "Standalone carriage return is not supported; use LF or CRLF", 1u);
            ++m_offset;
        }
        ++m_line;
        m_lineStartOffset = m_offset;
    }

    void ValidateAndAdvanceNonAsciiInText()
    {
        size_t   byteLen   = 1u;
        uint32_t codepoint = 0u;
        if (!DecodeUtf8Sequence(m_text, m_offset, byteLen, codepoint))
        {
            EmitByteError("ZRL1002", "Invalid UTF-8 byte sequence", 1u);
            ++m_offset;
        }
        else if (codepoint == 0xFEFFu)
        {
            EmitByteError("ZRL1001", "UTF-8 BOM is only permitted at byte offset 0", byteLen);
            m_offset += byteLen;
        }
        else
        {
            m_offset += byteLen;
        }
    }

    void ConsumeUnexpectedNonAscii()
    {
        size_t   byteLen   = 1u;
        uint32_t codepoint = 0u;
        if (!DecodeUtf8Sequence(m_text, m_offset, byteLen, codepoint))
        {
            EmitByteError("ZRL1002", "Invalid UTF-8 byte sequence", 1u);
            ++m_offset;
        }
        else if (codepoint == 0xFEFFu)
        {
            EmitByteError("ZRL1001", "UTF-8 BOM is only permitted at byte offset 0", byteLen);
            m_offset += byteLen;
        }
        else
        {
            EmitByteError("ZRL1006", "Unexpected non-ASCII character outside comment or string literal", byteLen);
            m_offset += byteLen;
        }
    }

    void ConsumeLineComment()
    {
        m_offset += 2u;
        while (!m_sink.ShouldStop() && m_offset < m_text.size())
        {
            const unsigned char ch = static_cast<unsigned char>(m_text[m_offset]);
            if (ch == '\n' || ch == '\r')
            {
                break;
            }
            if (ch == '\0')
            {
                EmitByteError("ZRL1003", "Embedded NUL byte is not allowed in source", 1u);
                ++m_offset;
            }
            else if (ch >= 0x80u)
            {
                ValidateAndAdvanceNonAsciiInText();
            }
            else
            {
                ++m_offset;
            }
        }
    }

    void ConsumeBlockComment()
    {
        const uint32_t startLine    = m_line;
        const uint32_t startColumn  = CurrentColumn();
        const size_t   startOffset  = m_offset;
        m_offset                   += 2u;

        bool closed                 = false;
        while (!closed && !m_sink.ShouldStop() && m_offset < m_text.size())
        {
            const unsigned char ch = static_cast<unsigned char>(m_text[m_offset]);
            if (ch == '*' && m_offset + 1u < m_text.size() && m_text[m_offset + 1u] == '/')
            {
                m_offset += 2u;
                closed    = true;
            }
            else if (ch == '\n')
            {
                ++m_offset;
                ++m_line;
                m_lineStartOffset = m_offset;
            }
            else if (ch == '\r')
            {
                ConsumeCarriageReturn();
            }
            else if (ch == '\0')
            {
                EmitByteError("ZRL1003", "Embedded NUL byte is not allowed in source", 1u);
                ++m_offset;
            }
            else if (ch >= 0x80u)
            {
                ValidateAndAdvanceNonAsciiInText();
            }
            else
            {
                ++m_offset;
            }
        }

        if (!closed && !m_sink.ShouldStop())
        {
            const SourceSpan openSpan = MakeSpan(startLine, startColumn, startOffset, 2u);
            m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1005", openSpan, "Unterminated block comment");
        }
    }

    Token LexIdentifierOrKeyword()
    {
        const uint32_t startLine   = m_line;
        const uint32_t startColumn = CurrentColumn();
        const size_t   startOffset = m_offset;

        ++m_offset;
        while (m_offset < m_text.size() && IsAsciiIdentContinue(static_cast<unsigned char>(m_text[m_offset])))
        {
            ++m_offset;
        }

        const size_t           length = m_offset - startOffset;
        const std::string_view slice(m_text.data() + startOffset, length);

        Token token;
        token.span = MakeSpan(startLine, startColumn, startOffset, length);
        if (length > m_limits.maxIdentifierBytes)
        {
            m_sink.EmitError(DiagnosticPhase::eLex, "ZRL0007", token.span, "Identifier exceeds configured maximum byte length");
            token.kind         = TokenKind::eIdentifier;
            token.literalValid = false;
            token.text.assign(slice.data(), m_limits.maxIdentifierBytes);
        }
        else
        {
            token.kind = LookupKeyword(slice);
            token.text = std::string(slice);
        }
        return token;
    }

    Token LexNumber()
    {
        const uint32_t startLine   = m_line;
        const uint32_t startColumn = CurrentColumn();
        const size_t   startOffset = m_offset;

        Token      token;
        const bool isHex = m_text[m_offset] == '0' && m_offset + 1u < m_text.size()
                        && (m_text[m_offset + 1u] == 'x' || m_text[m_offset + 1u] == 'X');

        if (isHex)
        {
            m_offset                 += 2u;
            const size_t digitsStart  = m_offset;
            while (m_offset < m_text.size() && IsAsciiIdentContinue(static_cast<unsigned char>(m_text[m_offset])))
            {
                ++m_offset;
            }
            const size_t           length = m_offset - startOffset;
            const std::string_view raw(m_text.data() + startOffset, length);
            const size_t           keepLen = (length > m_limits.maxIdentifierBytes) ? m_limits.maxIdentifierBytes : length;
            token.kind                     = TokenKind::eUIntLiteral;
            token.text.assign(raw.data(), keepLen);
            token.span        = MakeSpan(startLine, startColumn, startOffset, length);

            bool     validHex = m_offset > digitsStart;
            bool     overflow = false;
            uint64_t accum    = 0u;
            for (size_t i = digitsStart; validHex && i < m_offset; ++i)
            {
                const unsigned char ch = static_cast<unsigned char>(m_text[i]);
                if (!IsAsciiHexDigit(ch))
                {
                    validHex = false;
                }
                else if (!overflow)
                {
                    accum = (accum << 4u) | static_cast<uint64_t>(HexDigitValue(ch));
                    if (accum > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()))
                    {
                        overflow = true;
                    }
                }
            }

            if (!validHex)
            {
                token.literalValid = false;
                m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1007", token.span, "Malformed hexadecimal uint32 literal");
            }
            else if (overflow)
            {
                token.literalValid = false;
                m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1009", token.span,
                                 "Hexadecimal literal overflows 32-bit unsigned integer range");
            }
            else
            {
                token.uintValue = static_cast<uint32_t>(accum);
            }
        }
        else
        {
            while (m_offset < m_text.size() && IsAsciiDigit(static_cast<unsigned char>(m_text[m_offset])))
            {
                ++m_offset;
            }

            bool isFloat      = false;
            bool malformedNum = false;

            if (m_offset < m_text.size() && m_text[m_offset] == '.'
                && !(m_offset + 1u < m_text.size() && m_text[m_offset + 1u] == '.'))
            {
                isFloat = true;
                ++m_offset;
                const size_t fracStart = m_offset;
                while (m_offset < m_text.size() && IsAsciiDigit(static_cast<unsigned char>(m_text[m_offset])))
                {
                    ++m_offset;
                }
                if (m_offset == fracStart)
                {
                    malformedNum = true;
                }
            }

            if (m_offset < m_text.size() && (m_text[m_offset] == 'e' || m_text[m_offset] == 'E'))
            {
                isFloat = true;
                ++m_offset;
                if (m_offset < m_text.size() && (m_text[m_offset] == '+' || m_text[m_offset] == '-'))
                {
                    ++m_offset;
                }
                const size_t expStart = m_offset;
                while (m_offset < m_text.size() && IsAsciiDigit(static_cast<unsigned char>(m_text[m_offset])))
                {
                    ++m_offset;
                }
                if (m_offset == expStart)
                {
                    malformedNum = true;
                }
            }

            if (m_offset < m_text.size() && IsAsciiIdentContinue(static_cast<unsigned char>(m_text[m_offset])))
            {
                malformedNum = true;
                while (m_offset < m_text.size() && IsAsciiIdentContinue(static_cast<unsigned char>(m_text[m_offset])))
                {
                    ++m_offset;
                }
            }

            const size_t           length = m_offset - startOffset;
            const std::string_view raw(m_text.data() + startOffset, length);
            const size_t           keepLen = (length > m_limits.maxIdentifierBytes) ? m_limits.maxIdentifierBytes : length;
            token.kind                     = isFloat ? TokenKind::eFloatLiteral : TokenKind::eUIntLiteral;
            token.text.assign(raw.data(), keepLen);
            token.span = MakeSpan(startLine, startColumn, startOffset, length);

            if (malformedNum)
            {
                token.literalValid = false;
                m_sink.EmitError(DiagnosticPhase::eLex, isFloat ? "ZRL1008" : "ZRL1007", token.span,
                                 isFloat ? "Malformed floating-point literal" : "Malformed numeric literal");
            }
            else if (isFloat)
            {
                float                        parsedValue = 0.0f;
                const std::from_chars_result conv        = std::from_chars(raw.data(), raw.data() + raw.size(), parsedValue);
                bool                         hasNonZero  = false;
                for (const char c : raw)
                {
                    if (c == 'e' || c == 'E')
                    {
                        break;
                    }
                    if (c >= '1' && c <= '9')
                    {
                        hasNonZero = true;
                        break;
                    }
                }

                if (conv.ec == std::errc::result_out_of_range || !std::isfinite(parsedValue))
                {
                    token.literalValid = false;
                    m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1010", token.span,
                                     "Floating-point literal overflows finite 32-bit float range");
                }
                else if (conv.ec != std::errc{} || conv.ptr != raw.data() + raw.size())
                {
                    token.literalValid = false;
                    m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1008", token.span, "Malformed floating-point literal");
                }
                else if (hasNonZero && parsedValue == 0.0f)
                {
                    token.literalValid = false;
                    m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1010", token.span,
                                     "Floating-point literal underflows 32-bit float range to zero");
                }
                else
                {
                    token.floatValue = parsedValue;
                }
            }
            else
            {
                uint32_t                     parsedValue = 0u;
                const std::from_chars_result conv = std::from_chars(raw.data(), raw.data() + raw.size(), parsedValue, 10);
                if (conv.ec == std::errc::result_out_of_range)
                {
                    token.literalValid = false;
                    m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1009", token.span,
                                     "Decimal literal overflows 32-bit unsigned integer range");
                }
                else if (conv.ec != std::errc{} || conv.ptr != raw.data() + raw.size())
                {
                    token.literalValid = false;
                    m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1007", token.span, "Malformed uint32 literal");
                }
                else
                {
                    token.uintValue = parsedValue;
                }
            }
        }

        return token;
    }

    Token LexString()
    {
        const uint32_t startLine   = m_line;
        const uint32_t startColumn = CurrentColumn();
        const size_t   startOffset = m_offset;
        ++m_offset; // skip opening '"'

        Token token;
        token.kind = TokenKind::eStringLiteral;
        std::string decoded;
        bool        closed       = false;
        bool        lengthFailed = false;

        while (!closed && !m_sink.ShouldStop() && m_offset < m_text.size())
        {
            const unsigned char ch = static_cast<unsigned char>(m_text[m_offset]);
            if (ch == '"')
            {
                ++m_offset;
                closed = true;
            }
            else if (ch == '\n' || ch == '\r')
            {
                break;
            }
            else if (ch == '\0')
            {
                EmitByteError("ZRL1003", "Embedded NUL byte is not allowed in string literal", 1u);
                token.literalValid = false;
                ++m_offset;
            }
            else if (ch == '\\')
            {
                const uint32_t escCol    = CurrentColumn();
                const size_t   escOffset = m_offset;
                ++m_offset;
                if (m_offset >= m_text.size() || m_text[m_offset] == '\n' || m_text[m_offset] == '\r')
                {
                    token.literalValid = false;
                    break;
                }
                const char esc = m_text[m_offset];
                ++m_offset;
                char decodedChar = '\0';
                bool escValid    = true;
                if (esc == '"')
                {
                    decodedChar = '"';
                }
                else if (esc == '\\')
                {
                    decodedChar = '\\';
                }
                else if (esc == 'n')
                {
                    decodedChar = '\n';
                }
                else if (esc == 't')
                {
                    decodedChar = '\t';
                }
                else
                {
                    escValid                 = false;
                    token.literalValid       = false;
                    const SourceSpan escSpan = MakeSpan(m_line, escCol, escOffset, 2u);
                    m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1011", escSpan,
                                     "Invalid escape sequence in string literal; supported escapes are \\\", \\\\, \\n, \\t");
                }
                if (escValid && !lengthFailed)
                {
                    if (decoded.size() >= m_limits.maxIdentifierBytes)
                    {
                        lengthFailed       = true;
                        token.literalValid = false;
                    }
                    else
                    {
                        decoded.push_back(decodedChar);
                    }
                }
            }
            else if (ch >= 0x80u)
            {
                size_t   byteLen   = 1u;
                uint32_t codepoint = 0u;
                if (!DecodeUtf8Sequence(m_text, m_offset, byteLen, codepoint))
                {
                    EmitByteError("ZRL1002", "Invalid UTF-8 byte sequence in string literal", 1u);
                    token.literalValid = false;
                    ++m_offset;
                }
                else if (codepoint == 0xFEFFu)
                {
                    EmitByteError("ZRL1001", "UTF-8 BOM is only permitted at byte offset 0", byteLen);
                    token.literalValid  = false;
                    m_offset           += byteLen;
                }
                else
                {
                    if (!lengthFailed)
                    {
                        if (decoded.size() + byteLen > m_limits.maxIdentifierBytes)
                        {
                            lengthFailed       = true;
                            token.literalValid = false;
                        }
                        else
                        {
                            decoded.append(m_text.data() + m_offset, byteLen);
                        }
                    }
                    m_offset += byteLen;
                }
            }
            else
            {
                if (!lengthFailed)
                {
                    if (decoded.size() >= m_limits.maxIdentifierBytes)
                    {
                        lengthFailed       = true;
                        token.literalValid = false;
                    }
                    else
                    {
                        decoded.push_back(static_cast<char>(ch));
                    }
                }
                ++m_offset;
            }
        }

        token.span = MakeSpan(startLine, startColumn, startOffset, m_offset - startOffset);
        token.text = std::move(decoded);

        if (!closed && !m_sink.ShouldStop())
        {
            token.literalValid = false;
            m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1012", token.span, "Unterminated string literal");
        }
        else if (lengthFailed && !m_sink.ShouldStop())
        {
            m_sink.EmitError(DiagnosticPhase::eLex, "ZRL0007", token.span,
                             "String literal exceeds configured maximum byte length");
        }

        return token;
    }

    bool LexPunctuation(Token& outToken)
    {
        const uint32_t startLine   = m_line;
        const uint32_t startColumn = CurrentColumn();
        const size_t   startOffset = m_offset;
        const char     ch          = m_text[m_offset];
        const char     next        = (m_offset + 1u < m_text.size()) ? m_text[m_offset + 1u] : '\0';

        bool      recognized       = true;
        size_t    advance          = 1u;
        TokenKind kind             = TokenKind::eInvalid;

        switch (ch)
        {
            case '{': kind = TokenKind::eLBrace; break;
            case '}': kind = TokenKind::eRBrace; break;
            case '(': kind = TokenKind::eLParen; break;
            case ')': kind = TokenKind::eRParen; break;
            case '[': kind = TokenKind::eLBracket; break;
            case ']': kind = TokenKind::eRBracket; break;
            case '<': kind = TokenKind::eLAngle; break;
            case '>': kind = TokenKind::eRAngle; break;
            case ';': kind = TokenKind::eSemicolon; break;
            case ',': kind = TokenKind::eComma; break;
            case '=': kind = TokenKind::eEquals; break;
            case '+': kind = TokenKind::ePlus; break;
            case '*': kind = TokenKind::eStar; break;
            case '/': kind = TokenKind::eSlash; break;
            case ':':
                if (next == ':')
                {
                    kind    = TokenKind::eColonColon;
                    advance = 2u;
                }
                else
                {
                    kind = TokenKind::eColon;
                }
                break;
            case '.':
                if (next == '.')
                {
                    kind    = TokenKind::eDotDot;
                    advance = 2u;
                }
                else
                {
                    kind = TokenKind::eDot;
                }
                break;
            case '-':
                if (next == '>')
                {
                    kind    = TokenKind::eArrow;
                    advance = 2u;
                }
                else
                {
                    kind = TokenKind::eMinus;
                }
                break;
            default: recognized = false; break;
        }

        if (recognized)
        {
            outToken.kind = kind;
            outToken.text.assign(m_text.data() + startOffset, advance);
            outToken.span  = MakeSpan(startLine, startColumn, startOffset, advance);
            m_offset      += advance;
        }
        else
        {
            const SourceSpan badSpan = MakeSpan(startLine, startColumn, startOffset, 1u);
            std::string      message = "Unexpected character '";
            if (static_cast<unsigned char>(ch) >= 0x20u && static_cast<unsigned char>(ch) <= 0x7Eu)
            {
                message.push_back(ch);
            }
            else
            {
                message.append("0x");
                static constexpr char kHex[] = "0123456789ABCDEF";
                const uint8_t         byte   = static_cast<uint8_t>(ch);
                message.push_back(kHex[(byte >> 4u) & 0x0Fu]);
                message.push_back(kHex[byte & 0x0Fu]);
            }
            message.push_back('\'');
            m_sink.EmitError(DiagnosticPhase::eLex, "ZRL1006", badSpan, message);
            ++m_offset;
        }

        return recognized;
    }

    std::string          m_filePath;
    std::string_view     m_text;
    const CompileLimits& m_limits;
    DiagnosticSink&      m_sink;
    size_t               m_offset{0u};
    uint32_t             m_line{1u};
    size_t               m_lineStartOffset{0u};
};
} // namespace

std::string_view TokenKindName(TokenKind kind)
{
    std::string_view name = "token";
    switch (kind)
    {
        case TokenKind::eEof: name = "end of file"; break;
        case TokenKind::eInvalid: name = "invalid token"; break;
        case TokenKind::eIdentifier: name = "identifier"; break;
        case TokenKind::eUIntLiteral: name = "uint32 literal"; break;
        case TokenKind::eFloatLiteral: name = "float literal"; break;
        case TokenKind::eStringLiteral: name = "string literal"; break;
        case TokenKind::eKwImport: name = "'import'"; break;
        case TokenKind::eKwAs: name = "'as'"; break;
        case TokenKind::eKwPipeline: name = "'pipeline'"; break;
        case TokenKind::eKwFeature: name = "'feature'"; break;
        case TokenKind::eKwInput: name = "'input'"; break;
        case TokenKind::eKwOutput: name = "'output'"; break;
        case TokenKind::eKwSetting: name = "'setting'"; break;
        case TokenKind::eKwRange: name = "'range'"; break;
        case TokenKind::eKwExpose: name = "'expose'"; break;
        case TokenKind::eKwRequires: name = "'requires'"; break;
        case TokenKind::eKwAllowCulling: name = "'allow_culling'"; break;
        case TokenKind::eKwStep: name = "'step'"; break;
        case TokenKind::eKwWhen: name = "'when'"; break;
        case TokenKind::eKwDisabled: name = "'disabled'"; break;
        case TokenKind::eKwBypass: name = "'bypass'"; break;
        case TokenKind::eKwResult: name = "'result'"; break;
        case TokenKind::eKwTransient: name = "'transient'"; break;
        case TokenKind::eKwHistory: name = "'history'"; break;
        case TokenKind::eKwVersion: name = "'version'"; break;
        case TokenKind::eKwNext: name = "'next'"; break;
        case TokenKind::eKwPass: name = "'pass'"; break;
        case TokenKind::eKwCompute: name = "'compute'"; break;
        case TokenKind::eKwTransfer: name = "'transfer'"; break;
        case TokenKind::eKwRaster: name = "'raster'"; break;
        case TokenKind::eKwProgram: name = "'program'"; break;
        case TokenKind::eKwBind: name = "'bind'"; break;
        case TokenKind::eKwDispatch: name = "'dispatch'"; break;
        case TokenKind::eKwWorkgroup: name = "'workgroup'"; break;
        case TokenKind::eKwCopyBuffer: name = "'copy_buffer'"; break;
        case TokenKind::eKwCopyTexture: name = "'copy_texture'"; break;
        case TokenKind::eKwColorAttachment: name = "'color_attachment'"; break;
        case TokenKind::eKwViewport: name = "'viewport'"; break;
        case TokenKind::eKwDrawFullscreen: name = "'draw_fullscreen'"; break;
        case TokenKind::eKwNeverCull: name = "'never_cull'"; break;
        case TokenKind::eKwFullWrite: name = "'full_write'"; break;
        case TokenKind::eKwTrue: name = "'true'"; break;
        case TokenKind::eKwFalse: name = "'false'"; break;
        case TokenKind::eLBrace: name = "'{'"; break;
        case TokenKind::eRBrace: name = "'}'"; break;
        case TokenKind::eLParen: name = "'('"; break;
        case TokenKind::eRParen: name = "')'"; break;
        case TokenKind::eLBracket: name = "'['"; break;
        case TokenKind::eRBracket: name = "']'"; break;
        case TokenKind::eLAngle: name = "'<'"; break;
        case TokenKind::eRAngle: name = "'>'"; break;
        case TokenKind::eSemicolon: name = "';'"; break;
        case TokenKind::eComma: name = "','"; break;
        case TokenKind::eEquals: name = "'='"; break;
        case TokenKind::eColon: name = "':'"; break;
        case TokenKind::eColonColon: name = "'::'"; break;
        case TokenKind::eDot: name = "'.'"; break;
        case TokenKind::eDotDot: name = "'..'"; break;
        case TokenKind::eArrow: name = "'->'"; break;
        case TokenKind::ePlus: name = "'+'"; break;
        case TokenKind::eMinus: name = "'-'"; break;
        case TokenKind::eStar: name = "'*'"; break;
        case TokenKind::eSlash: name = "'/'"; break;
    }
    return name;
}

HeapVector<Token> LexSource(std::string_view     filePath,
                            std::string_view     sourceText,
                            const CompileLimits& limits,
                            DiagnosticSink&      sink)
{
    LexerState lexer(filePath, sourceText, limits, sink);
    return lexer.Run();
}
} // namespace zen::zrl::detail
