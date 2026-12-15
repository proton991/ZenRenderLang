#include "Parser.h"
#include <utility>

namespace zen::zrl::detail
{
namespace
{
bool IsReservedKeyword(TokenKind kind)
{
    return kind >= TokenKind::eKwImport && kind <= TokenKind::eKwFalse;
}

bool IsValidScalarTypeName(std::string_view name)
{
    return name == "bool" || name == "uint32" || name == "float" || name == "name";
}

SourceSpan MergeSpans(const SourceSpan& start, const SourceSpan& end)
{
    SourceSpan merged = start;
    if (end.byteOffset >= start.byteOffset)
    {
        merged.byteLength = (end.byteOffset - start.byteOffset) + end.byteLength;
    }
    return merged;
}

class ParserState
{
public:
    ParserState(std::string_view       filePath,
                std::span<const Token> tokens,
                const CompileLimits&   limits,
                uint32_t&              totalSlotCount,
                DiagnosticSink&        sink) :
        m_filePath(filePath), m_tokens(tokens), m_limits(limits), m_totalSlotCount(totalSlotCount), m_sink(sink)
    {}

    AstModule Parse()
    {
        AstModule module;
        module.filePath       = m_filePath;

        bool seenTopLevelDecl = false;
        while (!AtEnd() && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
        {
            const size_t startPos = m_pos;
            const Token& tok      = Current();

            if (tok.kind == TokenKind::eKwImport)
            {
                if (seenTopLevelDecl)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2001", tok.span,
                                     "Import declarations must appear before pipeline and feature declarations");
                }
                AstImportDecl decl;
                if (ParseImportDecl(decl))
                {
                    module.imports.push_back(std::move(decl));
                }
            }
            else if (tok.kind == TokenKind::eKwPipeline)
            {
                seenTopLevelDecl = true;
                AstPipelineDecl decl;
                if (ParsePipelineDecl(decl))
                {
                    module.pipelines.push_back(std::move(decl));
                }
            }
            else if (tok.kind == TokenKind::eKwFeature)
            {
                seenTopLevelDecl = true;
                AstFeatureDecl decl;
                if (ParseFeatureDecl(decl))
                {
                    module.features.push_back(std::move(decl));
                }
            }
            else
            {
                std::string msg = "Unexpected ";
                msg.append(TokenKindName(tok.kind));
                msg.append(" at top level; expected 'import', 'pipeline', or 'feature'");
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2002", tok.span, msg);
                SynchronizeTopLevel();
            }

            if (m_pos == startPos && !AtEnd())
            {
                Advance();
            }
        }

        return module;
    }

private:
    const Token& Current() const
    {
        return Peek(0u);
    }

    const Token& Peek(size_t offset) const
    {
        const size_t index = (m_pos + offset < m_tokens.size()) ? (m_pos + offset) : (m_tokens.size() - 1u);
        return m_tokens[index];
    }

    bool AtEnd() const
    {
        return Current().kind == TokenKind::eEof;
    }

    const Token& Advance()
    {
        const Token& tok = Current();
        if (m_pos + 1u < m_tokens.size())
        {
            ++m_pos;
        }
        return tok;
    }

    bool Match(TokenKind kind)
    {
        bool matched = false;
        if (Current().kind == kind)
        {
            Advance();
            matched = true;
        }
        return matched;
    }

    bool ConsumeSlot(const SourceSpan& span)
    {
        bool ok = true;
        if (m_totalSlotCount >= m_limits.maxSlots)
        {
            if (!m_slotBudgetExceeded)
            {
                m_slotBudgetExceeded = true;
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0009", span,
                                 "Aggregate declaration and binding count exceeds configured slot limit");
            }
            ok = false;
        }
        else
        {
            ++m_totalSlotCount;
        }
        return ok;
    }

