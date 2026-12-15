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
                    || kind == TokenKind::eKwFeature || kind == TokenKind::eKwImport || kind == TokenKind::eKwTransient
                    || kind == TokenKind::eKwHistory || kind == TokenKind::eKwVersion || kind == TokenKind::eKwPass
                    || kind == TokenKind::eKwProgram || kind == TokenKind::eKwBind || kind == TokenKind::eKwDispatch
                    || kind == TokenKind::eKwCopyBuffer || kind == TokenKind::eKwCopyTexture
                    || kind == TokenKind::eKwColorAttachment || kind == TokenKind::eKwViewport
                    || kind == TokenKind::eKwDrawFullscreen || kind == TokenKind::eKwNeverCull))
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

    bool MatchContextual(std::string_view expected)
    {
        bool matched = false;
        if (Current().kind == TokenKind::eIdentifier && Current().text == expected)
        {
            Advance();
            matched = true;
        }
        return matched;
    }

    bool ExpectContextual(std::string_view expected, std::string_view context, std::string_view featurePath)
    {
        bool ok = MatchContextual(expected);
        if (!ok)
        {
            std::string msg = "Expected '";
            msg.append(expected);
            msg.append("' in ");
            msg.append(context);
            msg.append(", found ");
            msg.append(TokenKindName(Current().kind));
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, msg, featurePath);
        }
        return ok;
    }

    bool ParseStringLiteral(AstStringLiteral& outStr, std::string_view role, std::string_view featurePath)
    {
        bool         ok  = false;
        const Token& tok = Current();
        if (tok.kind == TokenKind::eStringLiteral)
        {
            outStr.value = tok.text;
            outStr.valid = tok.literalValid;
            outStr.span  = tok.span;
            Advance();
            ok = true;
        }
        else
        {
            std::string msg = "Expected ";
            msg.append(role);
            msg.append(" string literal, found ");
            msg.append(TokenKindName(tok.kind));
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", tok.span, msg, featurePath);
        }
        return ok;
    }

    bool ParseResourceRef(AstResourceRef& outRef, std::string_view featurePath)
    {
        bool ok = ParseIdentifier(outRef.name, "resource name", featurePath);
        if (ok)
        {
            outRef.span = outRef.name.span;
            if (Match(TokenKind::eDot))
            {
                const Token& qualTok = Current();
                if (qualTok.kind == TokenKind::eIdentifier && qualTok.text == "prev")
                {
                    outRef.qualifier     = AstResourceQualifier::ePrev;
                    outRef.qualifierSpan = qualTok.span;
                    outRef.span          = MergeSpans(outRef.name.span, qualTok.span);
                    Advance();
                }
                else if (qualTok.kind == TokenKind::eKwNext)
                {
                    outRef.qualifier     = AstResourceQualifier::eNext;
                    outRef.qualifierSpan = qualTok.span;
                    outRef.span          = MergeSpans(outRef.name.span, qualTok.span);
                    Advance();
                }
                else
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", qualTok.span,
                                     "Expected 'prev' or 'next' after '.' in resource reference", featurePath,
                                     outRef.name.name);
                    ok = false;
                }
            }
        }
        return ok;
    }

    bool ParseFormatExpr(AstFormatExpr& outFormat, std::string_view featurePath)
    {
        bool          ok = false;
        AstIdentifier first;
        if (ParseIdentifier(first, "texture format or resource name", featurePath))
        {
            outFormat.span = first.span;
            if (Match(TokenKind::eDot))
            {
                outFormat.isResourceFormat      = true;
                outFormat.resourceRef.name      = first;
                outFormat.resourceRef.span      = first.span;
                outFormat.resourceRef.qualifier = AstResourceQualifier::eNone;

                if (Current().kind == TokenKind::eIdentifier && Current().text == "prev")
                {
                    outFormat.resourceRef.qualifier     = AstResourceQualifier::ePrev;
                    outFormat.resourceRef.qualifierSpan = Current().span;
                    outFormat.resourceRef.span          = MergeSpans(first.span, Current().span);
                    Advance();
                    if (!Match(TokenKind::eDot))
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                         "Expected '.format' after resource qualifier", featurePath);
                    }
                    else
                    {
                        const SourceSpan fmtSpan = Current().span;
                        ok                       = ExpectContextual("format", "format expression", featurePath);
                        outFormat.span           = MergeSpans(first.span, fmtSpan);
                    }
                }
                else if (Current().kind == TokenKind::eKwNext)
                {
                    outFormat.resourceRef.qualifier     = AstResourceQualifier::eNext;
                    outFormat.resourceRef.qualifierSpan = Current().span;
                    outFormat.resourceRef.span          = MergeSpans(first.span, Current().span);
                    Advance();
                    if (!Match(TokenKind::eDot))
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                         "Expected '.format' after resource qualifier", featurePath);
                    }
                    else
                    {
                        const SourceSpan fmtSpan = Current().span;
                        ok                       = ExpectContextual("format", "format expression", featurePath);
                        outFormat.span           = MergeSpans(first.span, fmtSpan);
                    }
                }
                else
                {
                    const SourceSpan fmtSpan = Current().span;
                    ok                       = ExpectContextual("format", "format expression", featurePath);
                    outFormat.span           = MergeSpans(first.span, fmtSpan);
                }
            }
            else
            {
                outFormat.isResourceFormat = false;
                outFormat.formatName       = std::move(first);
                ok                         = true;
            }
        }
        return ok;
    }

    size_t PushExprNode(AstFeatureDecl& feature, AstExprNode node, std::string_view featurePath)
    {
        size_t   idx      = kInvalidAstIndex;
        uint32_t maxChild = 0u;
        if (node.left != kInvalidAstIndex && node.left < feature.exprNodes.size())
        {
            maxChild = feature.exprNodes[node.left].depth;
        }
        if (node.right != kInvalidAstIndex && node.right < feature.exprNodes.size())
        {
            const uint32_t rightDepth = feature.exprNodes[node.right].depth;
            if (rightDepth > maxChild)
            {
                maxChild = rightDepth;
            }
        }
        node.depth = maxChild + 1u;

        if (node.depth > m_limits.maxNestingDepth)
        {
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0008", node.span,
                             "Expression tree depth exceeds configured nesting limit", featurePath);
        }
        else if (ConsumeSlot(node.span))
        {
            idx = feature.exprNodes.size();
            feature.exprNodes.push_back(std::move(node));
        }
        return idx;
    }

    size_t ParseExpr(AstFeatureDecl& feature, std::string_view featurePath)
    {
        return ParseAddExpr(feature, featurePath);
    }

    size_t ParseAddExpr(AstFeatureDecl& feature, std::string_view featurePath)
    {
        size_t lhs = ParseMulExpr(feature, featurePath);
        while (lhs != kInvalidAstIndex && !AtEnd() && !m_sink.ShouldStop() && !m_slotBudgetExceeded
               && (Current().kind == TokenKind::ePlus || Current().kind == TokenKind::eMinus))
        {
            const TokenKind opKind = Advance().kind;
            const size_t    rhs    = ParseMulExpr(feature, featurePath);
            if (rhs == kInvalidAstIndex)
            {
                lhs = kInvalidAstIndex;
                break;
            }
            AstExprNode bin;
            bin.kind     = AstExprKind::eBinary;
            bin.binaryOp = (opKind == TokenKind::ePlus) ? AstBinaryOp::eAdd : AstBinaryOp::eSub;
            bin.left     = lhs;
            bin.right    = rhs;
            bin.span     = MergeSpans(feature.exprNodes[lhs].span, feature.exprNodes[rhs].span);
            lhs          = PushExprNode(feature, std::move(bin), featurePath);
        }
        return lhs;
    }

    size_t ParseMulExpr(AstFeatureDecl& feature, std::string_view featurePath)
    {
        size_t lhs = ParsePrimaryExpr(feature, featurePath);
        while (lhs != kInvalidAstIndex && !AtEnd() && !m_sink.ShouldStop() && !m_slotBudgetExceeded
               && (Current().kind == TokenKind::eStar || Current().kind == TokenKind::eSlash))
        {
            const TokenKind opKind = Advance().kind;
            const size_t    rhs    = ParsePrimaryExpr(feature, featurePath);
            if (rhs == kInvalidAstIndex)
            {
                lhs = kInvalidAstIndex;
                break;
            }
            AstExprNode bin;
            bin.kind     = AstExprKind::eBinary;
            bin.binaryOp = (opKind == TokenKind::eStar) ? AstBinaryOp::eMul : AstBinaryOp::eDiv;
            bin.left     = lhs;
            bin.right    = rhs;
            bin.span     = MergeSpans(feature.exprNodes[lhs].span, feature.exprNodes[rhs].span);
            lhs          = PushExprNode(feature, std::move(bin), featurePath);
        }
        return lhs;
    }

    size_t ParsePrimaryExpr(AstFeatureDecl& feature, std::string_view featurePath)
    {
        size_t       result = kInvalidAstIndex;
        const Token& tok    = Current();

        if (tok.kind == TokenKind::eLParen)
        {
            const SourceSpan openSpan = tok.span;
            if (EnterBlock(openSpan, featurePath))
            {
                Advance();
                const size_t inner = ParseExpr(feature, featurePath);
                if (inner != kInvalidAstIndex)
                {
                    if (Current().kind == TokenKind::eRParen)
                    {
                        feature.exprNodes[inner].span = MergeSpans(openSpan, Current().span);
                        Advance();
                        result = inner;
                    }
                    else
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                         "Expected ')' to close parenthesized expression", featurePath);
                    }
                }
                LeaveBlock();
            }
        }
        else if (tok.kind == TokenKind::eKwSetting)
        {
            const Token& settingTok = Advance();
            if (!Match(TokenKind::eDot))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                 "Expected '.' after 'setting' in expression", featurePath);
            }
            else
            {
                AstIdentifier settingName;
                if (ParseIdentifier(settingName, "setting name", featurePath))
                {
                    AstExprNode node;
                    node.kind  = AstExprKind::eSettingRef;
                    node.ident = settingName;
                    node.span  = MergeSpans(settingTok.span, settingName.span);
                    result     = PushExprNode(feature, std::move(node), featurePath);
                }
            }
        }
        else if (tok.kind == TokenKind::eKwTrue || tok.kind == TokenKind::eKwFalse || tok.kind == TokenKind::eUIntLiteral
                 || tok.kind == TokenKind::eFloatLiteral || tok.kind == TokenKind::eStringLiteral)
        {
            AstLiteral lit;
            if (ParseLiteral(lit, featurePath, {}))
            {
                AstExprNode node;
                node.kind    = AstExprKind::eLiteral;
                node.literal = std::move(lit);
                node.span    = node.literal.span;
                result       = PushExprNode(feature, std::move(node), featurePath);
            }
        }
        else if (tok.kind == TokenKind::eMinus)
        {
            const Token& minusTok = Advance();
            if (Current().kind == TokenKind::eUIntLiteral || Current().kind == TokenKind::eFloatLiteral)
            {
                const Token& numTok = Advance();
                AstLiteral   lit;
                if (numTok.kind == TokenKind::eFloatLiteral)
                {
                    lit.kind       = AstLiteralKind::eFloat;
                    lit.floatValue = -numTok.floatValue;
                }
                else
                {
                    lit.kind      = AstLiteralKind::eUInt32;
                    lit.uintValue = numTok.uintValue;
                }
                lit.isNegative = true;
                lit.valid      = numTok.literalValid;
                lit.span       = MergeSpans(minusTok.span, numTok.span);

                AstExprNode node;
                node.kind    = AstExprKind::eLiteral;
                node.literal = std::move(lit);
                node.span    = node.literal.span;
                result       = PushExprNode(feature, std::move(node), featurePath);
            }
            else if (EnterBlock(minusTok.span, featurePath))
            {
                const size_t operand = ParsePrimaryExpr(feature, featurePath);
                if (operand != kInvalidAstIndex)
                {
                    AstExprNode node;
                    node.kind = AstExprKind::eUnaryNeg;
                    node.left = operand;
                    node.span = MergeSpans(minusTok.span, feature.exprNodes[operand].span);
                    result    = PushExprNode(feature, std::move(node), featurePath);
                }
                LeaveBlock();
            }
        }
        else if (tok.kind == TokenKind::eIdentifier)
        {
            const bool isBuiltin =
                (tok.text == "ceil_div" || tok.text == "min" || tok.text == "max") && Peek(1u).kind == TokenKind::eLParen;
            if (isBuiltin)
            {
                const Token& fnTok = Advance();
                AstBuiltinOp op    = AstBuiltinOp::eCeilDiv;
                if (fnTok.text == "min")
                {
                    op = AstBuiltinOp::eMin;
                }
                else if (fnTok.text == "max")
                {
                    op = AstBuiltinOp::eMax;
                }

                if (EnterBlock(Current().span, featurePath))
                {
                    Advance(); // consume '('
                    const size_t arg0 = ParseExpr(feature, featurePath);
                    if (arg0 != kInvalidAstIndex && Match(TokenKind::eComma))
                    {
                        const size_t arg1 = ParseExpr(feature, featurePath);
                        if (arg1 != kInvalidAstIndex)
                        {
                            if (Current().kind == TokenKind::eRParen)
                            {
                                const SourceSpan closeSpan = Current().span;
                                Advance();
                                AstExprNode node;
                                node.kind      = AstExprKind::eBuiltinCall;
                                node.builtinOp = op;
                                node.left      = arg0;
                                node.right     = arg1;
                                node.span      = MergeSpans(fnTok.span, closeSpan);
                                result         = PushExprNode(feature, std::move(node), featurePath);
                            }
                            else
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                                 "Expected ')' after builtin call arguments", featurePath);
                            }
                        }
                    }
                    else if (arg0 != kInvalidAstIndex)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                         "Expected ',' between builtin call arguments", featurePath);
                    }
                    LeaveBlock();
                }
            }
            else
            {
                AstIdentifier ident;
                if (ParseIdentifier(ident, "expression identifier", featurePath))
                {
                    if (Match(TokenKind::eDot))
                    {
                        AstIdentifier member;
                        if (ParseIdentifier(member, "member name", featurePath))
                        {
                            AstExprNode node;
                            node.kind   = AstExprKind::eMemberAccess;
                            node.ident  = ident;
                            node.member = member;
                            node.span   = MergeSpans(ident.span, member.span);
                            result      = PushExprNode(feature, std::move(node), featurePath);
                        }
                    }
                    else
                    {
                        AstExprNode node;
                        node.kind  = AstExprKind::eIdent;
                        node.ident = ident;
                        node.span  = ident.span;
                        result     = PushExprNode(feature, std::move(node), featurePath);
                    }
                }
            }
        }
        else
        {
            std::string msg = "Expected expression, found ";
            msg.append(TokenKindName(tok.kind));
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", tok.span, msg, featurePath);
        }

        return result;
    }

    bool ParseUsageList(HeapVector<AstIdentifier>& outUsages, std::string_view featurePath)
    {
        bool ok = false;
        if (!Match(TokenKind::eLBracket))
        {
            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '[' to begin usage list",
                             featurePath);
        }
        else
        {
            bool failed = false;
            if (Current().kind != TokenKind::eRBracket)
            {
                while (!failed && !AtEnd() && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
                {
                    if (!ConsumeSlot(Current().span))
                    {
                        failed = true;
                        break;
                    }
                    AstIdentifier usageIdent;
                    if (ParseIdentifier(usageIdent, "resource usage flag", featurePath))
                    {
                        outUsages.push_back(std::move(usageIdent));
                    }
                    else
                    {
                        failed = true;
                        break;
                    }
                    if (!Match(TokenKind::eComma))
                    {
                        break;
                    }
                }
            }
            if (Current().kind == TokenKind::eRBracket)
            {
                Advance();
                ok = !failed;
            }
            else if (!m_sink.ShouldStop())
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected ']' to close usage list",
                                 featurePath);
            }
        }
        return ok;
    }

    bool ParseImportResDecl(AstImportResDecl& outDecl, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'import'
        outDecl.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool nameOk = ParseIdentifier(outDecl.name, "imported resource name", featurePath);
            if (!Match(TokenKind::eEquals))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                 "Expected '=' after imported resource name", featurePath, outDecl.name.name);
                SynchronizeStatementInBlock();
            }
            else
            {
                bool kindOk = false;
                if (MatchContextual("texture"))
                {
                    outDecl.isTexture = true;
                    kindOk            = true;
                }
                else if (MatchContextual("buffer"))
                {
                    outDecl.isTexture = false;
                    kindOk            = true;
                }
                else
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected 'texture' or 'buffer' in resource import", featurePath, outDecl.name.name);
                }

                if (!kindOk || !Match(TokenKind::eLParen))
                {
                    if (kindOk)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '(' in resource import",
                                         featurePath, outDecl.name.name);
                    }
                    SynchronizeStatementInBlock();
                }
                else
                {
                    const bool pinOk  = ParseIdentifier(outDecl.inputPin, "host input pin name", featurePath);
                    bool       tailOk = false;
                    if (Match(TokenKind::eComma) && ExpectContextual("contents", "resource import", featurePath)
                        && Match(TokenKind::eColon))
                    {
                        const bool contentsOk = ParseIdentifier(outDecl.contents, "import contents mode", featurePath);
                        if (Current().kind == TokenKind::eRParen)
                        {
                            Advance();
                            tailOk = contentsOk;
                        }
                        else
                        {
                            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                             "Expected ')' after import contents", featurePath, outDecl.name.name);
                        }
                    }
                    else
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                         "Expected ', contents: <mode>)' in resource import", featurePath, outDecl.name.name);
                    }

                    const SourceSpan endSpan = Current().span;
                    if (!ExpectSemicolon("resource import", featurePath, outDecl.name.name))
                    {
                        SynchronizeStatementInBlock();
                    }
                    outDecl.span = MergeSpans(startTok.span, endSpan);
                    ok           = nameOk && kindOk && pinOk && tailOk;
                }
            }
        }
        return ok;
    }

    bool ParseTransientResDecl(AstFeatureDecl& feature, AstTransientResDecl& outDecl, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'transient'
        outDecl.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool nameOk = ParseIdentifier(outDecl.name, "transient resource name", featurePath);
            if (!Match(TokenKind::eColon))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                 "Expected ':' after transient resource name", featurePath, outDecl.name.name);
                SynchronizeStatementInBlock();
            }
            else
            {
                bool kindOk = false;
                if (MatchContextual("texture"))
                {
                    outDecl.isTexture = true;
                    kindOk            = true;
                }
                else if (MatchContextual("buffer"))
                {
                    outDecl.isTexture = false;
                    kindOk            = true;
                }
                else
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected 'texture' or 'buffer' in transient declaration", featurePath, outDecl.name.name);
                }

                if (!kindOk || Current().kind != TokenKind::eLBrace)
                {
                    if (kindOk)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                         "Expected '{' to begin transient resource fields", featurePath, outDecl.name.name);
                    }
                    SynchronizeStatementInBlock();
                }
                else if (!EnterBlock(Current().span, featurePath))
                {
                    SkipBalancedBracesIterative();
                }
                else
                {
                    Advance(); // consume '{'
                    bool fieldsOk = true;
                    while (!AtEnd() && Current().kind != TokenKind::eRBrace && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
                    {
                        const size_t beforePos = m_pos;
                        if (outDecl.isTexture && MatchContextual("format"))
                        {
                            if (outDecl.hasFormat)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", Current().span,
                                                 "Duplicate 'format' field in transient texture", featurePath,
                                                 outDecl.name.name);
                            }
                            if (Match(TokenKind::eColon) && ParseFormatExpr(outDecl.format, featurePath))
                            {
                                outDecl.hasFormat = true;
                            }
                            else
                            {
                                fieldsOk = false;
                            }
                            if (!ExpectSemicolon("transient texture format", featurePath, outDecl.name.name))
                            {
                                SynchronizeStatementInBlock();
                            }
                        }
                        else if (outDecl.isTexture && MatchContextual("extent"))
                        {
                            if (outDecl.hasExtent)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", Current().span,
                                                 "Duplicate 'extent' field in transient texture", featurePath,
                                                 outDecl.name.name);
                            }
                            if (Match(TokenKind::eColon) && Match(TokenKind::eLParen))
                            {
                                outDecl.extentX = ParseExpr(feature, featurePath);
                                if (outDecl.extentX != kInvalidAstIndex && Match(TokenKind::eComma))
                                {
                                    outDecl.extentY = ParseExpr(feature, featurePath);
                                    if (outDecl.extentY != kInvalidAstIndex && Match(TokenKind::eRParen))
                                    {
                                        outDecl.hasExtent = true;
                                    }
                                    else
                                    {
                                        fieldsOk = false;
                                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                                         "Expected ')' after texture extent", featurePath, outDecl.name.name);
                                    }
                                }
                                else
                                {
                                    fieldsOk = false;
                                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                                     "Expected '(width, height)' for texture extent", featurePath,
                                                     outDecl.name.name);
                                }
                            }
                            else
                            {
                                fieldsOk = false;
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                                 "Expected ': (width, height)' for texture extent", featurePath,
                                                 outDecl.name.name);
                            }
                            if (!ExpectSemicolon("transient texture extent", featurePath, outDecl.name.name))
                            {
                                SynchronizeStatementInBlock();
                            }
                        }
                        else if (!outDecl.isTexture && MatchContextual("size"))
                        {
                            if (outDecl.hasSize)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", Current().span,
                                                 "Duplicate 'size' field in transient buffer", featurePath, outDecl.name.name);
                            }
                            if (Match(TokenKind::eColon))
                            {
                                outDecl.sizeExpr = ParseExpr(feature, featurePath);
                                outDecl.hasSize  = (outDecl.sizeExpr != kInvalidAstIndex);
                                fieldsOk         = fieldsOk && outDecl.hasSize;
                            }
                            else
                            {
                                fieldsOk = false;
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                                 "Expected ':' after 'size'", featurePath, outDecl.name.name);
                            }
                            if (!ExpectSemicolon("transient buffer size", featurePath, outDecl.name.name))
                            {
                                SynchronizeStatementInBlock();
                            }
                        }
                        else if (MatchContextual("usage"))
                        {
                            if (outDecl.hasUsage)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", Current().span,
                                                 "Duplicate 'usage' field in transient resource", featurePath,
                                                 outDecl.name.name);
                            }
                            if (Match(TokenKind::eColon) && ParseUsageList(outDecl.usages, featurePath))
                            {
                                outDecl.hasUsage = true;
                            }
                            else
                            {
                                fieldsOk = false;
                            }
                            if (!ExpectSemicolon("transient resource usage", featurePath, outDecl.name.name))
                            {
                                SynchronizeStatementInBlock();
                            }
                        }
                        else
                        {
                            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2002", Current().span,
                                             "Unexpected field inside transient resource declaration", featurePath,
                                             outDecl.name.name);
                            fieldsOk = false;
                            SynchronizeStatementInBlock();
                        }

                        if (m_pos == beforePos && !AtEnd() && Current().kind != TokenKind::eRBrace)
                        {
                            Advance();
                        }
                    }

                    if (Current().kind == TokenKind::eRBrace)
                    {
                        Advance();
                        const SourceSpan endSpan = Current().span;
                        if (!ExpectSemicolon("transient resource declaration", featurePath, outDecl.name.name))
                        {
                            SynchronizeStatementInBlock();
                        }
                        outDecl.span = MergeSpans(startTok.span, endSpan);
                        ok           = nameOk && kindOk && fieldsOk;
                    }
                    else if (!m_sink.ShouldStop())
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                         "Expected '}' to close transient resource declaration", featurePath,
                                         outDecl.name.name);
                    }
                    LeaveBlock();
                }
            }
        }
        return ok;
    }

    bool ParseHistoryResDecl(AstFeatureDecl& feature, AstHistoryResDecl& outDecl, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'history'
        outDecl.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool nameOk = ParseIdentifier(outDecl.name, "history resource name", featurePath);
            if (!Match(TokenKind::eColon) || !ExpectContextual("texture", "history resource declaration", featurePath)
                || Current().kind != TokenKind::eLBrace)
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                 "Expected ': texture { ... };' in history resource declaration", featurePath,
                                 outDecl.name.name);
                SynchronizeStatementInBlock();
            }
            else if (!EnterBlock(Current().span, featurePath))
            {
                SkipBalancedBracesIterative();
            }
            else
            {
                Advance(); // consume '{'
                bool fieldsOk = true;
                while (!AtEnd() && Current().kind != TokenKind::eRBrace && !m_sink.ShouldStop() && !m_slotBudgetExceeded)
                {
                    const size_t beforePos = m_pos;
                    if (MatchContextual("format"))
                    {
                        if (Match(TokenKind::eColon) && ParseFormatExpr(outDecl.format, featurePath))
                        {
                            outDecl.hasFormat = true;
                        }
                        else
                        {
                            fieldsOk = false;
                        }
                        if (!ExpectSemicolon("history texture format", featurePath, outDecl.name.name))
                        {
                            SynchronizeStatementInBlock();
                        }
                    }
                    else if (MatchContextual("extent"))
                    {
                        if (Match(TokenKind::eColon) && Match(TokenKind::eLParen))
                        {
                            outDecl.extentX = ParseExpr(feature, featurePath);
                            if (outDecl.extentX != kInvalidAstIndex && Match(TokenKind::eComma))
                            {
                                outDecl.extentY = ParseExpr(feature, featurePath);
                                if (outDecl.extentY != kInvalidAstIndex && Match(TokenKind::eRParen))
                                {
                                    outDecl.hasExtent = true;
                                }
                                else
                                {
                                    fieldsOk = false;
                                }
                            }
                            else
                            {
                                fieldsOk = false;
                            }
                        }
                        else
                        {
                            fieldsOk = false;
                        }
                        if (!ExpectSemicolon("history texture extent", featurePath, outDecl.name.name))
                        {
                            SynchronizeStatementInBlock();
                        }
                    }
                    else if (MatchContextual("usage"))
                    {
                        if (Match(TokenKind::eColon) && ParseUsageList(outDecl.usages, featurePath))
                        {
                            outDecl.hasUsage = true;
                        }
                        else
                        {
                            fieldsOk = false;
                        }
                        if (!ExpectSemicolon("history texture usage", featurePath, outDecl.name.name))
                        {
                            SynchronizeStatementInBlock();
                        }
                    }
                    else if (MatchContextual("invalid"))
                    {
                        if (Match(TokenKind::eColon) && ParseSourceExpr(outDecl.invalidSource, featurePath, outDecl.name.name))
                        {
                            outDecl.hasInvalid = true;
                        }
                        else
                        {
                            fieldsOk = false;
                        }
                        if (!ExpectSemicolon("history invalid flag", featurePath, outDecl.name.name))
                        {
                            SynchronizeStatementInBlock();
                        }
                    }
                    else
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2002", Current().span,
                                         "Unexpected field inside history declaration", featurePath, outDecl.name.name);
                        fieldsOk = false;
                        SynchronizeStatementInBlock();
                    }

                    if (m_pos == beforePos && !AtEnd() && Current().kind != TokenKind::eRBrace)
                    {
                        Advance();
                    }
                }

                if (Current().kind == TokenKind::eRBrace)
                {
                    Advance();
                    const SourceSpan endSpan = Current().span;
                    if (!ExpectSemicolon("history resource declaration", featurePath, outDecl.name.name))
                    {
                        SynchronizeStatementInBlock();
                    }
                    outDecl.span = MergeSpans(startTok.span, endSpan);
                    ok           = nameOk && fieldsOk;
                }
                else if (!m_sink.ShouldStop())
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected '}' to close history declaration", featurePath, outDecl.name.name);
                }
                LeaveBlock();
            }
        }
        return ok;
    }

    bool ParseVersionDecl(AstVersionDecl& outDecl, std::string_view featurePath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'version'
        outDecl.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool nameOk = ParseIdentifier(outDecl.name, "version name", featurePath);
            if (!Match(TokenKind::eEquals) || !Match(TokenKind::eKwNext) || !Match(TokenKind::eLParen))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                 "Expected '= next(<resource>);' in version declaration", featurePath, outDecl.name.name);
                SynchronizeStatementInBlock();
            }
            else
            {
                const bool refOk   = ParseResourceRef(outDecl.previous, featurePath);
                const bool closeOk = Match(TokenKind::eRParen);
                if (!closeOk)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected ')' after resource reference in 'next(...)'", featurePath, outDecl.name.name);
                }
                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("version declaration", featurePath, outDecl.name.name))
                {
                    SynchronizeStatementInBlock();
                }
                outDecl.span = MergeSpans(startTok.span, endSpan);
                ok           = nameOk && refOk && closeOk;
            }
        }
        return ok;
    }

    bool ParseBindStmt(AstFeatureDecl& feature, AstBindStmt& outBind, std::string_view passPath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'bind'
        outBind.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const Token& kindTok = Current();
            outBind.kindSpan     = kindTok.span;
            bool kindOk          = false;
            if (kindTok.kind == TokenKind::eIdentifier)
            {
                if (kindTok.text == "sampled_texture")
                {
                    outBind.kind = ProgramBindingKind::eSampledTexture;
                    kindOk       = true;
                }
                else if (kindTok.text == "storage_image")
                {
                    outBind.kind = ProgramBindingKind::eStorageImage;
                    kindOk       = true;
                }
                else if (kindTok.text == "storage_buffer")
                {
                    outBind.kind = ProgramBindingKind::eStorageBuffer;
                    kindOk       = true;
                }
                else if (kindTok.text == "uniform_buffer")
                {
                    outBind.kind = ProgramBindingKind::eUniformBuffer;
                    kindOk       = true;
                }
                else if (kindTok.text == "sampler")
                {
                    outBind.kind = ProgramBindingKind::eSampler;
                    kindOk       = true;
                }
                else if (kindTok.text == "value")
                {
                    outBind.kind = ProgramBindingKind::eValue;
                    kindOk       = true;
                }
                if (kindOk)
                {
                    Advance();
                }
            }

            if (!kindOk)
            {
                m_sink.EmitError(
                    DiagnosticPhase::eParse, "ZRL2004", kindTok.span,
                    "Expected binding kind ('sampled_texture', 'storage_image', 'storage_buffer', 'uniform_buffer', "
                    "'sampler', or 'value')",
                    passPath);
                SynchronizeStatementInBlock();
            }
            else if (!Match(TokenKind::eLParen))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '(' after binding kind",
                                 passPath);
                SynchronizeStatementInBlock();
            }
            else
            {
                const bool nameOk  = ParseStringLiteral(outBind.glslName, "shader binding name", passPath);
                const bool closeOk = Match(TokenKind::eRParen);
                if (!closeOk)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected ')' after binding name",
                                     passPath);
                }

                if (!Match(TokenKind::eEquals))
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '=' in bind statement",
                                     passPath, outBind.glslName.value);
                    SynchronizeStatementInBlock();
                }
                else
                {
                    bool valOk = false;
                    if (outBind.kind == ProgramBindingKind::eValue)
                    {
                        outBind.valueKind = AstBindValueKind::eExpr;
                        outBind.exprIdx   = ParseExpr(feature, passPath);
                        valOk             = (outBind.exprIdx != kInvalidAstIndex);
                    }
                    else if (outBind.kind == ProgramBindingKind::eSampler)
                    {
                        outBind.valueKind = AstBindValueKind::eSamplerName;
                        valOk             = ParseStringLiteral(outBind.samplerName, "host sampler name", passPath);
                    }
                    else if (outBind.kind == ProgramBindingKind::eSampledTexture && Current().kind == TokenKind::eLParen)
                    {
                        outBind.valueKind = AstBindValueKind::eCombinedSamplerTexture;
                        Advance(); // consume '('
                        const bool sampOk = ParseStringLiteral(outBind.samplerName, "host sampler name", passPath);
                        if (Match(TokenKind::eComma))
                        {
                            const bool resOk = ParseResourceRef(outBind.resourceRef, passPath);
                            const bool rpOk  = Match(TokenKind::eRParen);
                            if (!rpOk)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                                 "Expected ')' after combined sampler and texture", passPath,
                                                 outBind.glslName.value);
                            }
                            valOk = sampOk && resOk && rpOk;
                        }
                        else
                        {
                            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                             "Expected ',' between sampler name and texture resource", passPath,
                                             outBind.glslName.value);
                        }
                    }
                    else
                    {
                        outBind.valueKind = AstBindValueKind::eResourceRef;
                        valOk             = ParseResourceRef(outBind.resourceRef, passPath);
                    }

                    if (Current().kind == TokenKind::eKwFullWrite)
                    {
                        outBind.fullWrite     = true;
                        outBind.fullWriteSpan = Advance().span;
                    }

                    const SourceSpan endSpan = Current().span;
                    if (!ExpectSemicolon("bind statement", passPath, outBind.glslName.value))
                    {
                        SynchronizeStatementInBlock();
                    }
                    outBind.span = MergeSpans(startTok.span, endSpan);
                    ok           = kindOk && nameOk && closeOk && valOk;
                }
            }
        }
        return ok;
    }

    bool ParseDispatchStmt(AstFeatureDecl& feature, AstDispatchStmt& outDispatch, std::string_view passPath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'dispatch'
        outDispatch.span      = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            if (!Match(TokenKind::eLParen))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '(' after 'dispatch'", passPath);
                SynchronizeStatementInBlock();
            }
            else
            {
                bool groupsOk      = false;
                outDispatch.groupX = ParseExpr(feature, passPath);
                if (outDispatch.groupX != kInvalidAstIndex && Match(TokenKind::eComma))
                {
                    outDispatch.groupY = ParseExpr(feature, passPath);
                    if (outDispatch.groupY != kInvalidAstIndex && Match(TokenKind::eComma))
                    {
                        outDispatch.groupZ = ParseExpr(feature, passPath);
                        if (outDispatch.groupZ != kInvalidAstIndex && Match(TokenKind::eRParen))
                        {
                            groupsOk = true;
                        }
                    }
                }
                if (!groupsOk)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected 'dispatch(x, y, z)' arguments", passPath);
                    SynchronizeStatementInBlock();
                }
                else
                {
                    bool wgOk = true;
                    if (Match(TokenKind::eKwWorkgroup))
                    {
                        outDispatch.hasWorkgroup = true;
                        wgOk                     = false;
                        if (Match(TokenKind::eLParen))
                        {
                            outDispatch.workgroupX = ParseExpr(feature, passPath);
                            if (outDispatch.workgroupX != kInvalidAstIndex && Match(TokenKind::eComma))
                            {
                                outDispatch.workgroupY = ParseExpr(feature, passPath);
                                if (outDispatch.workgroupY != kInvalidAstIndex && Match(TokenKind::eComma))
                                {
                                    outDispatch.workgroupZ = ParseExpr(feature, passPath);
                                    if (outDispatch.workgroupZ != kInvalidAstIndex && Match(TokenKind::eRParen))
                                    {
                                        wgOk = true;
                                    }
                                }
                            }
                        }
                        if (!wgOk)
                        {
                            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                             "Expected 'workgroup(x, y, z)' arguments", passPath);
                        }
                    }

                    const SourceSpan endSpan = Current().span;
                    if (!ExpectSemicolon("dispatch statement", passPath))
                    {
                        SynchronizeStatementInBlock();
                    }
                    outDispatch.span = MergeSpans(startTok.span, endSpan);
                    ok               = groupsOk && wgOk;
                }
            }
        }
        return ok;
    }

    bool ParseCopyBufferStmt(AstFeatureDecl& feature, AstCopyBufferStmt& outCopy, std::string_view passPath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'copy_buffer'
        outCopy.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            if (!Match(TokenKind::eLParen))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '(' after 'copy_buffer'",
                                 passPath);
                SynchronizeStatementInBlock();
            }
            else
            {
                bool bodyOk = ParseResourceRef(outCopy.src, passPath);
                if (bodyOk && !Match(TokenKind::eArrow))
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected '->' between source and destination in copy_buffer", passPath);
                    bodyOk = false;
                }
                bodyOk = bodyOk && ParseResourceRef(outCopy.dst, passPath);
                if (bodyOk && Match(TokenKind::eComma) && ExpectContextual("src_offset", "copy_buffer", passPath)
                    && Match(TokenKind::eColon))
                {
                    outCopy.srcOffset = ParseExpr(feature, passPath);
                    bodyOk            = (outCopy.srcOffset != kInvalidAstIndex);
                }
                else if (bodyOk)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected ', src_offset: <expr>' in copy_buffer", passPath);
                    bodyOk = false;
                }

                if (bodyOk && Match(TokenKind::eComma) && ExpectContextual("dst_offset", "copy_buffer", passPath)
                    && Match(TokenKind::eColon))
                {
                    outCopy.dstOffset = ParseExpr(feature, passPath);
                    bodyOk            = (outCopy.dstOffset != kInvalidAstIndex);
                }
                else if (bodyOk)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected ', dst_offset: <expr>' in copy_buffer", passPath);
                    bodyOk = false;
                }

                if (bodyOk && Match(TokenKind::eComma) && ExpectContextual("size", "copy_buffer", passPath)
                    && Match(TokenKind::eColon))
                {
                    outCopy.size = ParseExpr(feature, passPath);
                    bodyOk       = (outCopy.size != kInvalidAstIndex);
                }
                else if (bodyOk)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected ', size: <expr>' in copy_buffer", passPath);
                    bodyOk = false;
                }

                if (bodyOk && !Match(TokenKind::eRParen))
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected ')' to close copy_buffer",
                                     passPath);
                    bodyOk = false;
                }

                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("copy_buffer statement", passPath))
                {
                    SynchronizeStatementInBlock();
                }
                outCopy.span = MergeSpans(startTok.span, endSpan);
                ok           = bodyOk;
            }
        }
        return ok;
    }

    bool ParseCopyTextureStmt(AstCopyTextureStmt& outCopy, std::string_view passPath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'copy_texture'
        outCopy.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            if (!Match(TokenKind::eLParen))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '(' after 'copy_texture'",
                                 passPath);
                SynchronizeStatementInBlock();
            }
            else
            {
                bool bodyOk = ParseResourceRef(outCopy.src, passPath);
                if (bodyOk && !Match(TokenKind::eArrow))
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected '->' between source and destination in copy_texture", passPath);
                    bodyOk = false;
                }
                bodyOk = bodyOk && ParseResourceRef(outCopy.dst, passPath);
                if (bodyOk && !Match(TokenKind::eRParen))
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected ')' to close copy_texture",
                                     passPath);
                    bodyOk = false;
                }

                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("copy_texture statement", passPath))
                {
                    SynchronizeStatementInBlock();
                }
                outCopy.span = MergeSpans(startTok.span, endSpan);
                ok           = bodyOk;
            }
        }
        return ok;
    }

    bool ParseColorAttachStmt(AstColorAttachStmt& outAttach, std::string_view passPath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'color_attachment'
        outAttach.span        = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            if (!Match(TokenKind::eLParen))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '(' after 'color_attachment'",
                                 passPath);
                SynchronizeStatementInBlock();
            }
            else
            {
                bool bodyOk = ExpectContextual("slot", "color_attachment", passPath) && Match(TokenKind::eColon);
                if (bodyOk && Current().kind == TokenKind::eUIntLiteral && Current().literalValid)
                {
                    outAttach.slot     = Current().uintValue;
                    outAttach.slotSpan = Advance().span;
                }
                else if (bodyOk)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2006", Current().span,
                                     "Expected uint32 slot index in color_attachment", passPath);
                    bodyOk = false;
                }

                if (bodyOk && Match(TokenKind::eComma) && ExpectContextual("target", "color_attachment", passPath)
                    && Match(TokenKind::eColon))
                {
                    bodyOk = ParseResourceRef(outAttach.target, passPath);
                }
                else if (bodyOk)
                {
                    bodyOk = false;
                }

                if (bodyOk && Match(TokenKind::eComma) && ExpectContextual("load", "color_attachment", passPath)
                    && Match(TokenKind::eColon))
                {
                    bodyOk = ParseIdentifier(outAttach.loadOp, "load operation", passPath);
                }
                else if (bodyOk)
                {
                    bodyOk = false;
                }

                if (bodyOk && Match(TokenKind::eComma) && ExpectContextual("store", "color_attachment", passPath)
                    && Match(TokenKind::eColon))
                {
                    bodyOk = ParseIdentifier(outAttach.storeOp, "store operation", passPath);
                }
                else if (bodyOk)
                {
                    bodyOk = false;
                }

                if (bodyOk && Match(TokenKind::eComma))
                {
                    if (Current().kind == TokenKind::eKwFullWrite)
                    {
                        outAttach.fullWrite     = true;
                        outAttach.fullWriteSpan = Advance().span;
                    }
                    else
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                         "Expected 'full_write' after trailing ',' in color_attachment", passPath);
                        bodyOk = false;
                    }
                }

                if (bodyOk && !Match(TokenKind::eRParen))
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected ')' to close color_attachment", passPath);
                    bodyOk = false;
                }

                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("color_attachment statement", passPath))
                {
                    SynchronizeStatementInBlock();
                }
                outAttach.span = MergeSpans(startTok.span, endSpan);
                ok             = bodyOk;
            }
        }
        return ok;
    }

    bool ParseViewportStmt(AstFeatureDecl& feature, AstViewportStmt& outViewport, std::string_view passPath)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'viewport'
        outViewport.span      = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            if (!Match(TokenKind::eLParen))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '(' after 'viewport'", passPath);
                SynchronizeStatementInBlock();
            }
            else
            {
                bool argsOk   = false;
                outViewport.x = ParseExpr(feature, passPath);
                if (outViewport.x != kInvalidAstIndex && Match(TokenKind::eComma))
                {
                    outViewport.y = ParseExpr(feature, passPath);
                    if (outViewport.y != kInvalidAstIndex && Match(TokenKind::eComma))
                    {
                        outViewport.w = ParseExpr(feature, passPath);
                        if (outViewport.w != kInvalidAstIndex && Match(TokenKind::eComma))
                        {
                            outViewport.h = ParseExpr(feature, passPath);
                            if (outViewport.h != kInvalidAstIndex && Match(TokenKind::eRParen))
                            {
                                argsOk = true;
                            }
                        }
                    }
                }
                if (!argsOk)
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                     "Expected 'viewport(x, y, w, h)' arguments", passPath);
                    SynchronizeStatementInBlock();
                }
                else
                {
                    const SourceSpan endSpan = Current().span;
                    if (!ExpectSemicolon("viewport statement", passPath))
                    {
                        SynchronizeStatementInBlock();
                    }
                    outViewport.span = MergeSpans(startTok.span, endSpan);
                    ok               = true;
                }
            }
        }
        return ok;
    }

    bool ParsePassDecl(AstFeatureDecl& feature, AstPassDecl& outPass, std::string_view featureName)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'pass'
        outPass.span          = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool  nameOk   = ParseIdentifier(outPass.name, "pass name", featureName);
            std::string passPath = std::string(featureName) + "/" + outPass.name.name;

            if (!Match(TokenKind::eColon))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected ':' after pass name", passPath);
                SynchronizeStatementInBlock();
            }
            else
            {
                const Token& kindTok = Current();
                outPass.kindSpan     = kindTok.span;
                bool kindOk          = false;
                if (kindTok.kind == TokenKind::eKwCompute)
                {
                    outPass.kind = AstPassKind::eCompute;
                    kindOk       = true;
                    Advance();
                }
                else if (kindTok.kind == TokenKind::eKwTransfer)
                {
                    outPass.kind = AstPassKind::eTransfer;
                    kindOk       = true;
                    Advance();
                }
                else if (kindTok.kind == TokenKind::eKwRaster)
                {
                    outPass.kind = AstPassKind::eRaster;
                    kindOk       = true;
                    Advance();
                }
                else
                {
                    m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", kindTok.span,
                                     "Expected pass kind ('compute', 'transfer', or 'raster')", passPath);
                }

                if (!kindOk || Current().kind != TokenKind::eLBrace)
                {
                    if (kindOk)
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '{' to begin pass body",
                                         passPath);
                    }
                    SynchronizeStatementInBlock();
                }
                else if (!EnterBlock(Current().span, passPath))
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
                        if (tok.kind == TokenKind::eKwProgram)
                        {
                            Advance();
                            if (!Match(TokenKind::eColon))
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span,
                                                 "Expected ':' after 'program'", passPath);
                                SynchronizeStatementInBlock();
                            }
                            else
                            {
                                AstStringLiteral progStr;
                                if (ParseStringLiteral(progStr, "shader program name", passPath))
                                {
                                    ++outPass.programCount;
                                    if (!outPass.hasProgram)
                                    {
                                        outPass.hasProgram = true;
                                        outPass.program    = std::move(progStr);
                                    }
                                    else
                                    {
                                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", progStr.span,
                                                         "Duplicate 'program' declaration inside pass '" + outPass.name.name
                                                             + "'",
                                                         passPath);
                                    }
                                }
                                if (!ExpectSemicolon("program declaration", passPath))
                                {
                                    SynchronizeStatementInBlock();
                                }
                            }
                        }
                        else if (tok.kind == TokenKind::eKwAllowCulling)
                        {
                            const Token& cullTok = Advance();
                            if (outPass.allowCulling)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", cullTok.span,
                                                 "Duplicate 'allow_culling' inside pass '" + outPass.name.name + "'", passPath);
                            }
                            outPass.allowCulling     = true;
                            outPass.allowCullingSpan = cullTok.span;
                            if (!ExpectSemicolon("'allow_culling'", passPath))
                            {
                                SynchronizeStatementInBlock();
                            }
                        }
                        else if (tok.kind == TokenKind::eKwNeverCull)
                        {
                            const Token& ncTok = Advance();
                            if (outPass.neverCull)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", ncTok.span,
                                                 "Duplicate 'never_cull' inside pass '" + outPass.name.name + "'", passPath);
                            }
                            outPass.neverCull     = true;
                            outPass.neverCullSpan = ncTok.span;
                            if (!ExpectSemicolon("'never_cull'", passPath))
                            {
                                SynchronizeStatementInBlock();
                            }
                        }
                        else if (tok.kind == TokenKind::eKwBind)
                        {
                            AstBindStmt bind;
                            if (ParseBindStmt(feature, bind, passPath))
                            {
                                outPass.binds.push_back(std::move(bind));
                            }
                        }
                        else if (tok.kind == TokenKind::eKwDispatch)
                        {
                            AstDispatchStmt dispatch;
                            if (ParseDispatchStmt(feature, dispatch, passPath))
                            {
                                outPass.dispatches.push_back(std::move(dispatch));
                            }
                        }
                        else if (tok.kind == TokenKind::eKwCopyBuffer)
                        {
                            AstCopyBufferStmt copy;
                            if (ParseCopyBufferStmt(feature, copy, passPath))
                            {
                                outPass.copyBuffers.push_back(std::move(copy));
                            }
                        }
                        else if (tok.kind == TokenKind::eKwCopyTexture)
                        {
                            AstCopyTextureStmt copy;
                            if (ParseCopyTextureStmt(copy, passPath))
                            {
                                outPass.copyTextures.push_back(std::move(copy));
                            }
                        }
                        else if (tok.kind == TokenKind::eKwColorAttachment)
                        {
                            AstColorAttachStmt attach;
                            if (ParseColorAttachStmt(attach, passPath))
                            {
                                outPass.colorAttachments.push_back(std::move(attach));
                            }
                        }
                        else if (tok.kind == TokenKind::eKwViewport)
                        {
                            AstViewportStmt vp;
                            if (ParseViewportStmt(feature, vp, passPath))
                            {
                                outPass.viewports.push_back(std::move(vp));
                            }
                        }
                        else if (tok.kind == TokenKind::eKwDrawFullscreen)
                        {
                            const Token& drawTok = Advance();
                            if (outPass.hasDrawFullscreen)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2010", drawTok.span,
                                                 "Duplicate 'draw_fullscreen' inside pass '" + outPass.name.name + "'",
                                                 passPath);
                            }
                            outPass.hasDrawFullscreen  = true;
                            outPass.drawFullscreenSpan = drawTok.span;
                            if (!ExpectSemicolon("'draw_fullscreen'", passPath))
                            {
                                SynchronizeStatementInBlock();
                            }
                        }
                        else
                        {
                            std::string msg = "Unexpected ";
                            msg.append(TokenKindName(tok.kind));
                            msg.append(" inside pass body");
                            m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2002", tok.span, msg, passPath);
                            SynchronizeStatementInBlock();
                        }

                        if (m_pos == beforePos && !AtEnd() && Current().kind != TokenKind::eRBrace)
                        {
                            Advance();
                        }
                    }

                    if (Current().kind == TokenKind::eRBrace)
                    {
                        outPass.span = MergeSpans(startTok.span, Current().span);
                        Advance();
                        ok = nameOk && kindOk;
                    }
                    else if (!m_sink.ShouldStop())
                    {
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '}' to close pass body",
                                         passPath);
                    }
                    LeaveBlock();
                }
            }
        }
        return ok;
    }

    bool ParsePassOutput(AstPassOutput& outOutput, std::string_view featureName)
    {
        bool         ok       = false;
        const Token& startTok = Advance(); // consume 'output'
        outOutput.span        = startTok.span;

        if (ConsumeSlot(startTok.span))
        {
            const bool nameOk = ParseIdentifier(outOutput.outputName, "pass output name", featureName);
            if (!Match(TokenKind::eEquals))
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2004", Current().span, "Expected '=' in pass output binding",
                                 featureName, outOutput.outputName.name);
                SynchronizeStatementInBlock();
            }
            else
            {
                const bool       refOk   = ParseResourceRef(outOutput.resourceRef, featureName);
                const SourceSpan endSpan = Current().span;
                if (!ExpectSemicolon("pass output binding", featureName, outOutput.outputName.name))
                {
                    SynchronizeStatementInBlock();
                }
                outOutput.span = MergeSpans(startTok.span, endSpan);
                ok             = nameOk && refOk;
            }
        }
        return ok;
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
                    outFeature.hasPassBody = true;
                    if (!mixedReported && (!outFeature.steps.empty() || !outFeature.results.empty()))
                    {
                        mixedReported = true;
                        m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2012", tok.span,
                                         "Feature body cannot mix composition statements with pass-body declarations",
                                         outFeature.name.name);
                    }
                    seenBodyItem = true;

                    const uint32_t currentResCount =
                        static_cast<uint32_t>(outFeature.importResources.size() + outFeature.transientResources.size()
                                              + outFeature.historyResources.size());

                    if (tok.kind == TokenKind::eKwImport)
                    {
                        AstImportResDecl impRes;
                        if (ParseImportResDecl(impRes, outFeature.name.name))
                        {
                            if (currentResCount >= m_limits.maxResourcesPerFeature)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0015", impRes.span,
                                                 "Resource declarations in feature exceed configured limit",
                                                 outFeature.name.name);
                            }
                            else
                            {
                                outFeature.importResources.push_back(std::move(impRes));
                            }
                        }
                    }
                    else if (tok.kind == TokenKind::eKwTransient)
                    {
                        AstTransientResDecl transRes;
                        if (ParseTransientResDecl(outFeature, transRes, outFeature.name.name))
                        {
                            if (currentResCount >= m_limits.maxResourcesPerFeature)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0015", transRes.span,
                                                 "Resource declarations in feature exceed configured limit",
                                                 outFeature.name.name);
                            }
                            else
                            {
                                outFeature.transientResources.push_back(std::move(transRes));
                            }
                        }
                    }
                    else if (tok.kind == TokenKind::eKwHistory)
                    {
                        AstHistoryResDecl histRes;
                        if (ParseHistoryResDecl(outFeature, histRes, outFeature.name.name))
                        {
                            if (currentResCount >= m_limits.maxResourcesPerFeature)
                            {
                                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL0015", histRes.span,
                                                 "Resource declarations in feature exceed configured limit",
                                                 outFeature.name.name);
                            }
                            else
                            {
                                outFeature.historyResources.push_back(std::move(histRes));
                            }
                        }
                    }
                    else if (tok.kind == TokenKind::eKwVersion)
                    {
                        AstVersionDecl verDecl;
                        if (ParseVersionDecl(verDecl, outFeature.name.name))
                        {
                            outFeature.versions.push_back(std::move(verDecl));
                        }
                    }
                    else if (tok.kind == TokenKind::eKwPass)
                    {
                        AstPassDecl passDecl;
                        if (ParsePassDecl(outFeature, passDecl, outFeature.name.name))
                        {
                            outFeature.passes.push_back(std::move(passDecl));
                        }
                    }
                    else if (tok.kind == TokenKind::eKwOutput)
                    {
                        AstPassOutput passOut;
                        if (ParsePassOutput(passOut, outFeature.name.name))
                        {
                            outFeature.passOutputs.push_back(std::move(passOut));
                        }
                    }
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