    bool EnterBlock(const SourceSpan& span, std::string_view contextPath)
    {
        bool ok = true;
        if (m_nestingDepth >= m_limits.maxNestingDepth)
        {
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0008", span, "Syntax nesting depth exceeds configured limit",
                             contextPath);
            ok = false;
        }
        else
        {
            ++m_nestingDepth;
        }
        return ok;
    }

    void LeaveBlock()
    {
        if (m_nestingDepth > 0u)
        {
            --m_nestingDepth;
        }
    }

    bool ExpectSemicolon(std::string_view contextDescription, std::string_view featurePath = {}, std::string_view pin = {})
    {
        bool ok = Match(TokenKind::eSemicolon);
        if (!ok)
        {
            std::string msg = "Expected ';' after ";
            msg.append(contextDescription);
            msg.append(", found ");
            msg.append(TokenKindName(Current().kind));
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, msg, featurePath, pin);
        }
        return ok;
    }

    bool ParseIdentifier(AstIdentifier& outIdent, std::string_view role, std::string_view featurePath = {})
    {
        bool         ok  = false;
        const Token& tok = Current();
        if (tok.kind == TokenKind::eIdentifier)
        {
            outIdent.name = tok.text;
            outIdent.span = tok.span;
            Advance();
            ok = true;
        }
        else if (IsReservedKeyword(tok.kind))
        {
            std::string msg = "Reserved keyword ";
            msg.append(TokenKindName(tok.kind));
            msg.append(" cannot be used as ");
            msg.append(role);
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2003", tok.span, msg, featurePath);
            outIdent.name = tok.text;
            outIdent.span = tok.span;
            Advance();
        }
        else
        {
            std::string msg = "Expected ";
            msg.append(role);
            msg.append(", found ");
            msg.append(TokenKindName(tok.kind));
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", tok.span, msg, featurePath);
        }
        return ok;
    }

    void SynchronizeTopLevel()
    {
        bool consumed = false;
        while (!AtEnd() && !m_sink.ShouldStop())
        {
            const TokenKind kind = Current().kind;
            if (consumed && (kind == TokenKind::eKwImport || kind == TokenKind::eKwPipeline || kind == TokenKind::eKwFeature))
            {
                break;
            }
            if (kind == TokenKind::eLBrace)
            {
                SkipBalancedBracesIterative();
                consumed = true;
            }
            else
            {
                Advance();
                consumed = true;
            }
        }
    }

    void SynchronizeStatementInBlock()
    {
        bool consumed = false;
        while (!AtEnd() && !m_sink.ShouldStop())
        {
            const TokenKind kind = Current().kind;
            if (kind == TokenKind::eRBrace)
            {
                break;
            }
            if (consumed
                && (kind == TokenKind::eKwInput || kind == TokenKind::eKwOutput || kind == TokenKind::eKwSetting
                    || kind == TokenKind::eKwRequires || kind == TokenKind::eKwAllowCulling || kind == TokenKind::eKwStep
                    || kind == TokenKind::eKwResult || kind == TokenKind::eKwBypass || kind == TokenKind::eKwPipeline
                    || kind == TokenKind::eKwFeature || kind == TokenKind::eKwImport))
            {
                break;
            }
            if (kind == TokenKind::eSemicolon)
            {
                Advance();
                break;
            }
            if (kind == TokenKind::eLBrace)
            {
                SkipBalancedBracesIterative();
                consumed = true;
                break;
            }
            Advance();
            consumed = true;
        }
    }

    // Strictly iterative brace skipping to prevent C++ stack overflow on malicious inputs.
    void SkipBalancedBracesIterative()
    {
        if (Current().kind == TokenKind::eLBrace)
        {
            uint32_t relativeDepth = 0u;
            bool     limitReported = false;
            while (!AtEnd() && !m_sink.ShouldStop())
            {
                const Token& tok = Current();
                if (tok.kind == TokenKind::eLBrace)
                {
                    ++relativeDepth;
                    if (!limitReported && (m_nestingDepth + relativeDepth) > m_limits.maxNestingDepth)
                    {
                        limitReported = true;
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0008", tok.span,
                                         "Syntax nesting depth exceeds configured limit");
                    }
                    Advance();
                }
                else if (tok.kind == TokenKind::eRBrace)
                {
                    Advance();
                    if (relativeDepth > 0u)
                    {
                        --relativeDepth;
                    }
                    if (relativeDepth == 0u)
                    {
                        break;
                    }
                }
                else
                {
                    Advance();
                }
            }
        }
    }

    void SkipPassBodyItemIterative(std::string_view featurePath)
    {
        uint32_t relativeBraceDepth = 0u;
        uint32_t relativeParenDepth = 0u;
        bool     limitReported      = false;
        bool     done               = false;

        while (!done && !AtEnd() && !m_sink.ShouldStop())
        {
            const Token& tok = Current();
            if (tok.kind == TokenKind::eLBrace)
            {
                ++relativeBraceDepth;
                if (!limitReported && (m_nestingDepth + relativeBraceDepth + relativeParenDepth) > m_limits.maxNestingDepth)
                {
                    limitReported = true;
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0008", tok.span,
                                     "Syntax nesting depth exceeds configured limit", featurePath);
                }
                Advance();
            }
            else if (tok.kind == TokenKind::eRBrace)
            {
                if (relativeBraceDepth == 0u)
                {
                    done = true;
                }
                else
                {
                    --relativeBraceDepth;
                    Advance();
                    if (relativeBraceDepth == 0u && relativeParenDepth == 0u)
                    {
                        Match(TokenKind::eSemicolon);
                        done = true;
                    }
                }
            }
            else if (tok.kind == TokenKind::eLParen)
            {
                ++relativeParenDepth;
                if (!limitReported && (m_nestingDepth + relativeBraceDepth + relativeParenDepth) > m_limits.maxNestingDepth)
                {
                    limitReported = true;
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0008", tok.span,
                                     "Syntax nesting depth exceeds configured limit", featurePath);
                }
                Advance();
            }
            else if (tok.kind == TokenKind::eRParen)
            {
                if (relativeParenDepth > 0u)
                {
                    --relativeParenDepth;
                }
                Advance();
            }
            else if (tok.kind == TokenKind::eSemicolon && relativeBraceDepth == 0u && relativeParenDepth == 0u)
            {
                Advance();
                done = true;
            }
            else
            {
                Advance();
            }
        }
    }

    bool ParseImportDecl(AstImportDecl& outDecl)
    {
        bool         ok        = false;
        const Token& importTok = Advance(); // consume 'import'
        outDecl.span           = importTok.span;

        if (ConsumeSlot(importTok.span))
        {
            if (Current().kind == TokenKind::eStringLiteral)
            {
                const Token& strTok = Advance();
                outDecl.path.value  = strTok.text;
                outDecl.path.valid  = strTok.literalValid;
                outDecl.path.span   = strTok.span;

                bool aliasOk        = true;
                if (Match(TokenKind::eKwAs))
                {
                    outDecl.hasAlias = true;
                    aliasOk          = ParseIdentifier(outDecl.alias, "import alias");
                }

                const SourceSpan endSpan = Current().span;
                ExpectSemicolon("import declaration");
                outDecl.span = MergeSpans(importTok.span, endSpan);
                ok           = aliasOk;
            }
            else
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                 "Expected string literal path after 'import'");
                SynchronizeStatementInBlock();
            }
        }
        return ok;
    }

    bool ParsePortType(AstPortType& outType, std::string_view featurePath)
    {
        bool         ok  = false;
        const Token& tok = Current();
        if (tok.kind == TokenKind::eIdentifier)
        {
            outType.baseType = tok.text;
            outType.span     = tok.span;
            Advance();
            ok = true;

            if (Match(TokenKind::eLAngle))
            {
                if (outType.baseType != "texture")
                {
                    std::string msg = "Format parameter '<...>' is only valid on 'texture' port types, not '";
                    msg.append(outType.baseType);
                    msg.push_back('\'');
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2007", tok.span, msg, featurePath);
                }

                AstIdentifier fmtIdent;
                if (ParseIdentifier(fmtIdent, "texture format name", featurePath))
                {
                    outType.hasFormatParam = true;
                    outType.formatParam    = std::move(fmtIdent.name);
                    outType.formatSpan     = fmtIdent.span;
                }
                else
                {
                    ok = false;
                }

                if (Current().kind == TokenKind::eRAngle)
                {
                    outType.span = MergeSpans(outType.span, Current().span);
                    Advance();
                }
                else
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected '>' after texture format parameter", featurePath);
                    ok = false;
                }
            }
        }
        else if (IsReservedKeyword(tok.kind))
        {
            std::string msg = "Reserved keyword ";
            msg.append(TokenKindName(tok.kind));
            msg.append(" is not a valid port type");
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2003", tok.span, msg, featurePath);
            Advance();
        }
        else
        {
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", tok.span, "Expected port type name", featurePath);
        }
        return ok;
    }

    bool ParsePortDecl(AstPortDecl& outPort, std::string_view roleLabel, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'input' or 'output'
        outPort.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool nameOk = ParseIdentifier(outPort.name, roleLabel, featurePath);
            if (Match(TokenKind::eColon))
            {
                const bool       typeOk  = ParsePortType(outPort.type, featurePath);
                const SourceSpan endSpan = Current().span;
                ExpectSemicolon(roleLabel, featurePath, outPort.name.name);
                outPort.span = MergeSpans(startTok.span, endSpan);
                ok           = nameOk && typeOk;
            }
            else
            {
                std::string msg = "Expected ':' after ";
                msg.append(roleLabel);
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, msg, featurePath, outPort.name.name);
                SynchronizeStatementInBlock();
            }
        }
        return ok;
    }

    bool ParseLiteral(AstLiteral& outLit, std::string_view featurePath, std::string_view pin)
    {
        bool         ok  = false;
        const Token& tok = Current();

        if (tok.kind == TokenKind::eKwTrue || tok.kind == TokenKind::eKwFalse)
        {
            outLit.kind      = AstLiteralKind::eBool;
            outLit.boolValue = (tok.kind == TokenKind::eKwTrue);
            outLit.span      = tok.span;
            Advance();
            ok = true;
        }
        else if (tok.kind == TokenKind::eStringLiteral)
        {
            outLit.kind        = AstLiteralKind::eString;
            outLit.stringValue = tok.text;
            outLit.valid       = tok.literalValid;
            outLit.span        = tok.span;
            Advance();
            ok = true;
        }
        else if (tok.kind == TokenKind::eUIntLiteral)
        {
            outLit.kind      = AstLiteralKind::eUInt32;
            outLit.uintValue = tok.uintValue;
            outLit.valid     = tok.literalValid;
            outLit.span      = tok.span;
            Advance();
            ok = true;
        }
        else if (tok.kind == TokenKind::eFloatLiteral)
        {
            outLit.kind       = AstLiteralKind::eFloat;
            outLit.floatValue = tok.floatValue;
            outLit.valid      = tok.literalValid;
            outLit.span       = tok.span;
            Advance();
            ok = true;
        }
        else if (tok.kind == TokenKind::eMinus)
        {
            const Token& minusTok = Advance();
            const Token& numTok   = Current();
            if (numTok.kind == TokenKind::eFloatLiteral)
            {
                outLit.kind       = AstLiteralKind::eFloat;
                outLit.floatValue = -numTok.floatValue;
                outLit.isNegative = true;
                outLit.valid      = numTok.literalValid;
                outLit.span       = MergeSpans(minusTok.span, numTok.span);
                Advance();
                ok = true;
            }
            else if (numTok.kind == TokenKind::eUIntLiteral)
            {
                outLit.kind       = AstLiteralKind::eUInt32;
                outLit.uintValue  = numTok.uintValue;
                outLit.isNegative = true;
                outLit.valid      = numTok.literalValid;
                outLit.span       = MergeSpans(minusTok.span, numTok.span);
                Advance();
                ok = true;
            }
            else
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2006", numTok.span, "Expected numeric literal after '-'",
                                 featurePath, pin);
            }
        }
        else
        {
            std::string msg = "Expected literal value, found ";
            msg.append(TokenKindName(tok.kind));
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2006", tok.span, msg, featurePath, pin);
        }

        return ok;
    }

    bool ParseSettingDecl(AstSettingDecl& outDecl, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'setting'
        outDecl.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool nameOk = ParseIdentifier(outDecl.name, "setting name", featurePath);
            if (!Match(TokenKind::eColon))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected ':' after setting name",
                                 featurePath, outDecl.name.name);
                SynchronizeStatementInBlock();
            }
            else
            {
                AstIdentifier typeIdent;
                const bool    typeIdentOk = ParseIdentifier(typeIdent, "setting scalar type", featurePath);
                bool          scalarOk    = false;
                if (typeIdentOk)
                {
                    outDecl.scalarType     = typeIdent.name;
                    outDecl.scalarTypeSpan = typeIdent.span;
                    if (IsValidScalarTypeName(outDecl.scalarType))
                    {
                        scalarOk = true;
                    }
                    else
                    {
                        std::string msg = "Invalid setting scalar type '";
                        msg.append(outDecl.scalarType);
                        msg.append("'; expected 'bool', 'uint32', 'float', or 'name'");
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2007", typeIdent.span, msg, featurePath,
                                         outDecl.name.name);
                    }
                }

                if (!Match(TokenKind::eEquals))
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected '=' and default literal in setting declaration", featurePath, outDecl.name.name);
                    SynchronizeStatementInBlock();
                }
                else
                {
                    const bool defaultOk = ParseLiteral(outDecl.defaultValue, featurePath, outDecl.name.name);
                    bool       rangeOk   = true;

                    if (Current().kind == TokenKind::eKwRange)
                    {
                        const Token& rangeTok = Advance();
                        outDecl.range.present = true;
                        outDecl.range.span    = rangeTok.span;
                        const bool minOk      = ParseLiteral(outDecl.range.minValue, featurePath, outDecl.name.name);
                        if (!Match(TokenKind::eDotDot))
                        {
                            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                             "Expected '..' between range bounds", featurePath, outDecl.name.name);
                            rangeOk = false;
                        }
                        else
                        {
                            const bool maxOk   = ParseLiteral(outDecl.range.maxValue, featurePath, outDecl.name.name);
                            outDecl.range.span = MergeSpans(rangeTok.span, outDecl.range.maxValue.span);
                            rangeOk            = minOk && maxOk;
                        }
                    }

                    const SourceSpan endSpan = Current().span;
                    if (!ExpectSemicolon("setting declaration", featurePath, outDecl.name.name))
                    {
                        SynchronizeStatementInBlock();
                    }
                    outDecl.span = MergeSpans(startTok.span, endSpan);
                    ok           = nameOk && scalarOk && defaultOk && rangeOk;
                }
            }
        }
        return ok;
    }

    bool ParseRequiresDecl(AstRequiresDecl& outDecl, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'requires'
        outDecl.span          = startTok.span;

        bool parsedAny        = false;
        bool failed           = false;
        while (!failed && !AtEnd() && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
        {
            if (!ConsumeSlot(Current().span))
            {
                failed = true;
            }
            else
            {
                AstIdentifier cap;
                if (ParseIdentifier(cap, "capability name", featurePath))
                {
                    outDecl.capabilities.push_back(std::move(cap));
                    parsedAny = true;
                }
                else
                {
                    failed = true;
                }

                if (!failed && !Match(TokenKind::eComma))
                {
                    break;
                }
            }
        }

        const SourceSpan endSpan = Current().span;
        if (!ExpectSemicolon("requires declaration", featurePath))
        {
            SynchronizeStatementInBlock();
        }
        outDecl.span = MergeSpans(startTok.span, endSpan);
        ok           = parsedAny && !failed;
        return ok;
    }

    bool ParseSourceExpr(AstSourceExpr& outExpr, std::string_view featurePath, std::string_view pin)
    {
        bool ok = ParseIdentifier(outExpr.first, "source identifier", featurePath);
        if (ok)
        {
            outExpr.span = outExpr.first.span;
            if (Match(TokenKind::eDot))
            {
                outExpr.hasSecond = true;
                ok                = ParseIdentifier(outExpr.second, "output pin name", featurePath);
                if (ok)
                {
                    outExpr.span = MergeSpans(outExpr.first.span, outExpr.second.span);
                }
            }
        }
        else
        {
            static_cast<void>(pin);
        }
        return ok;
    }

    bool ParseQualifiedName(AstQualifiedName& outName, std::string_view featurePath)
    {
        bool          ok = false;
        AstIdentifier first;
        if (ParseIdentifier(first, "feature type name", featurePath))
        {
            if (Match(TokenKind::eColonColon))
            {
                AstIdentifier second;
                if (ParseIdentifier(second, "qualified feature name", featurePath))
                {
                    outName.qualifier     = std::move(first.name);
                    outName.qualifierSpan = first.span;
                    outName.name          = std::move(second.name);
                    outName.nameSpan      = second.span;
                    outName.span          = MergeSpans(first.span, second.span);
                    ok                    = true;
                }
            }
            else
            {
                outName.name     = std::move(first.name);
                outName.nameSpan = first.span;
                outName.span     = first.span;
                ok               = true;
            }
        }
        return ok;
    }

    bool ParsePinBinding(AstPinBinding& outBinding, std::string_view featurePath)
    {
        bool ok = false;
        if (ConsumeSlot(Current().span))
        {
            const bool pinOk = ParseIdentifier(outBinding.pin, "pin name", featurePath);
            if (!Match(TokenKind::eEquals))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '=' after pin name", featurePath,
                                 outBinding.pin.name);
                SynchronizeStatementInBlock();
            }
            else
            {
                const bool       srcOk   = ParseSourceExpr(outBinding.source, featurePath, outBinding.pin.name);
                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("pin binding", featurePath, outBinding.pin.name))
                {
                    SynchronizeStatementInBlock();
                }
                outBinding.span = MergeSpans(outBinding.pin.span, endSpan);
                ok              = pinOk && srcOk;
            }
        }
        return ok;
    }

    bool ParseSettingAssign(AstSettingAssign& outAssign, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'setting'
        outAssign.span        = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool nameOk = ParseIdentifier(outAssign.name, "setting name", featurePath);
            if (!Match(TokenKind::eEquals))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '=' in step setting assignment",
                                 featurePath, outAssign.name.name);
                SynchronizeStatementInBlock();
            }
            else
            {
                bool rhsOk = false;
                if (Match(TokenKind::eKwExpose))
                {
                    outAssign.isExposed = true;
                    rhsOk               = ParseIdentifier(outAssign.exposedName, "exposed setting name", featurePath);
                }
                else
                {
                    rhsOk = ParseLiteral(outAssign.value, featurePath, outAssign.name.name);
                }

                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("setting assignment", featurePath, outAssign.name.name))
                {
                    SynchronizeStatementInBlock();
                }
                outAssign.span = MergeSpans(startTok.span, endSpan);
                ok             = nameOk && rhsOk;
            }
        }
        return ok;
    }

    bool ParseBypassBlock(AstBypassBlock& outBypass, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'bypass'
        outBypass.span        = startTok.span;

        if (Current().kind != TokenKind::eLBrace)
        {
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '{' to begin bypass block",
                             featurePath);
            SynchronizeStatementInBlock();
        }
        else if (!EnterBlock(Current().span, featurePath))
        {
            SkipBalancedBracesIterative();
        }
        else
        {
            Advance(); // consume '{'
            while (!AtEnd() && Current().kind != TokenKind::eRBrace && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
            {
                const size_t  beforePos = m_pos;
                AstPinBinding binding;
                if (ParsePinBinding(binding, featurePath))
                {
                    outBypass.bindings.push_back(std::move(binding));
                }
                if (m_pos == beforePos && !AtEnd() && Current().kind != TokenKind::eRBrace)
                {
                    Advance();
                }
            }

            if (Current().kind == TokenKind::eRBrace)
            {
                outBypass.span = MergeSpans(startTok.span, Current().span);
                Advance();
                ok = true;
            }
            else if (!m_sink.ShouldStop())
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '}' to close bypass block",
                                 featurePath);
            }
            LeaveBlock();
        }
        return ok;
    }

    bool ParseStepDecl(AstStepDecl& outStep, std::string_view parentScope)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'step'
        outStep.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool  nameOk = ParseIdentifier(outStep.name, "step name", parentScope);
            std::string stepPath;
            if (!parentScope.empty())
            {
                stepPath.assign(parentScope);
                stepPath.push_back('/');
            }
            stepPath.append(outStep.name.name);

            if (!Match(TokenKind::eColon))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected ':' after step name", stepPath);
                SynchronizeStatementInBlock();
            }
            else
            {
                const bool typeOk = ParseQualifiedName(outStep.featureType, stepPath);

                bool gateOk       = true;
                if (Current().kind == TokenKind::eKwWhen)
                {
                    const Token& whenTok = Advance();
                    outStep.gateKind     = AstStepGateKind::eWhen;
                    outStep.gateSpan     = whenTok.span;
                    gateOk               = ParseIdentifier(outStep.gateInput, "gate boolean input name", stepPath);
                    if (gateOk)
                    {
                        outStep.gateSpan = MergeSpans(whenTok.span, outStep.gateInput.span);
                    }
                }
                else if (Current().kind == TokenKind::eKwDisabled)
                {
                    const Token& disTok = Advance();
                    outStep.gateKind    = AstStepGateKind::eDisabled;
                    outStep.gateSpan    = disTok.span;
                }

                if (Current().kind != TokenKind::eLBrace)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '{' to begin step body",
                                     stepPath);
                    SynchronizeStatementInBlock();
                }
                else if (!EnterBlock(Current().span, stepPath))
                {
                    SkipBalancedBracesIterative();
                }
                else
                {
                    Advance(); // consume '{'
                    while (!AtEnd() && Current().kind != TokenKind::eRBrace && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
                    {
                        const size_t beforePos = m_pos;
                        const Token& tok       = Current();
                        if (tok.kind == TokenKind::eKwSetting)
                        {
                            AstSettingAssign assign;
                            if (ParseSettingAssign(assign, stepPath))
                            {
                                outStep.settingAssigns.push_back(std::move(assign));
                            }
                        }
                        else if (tok.kind == TokenKind::eKwBypass)
                        {
                            AstBypassBlock bypass;
                            if (ParseBypassBlock(bypass, stepPath))
                            {
                                outStep.bypassBlocks.push_back(std::move(bypass));
                            }
                        }
                        else if (tok.kind == TokenKind::eIdentifier || IsReservedKeyword(tok.kind))
                        {
                            AstPinBinding binding;
                            if (ParsePinBinding(binding, stepPath))
                            {
                                outStep.pinBindings.push_back(std::move(binding));
                            }
                        }
                        else
                        {
                            std::string msg = "Unexpected ";
                            msg.append(TokenKindName(tok.kind));
                            msg.append(" inside step body; expected pin binding, 'setting', or 'bypass'");
                            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2002", tok.span, msg, stepPath);
                            SynchronizeStatementInBlock();
                        }

                        if (m_pos == beforePos && !AtEnd() && Current().kind != TokenKind::eRBrace)
                        {
                            Advance();
                        }
                    }

                    if (Current().kind == TokenKind::eRBrace)
                    {
                        outStep.span = MergeSpans(startTok.span, Current().span);
                        Advance();
                        ok = nameOk && typeOk && gateOk;
                    }
                    else if (!m_sink.ShouldStop())
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '}' to close step body",
                                         stepPath);
                    }
                    LeaveBlock();
                }
            }
        }
        return ok;
    }

    bool ParsePipelineResult(AstPipelineResult& outResult, std::string_view pipelineName)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'result'
        outResult.span        = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool stepOk = ParseIdentifier(outResult.stepName, "result step name", pipelineName);
            if (!Match(TokenKind::eDot))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                 "Expected '.' between step and output pin in pipeline result", pipelineName);
                SynchronizeStatementInBlock();
            }
            else
            {
                const bool       pinOk   = ParseIdentifier(outResult.pinName, "result output pin name", pipelineName);
                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("pipeline result", pipelineName))
                {
                    SynchronizeStatementInBlock();
                }
                outResult.span = MergeSpans(startTok.span, endSpan);
                ok             = stepOk && pinOk;
            }
        }
        return ok;
    }

    bool ParseSubgraphResult(AstSubgraphResult& outResult, std::string_view featureName)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'result'
        outResult.span        = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool outOk = ParseIdentifier(outResult.outputName, "feature output name", featureName);
            if (!Match(TokenKind::eEquals))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '=' in feature result binding",
                                 featureName, outResult.outputName.name);
                SynchronizeStatementInBlock();
            }
            else
            {
                const bool       srcOk   = ParseSourceExpr(outResult.source, featureName, outResult.outputName.name);
                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("feature result", featureName, outResult.outputName.name))
                {
                    SynchronizeStatementInBlock();
                }
                outResult.span = MergeSpans(startTok.span, endSpan);
                ok             = outOk && srcOk;
            }
        }
        return ok;
    }

    bool ParsePipelineDecl(AstPipelineDecl& outPipeline)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'pipeline'
        outPipeline.span      = startTok.span;

        const bool nameOk     = ParseIdentifier(outPipeline.name, "pipeline name");
        if (Current().kind != TokenKind::eLBrace)
        {
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '{' to begin pipeline body",
                             outPipeline.name.name);
            SynchronizeTopLevel();
        }
        else if (!EnterBlock(Current().span, outPipeline.name.name))
        {
            SkipBalancedBracesIterative();
        }
        else
        {
            Advance(); // consume '{'
            while (!AtEnd() && Current().kind != TokenKind::eRBrace && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
            {
                const size_t beforePos = m_pos;
                const Token& tok       = Current();
                if (tok.kind == TokenKind::eKwInput)
                {
                    AstPortDecl port;
                    if (ParsePortDecl(port, "pipeline input", outPipeline.name.name))
                    {
                        outPipeline.inputs.push_back(std::move(port));
                    }
                }
                else if (tok.kind == TokenKind::eKwRequires)
                {
                    AstRequiresDecl req;
                    if (ParseRequiresDecl(req, outPipeline.name.name))
                    {
                        outPipeline.requiresDecls.push_back(std::move(req));
                    }
                }
                else if (tok.kind == TokenKind::eKwStep)
                {
                    AstStepDecl step;
                    if (ParseStepDecl(step, outPipeline.name.name))
                    {
                        outPipeline.steps.push_back(std::move(step));
                    }
                }
                else if (tok.kind == TokenKind::eKwResult)
                {
                    AstPipelineResult res;
                    if (ParsePipelineResult(res, outPipeline.name.name))
                    {
                        outPipeline.results.push_back(std::move(res));
                    }
                }
                else if (tok.kind == TokenKind::eKwOutput || tok.kind == TokenKind::eKwSetting
                         || tok.kind == TokenKind::eKwAllowCulling)
                {
                    std::string msg = "Declaration ";
                    msg.append(TokenKindName(tok.kind));
                    msg.append(" is only valid inside a 'feature', not a 'pipeline'");
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2008", tok.span, msg, outPipeline.name.name);
                    SynchronizeStatementInBlock();
                }
                else
                {
                    std::string msg = "Unexpected ";
                    msg.append(TokenKindName(tok.kind));
                    msg.append(" inside pipeline body; expected 'input', 'requires', 'step', or 'result'");
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2002", tok.span, msg, outPipeline.name.name);
                    SynchronizeStatementInBlock();
                }

                if (m_pos == beforePos && !AtEnd() && Current().kind != TokenKind::eRBrace)
                {
                    Advance();
                }
            }

            if (Current().kind == TokenKind::eRBrace)
            {
                outPipeline.span = MergeSpans(startTok.span, Current().span);
                Advance();
                ok = nameOk;
            }
            else if (!m_sink.ShouldStop())
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '}' to close pipeline body",
                                 outPipeline.name.name);
            }
            LeaveBlock();
        }
        return ok;
    }

    bool IsPassBodyStarter() const
    {
        const TokenKind k0     = Current().kind;
        bool            isPass = (k0 == TokenKind::eKwTransient || k0 == TokenKind::eKwHistory || k0 == TokenKind::eKwVersion
                                  || k0 == TokenKind::eKwPass || k0 == TokenKind::eKwImport);
        if (!isPass && k0 == TokenKind::eKwOutput && Peek(1u).kind == TokenKind::eIdentifier
            && Peek(2u).kind == TokenKind::eEquals)
        {
            isPass = true;
        }
        return isPass;
    }

    bool ParseFeatureDecl(AstFeatureDecl& outFeature)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'feature'
        outFeature.span       = startTok.span;

        const bool nameOk     = ParseIdentifier(outFeature.name, "feature name");
        if (Current().kind != TokenKind::eLBrace)
        {
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '{' to begin feature body",
                             outFeature.name.name);
            SynchronizeTopLevel();
        }
        else if (!EnterBlock(Current().span, outFeature.name.name))
        {
            SkipBalancedBracesIterative();
        }
        else
        {
            Advance(); // consume '{'
            bool seenBodyItem  = false;
            bool mixedReported = false;

            while (!AtEnd() && Current().kind != TokenKind::eRBrace && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
            {
                const size_t beforePos = m_pos;
                const Token& tok       = Current();

                if (IsPassBodyStarter())
                {
                    if (!outFeature.hasPassBody)
                    {
                        outFeature.hasPassBody = true;
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL5001", tok.span,
                                         "Pass-defined feature bodies are not implemented until M4", outFeature.name.name);
                    }
                    if (!mixedReported && (!outFeature.steps.empty() || !outFeature.results.empty()))
                    {
                        mixedReported = true;
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2012", tok.span,
                                         "Feature body cannot mix composition statements with pass-body declarations",
                                         outFeature.name.name);
                    }
                    seenBodyItem = true;
                    SkipPassBodyItemIterative(outFeature.name.name);
                }
                else if (tok.kind == TokenKind::eKwInput)
                {
                    if (seenBodyItem)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2005", tok.span,
                                         "Feature header declarations must precede feature body statements",
                                         outFeature.name.name);
                    }
                    AstPortDecl port;
                    if (ParsePortDecl(port, "feature input", outFeature.name.name))
                    {
                        outFeature.inputs.push_back(std::move(port));
                    }
                }
                else if (tok.kind == TokenKind::eKwOutput)
                {
                    if (seenBodyItem)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2005", tok.span,
                                         "Feature header declarations must precede feature body statements",
                                         outFeature.name.name);
                    }
                    AstPortDecl port;
                    if (ParsePortDecl(port, "feature output", outFeature.name.name))
                    {
                        outFeature.outputs.push_back(std::move(port));
                    }
                }
                else if (tok.kind == TokenKind::eKwSetting)
                {
                    if (seenBodyItem)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2005", tok.span,
                                         "Feature header declarations must precede feature body statements",
                                         outFeature.name.name);
                    }
                    AstSettingDecl setting;
                    if (ParseSettingDecl(setting, outFeature.name.name))
                    {
                        outFeature.settings.push_back(std::move(setting));
                    }
                }
                else if (tok.kind == TokenKind::eKwRequires)
                {
                    if (seenBodyItem)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2005", tok.span,
                                         "Feature header declarations must precede feature body statements",
                                         outFeature.name.name);
                    }
                    AstRequiresDecl req;
                    if (ParseRequiresDecl(req, outFeature.name.name))
                    {
                        outFeature.requiresDecls.push_back(std::move(req));
                    }
                }
                else if (tok.kind == TokenKind::eKwAllowCulling)
                {
                    if (seenBodyItem)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2005", tok.span,
                                         "Feature header declarations must precede feature body statements",
                                         outFeature.name.name);
                    }
                    const Token& cullTok = Advance();
                    if (outFeature.allowCulling)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", cullTok.span,
                                         "Duplicate 'allow_culling' declaration in feature", outFeature.name.name);
                    }
                    outFeature.allowCulling     = true;
                    outFeature.allowCullingSpan = cullTok.span;
                    if (!ExpectSemicolon("'allow_culling'", outFeature.name.name))
                    {
                        SynchronizeStatementInBlock();
                    }
                }
                else if (tok.kind == TokenKind::eKwStep)
                {
                    seenBodyItem = true;
                    if (outFeature.hasPassBody && !mixedReported)
                    {
                        mixedReported = true;
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2012", tok.span,
                                         "Feature body cannot mix composition statements with pass-body declarations",
                                         outFeature.name.name);
                    }
                    AstStepDecl step;
                    if (ParseStepDecl(step, outFeature.name.name))
                    {
                        outFeature.steps.push_back(std::move(step));
                    }
                }
                else if (tok.kind == TokenKind::eKwResult)
                {
                    seenBodyItem = true;
                    if (outFeature.hasPassBody && !mixedReported)
                    {
                        mixedReported = true;
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2012", tok.span,
                                         "Feature body cannot mix composition statements with pass-body declarations",
                                         outFeature.name.name);
                    }
                    AstSubgraphResult res;
                    if (ParseSubgraphResult(res, outFeature.name.name))
                    {
                        outFeature.results.push_back(std::move(res));
                    }
                }
                else
                {
                    std::string msg = "Unexpected ";
                    msg.append(TokenKindName(tok.kind));
                    msg.append(" inside feature body");
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2002", tok.span, msg, outFeature.name.name);
                    SynchronizeStatementInBlock();
                }

                if (m_pos == beforePos && !AtEnd() && Current().kind != TokenKind::eRBrace)
                {
                    Advance();
                }
            }

            if (Current().kind == TokenKind::eRBrace)
            {
                outFeature.span = MergeSpans(startTok.span, Current().span);
                Advance();
                ok = nameOk;
            }
            else if (!m_sink.ShouldStop())
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '}' to close feature body",
                                 outFeature.name.name);
            }
            LeaveBlock();
        }
        return ok;
    }

    std::string            m_filePath;
    std::span<const Token> m_tokens;
    const CompileLimits&   m_limits;
    uint32_t&              m_totalSlotCount;
    DiagnosticSink&        m_sink;
    size_t                 m_pos{0u};
    uint32_t               m_nestingDepth{0u};
    bool                   m_slotBudgetExceeded{false};
};
} // namespace

AstModule ParseModule(std::string_view       filePath,
                      std::span<const Token> tokens,
                      const CompileLimits&   limits,
                      uint32_t&              totalSlotCount,
                      DiagnosticSink&        sink)
{
    ParserState parser(filePath, tokens, limits, totalSlotCount, sink);
    return parser.Parse();
}
} // namespace zen::zrl::detail
