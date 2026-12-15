#pragma once

#include "ZenRenderLang/Diagnostics.h"
#include "ZenRenderLang/HostContracts.h"
#include "ZenFoundation/Templates/HeapVector.h"
#include <cstdint>
#include <string>

namespace zen::zrl::detail
{
inline constexpr size_t kInvalidAstIndex = static_cast<size_t>(-1);

struct AstIdentifier
{
    std::string name;
    SourceSpan  span;
};

struct AstStringLiteral
{
    std::string value;
    bool        valid{true};
    SourceSpan  span;
};

struct AstQualifiedName
{
    std::string qualifier;
    SourceSpan  qualifierSpan;
    std::string name;
    SourceSpan  nameSpan;
    SourceSpan  span;
};

struct AstPortType
{
    std::string baseType;
    std::string formatParam;
    SourceSpan  span;
    SourceSpan  formatSpan;
    bool        hasFormatParam{false};
};

enum class AstLiteralKind : uint8_t
{
    eInvalid = 0,
    eBool,
    eUInt32,
    eFloat,
    eString
};

struct AstLiteral
{
    AstLiteralKind kind{AstLiteralKind::eInvalid};
    bool           boolValue{false};
    uint32_t       uintValue{0u};
    float          floatValue{0.0f};
    std::string    stringValue;
    bool           isNegative{false};
    bool           valid{true};
    SourceSpan     span;
};

struct AstRangeClause
{
    bool       present{false};
    AstLiteral minValue;
    AstLiteral maxValue;
    SourceSpan span;
};

struct AstImportDecl
{
    AstStringLiteral path;
    bool             hasAlias{false};
    AstIdentifier    alias;
    SourceSpan       span;
    size_t           resolvedModuleIndex{static_cast<size_t>(-1)};
};

struct AstPortDecl
{
    AstIdentifier name;
    AstPortType   type;
    SourceSpan    span;
};

struct AstSettingDecl
{
    AstIdentifier  name;
    std::string    scalarType;
    SourceSpan     scalarTypeSpan;
    AstLiteral     defaultValue;
    AstRangeClause range;
    SourceSpan     span;
};

struct AstRequiresDecl
{
    HeapVector<AstIdentifier> capabilities;
    SourceSpan                span;
};

struct AstSourceExpr
{
    AstIdentifier first;
    bool          hasSecond{false};
    AstIdentifier second;
    SourceSpan    span;
};

struct AstPinBinding
{
    AstIdentifier pin;
    AstSourceExpr source;
    SourceSpan    span;
};

struct AstSettingAssign
{
    AstIdentifier name;
    bool          isExposed{false};
    AstIdentifier exposedName;
    AstLiteral    value;
    SourceSpan    span;
};

struct AstBypassBlock
{
    HeapVector<AstPinBinding> bindings;
    SourceSpan                span;
};

enum class AstStepGateKind : uint8_t
{
    eNone = 0,
    eWhen,
    eDisabled
};

struct AstStepDecl
{
    AstIdentifier                name;
    AstQualifiedName             featureType;
    AstStepGateKind              gateKind{AstStepGateKind::eNone};
    AstIdentifier                gateInput;
    SourceSpan                   gateSpan;
    HeapVector<AstPinBinding>    pinBindings;
    HeapVector<AstSettingAssign> settingAssigns;
    HeapVector<AstBypassBlock>   bypassBlocks;
    SourceSpan                   span;
};

struct AstPipelineResult
{
    AstIdentifier stepName;
    AstIdentifier pinName;
    SourceSpan    span;
};

struct AstSubgraphResult
{
    AstIdentifier outputName;
    AstSourceExpr source;
    SourceSpan    span;
};

// --- Pass-body AST nodes (M4+) ---

enum class AstResourceQualifier : uint8_t
{
    eNone = 0,
    ePrev,
    eNext
};

struct AstResourceRef
{
    AstIdentifier        name;
    AstResourceQualifier qualifier{AstResourceQualifier::eNone};
    SourceSpan           qualifierSpan;
    SourceSpan           span;
};

enum class AstExprKind : uint8_t
{
    eInvalid = 0,
    eLiteral,
    eSettingRef,
    eIdent,
    eMemberAccess,
    eUnaryNeg,
    eBinary,
    eBuiltinCall
};

enum class AstBinaryOp : uint8_t
{
    eAdd = 0,
    eSub,
    eMul,
    eDiv
};

enum class AstBuiltinOp : uint8_t
{
    eCeilDiv = 0,
    eMin,
    eMax
};

struct AstExprNode
{
    AstExprKind   kind{AstExprKind::eInvalid};
    AstLiteral    literal;
    AstIdentifier ident;
    AstIdentifier member;
    AstBinaryOp   binaryOp{AstBinaryOp::eAdd};
    AstBuiltinOp  builtinOp{AstBuiltinOp::eCeilDiv};
    size_t        left{kInvalidAstIndex};
    size_t        right{kInvalidAstIndex};
    uint32_t      depth{1u};
    SourceSpan    span;
};

struct AstFormatExpr
{
    bool           isResourceFormat{false};
    AstIdentifier  formatName;
    AstResourceRef resourceRef;
    SourceSpan     span;
};

struct AstImportResDecl
{
    AstIdentifier name;
    bool          isTexture{false};
    AstIdentifier inputPin;
    AstIdentifier contents;
    SourceSpan    span;
};

struct AstTransientResDecl
{
    AstIdentifier             name;
    bool                      isTexture{false};
    bool                      hasFormat{false};
    AstFormatExpr             format;
    bool                      hasExtent{false};
    size_t                    extentX{kInvalidAstIndex};
    size_t                    extentY{kInvalidAstIndex};
    bool                      hasSize{false};
    size_t                    sizeExpr{kInvalidAstIndex};
    bool                      hasUsage{false};
    HeapVector<AstIdentifier> usages;
    SourceSpan                span;
};

struct AstHistoryResDecl
{
    AstIdentifier             name;
    bool                      hasFormat{false};
    AstFormatExpr             format;
    bool                      hasExtent{false};
    size_t                    extentX{kInvalidAstIndex};
    size_t                    extentY{kInvalidAstIndex};
    bool                      hasUsage{false};
    HeapVector<AstIdentifier> usages;
    bool                      hasInvalid{false};
    AstSourceExpr             invalidSource;
    SourceSpan                span;
};

struct AstVersionDecl
{
    AstIdentifier  name;
    AstResourceRef previous;
    SourceSpan     span;
};

enum class AstBindValueKind : uint8_t
{
    eInvalid = 0,
    eResourceRef,
    eSamplerName,
    eCombinedSamplerTexture,
    eExpr
};

struct AstBindStmt
{
    ProgramBindingKind kind{ProgramBindingKind::eStorageBuffer};
    SourceSpan         kindSpan;
    AstStringLiteral   glslName;
    AstBindValueKind   valueKind{AstBindValueKind::eInvalid};
    AstResourceRef     resourceRef;
    AstStringLiteral   samplerName;
    size_t             exprIdx{kInvalidAstIndex};
    bool               fullWrite{false};
    SourceSpan         fullWriteSpan;
    SourceSpan         span;
};

struct AstDispatchStmt
{
    size_t     groupX{kInvalidAstIndex};
    size_t     groupY{kInvalidAstIndex};
    size_t     groupZ{kInvalidAstIndex};
    bool       hasWorkgroup{false};
    size_t     workgroupX{kInvalidAstIndex};
    size_t     workgroupY{kInvalidAstIndex};
    size_t     workgroupZ{kInvalidAstIndex};
    SourceSpan span;
};

struct AstCopyBufferStmt
{
    AstResourceRef src;
    AstResourceRef dst;
    size_t         srcOffset{kInvalidAstIndex};
    size_t         dstOffset{kInvalidAstIndex};
    size_t         size{kInvalidAstIndex};
    SourceSpan     span;
};

struct AstCopyTextureStmt
{
    AstResourceRef src;
    AstResourceRef dst;
    SourceSpan     span;
};

struct AstColorAttachStmt
{
    uint32_t       slot{0u};
    SourceSpan     slotSpan;
    AstResourceRef target;
    AstIdentifier  loadOp;
    AstIdentifier  storeOp;
    bool           fullWrite{false};
    SourceSpan     fullWriteSpan;
    SourceSpan     span;
};

struct AstViewportStmt
{
    size_t     x{kInvalidAstIndex};
    size_t     y{kInvalidAstIndex};
    size_t     w{kInvalidAstIndex};
    size_t     h{kInvalidAstIndex};
    SourceSpan span;
};

enum class AstPassKind : uint8_t
{
    eCompute = 0,
    eTransfer,
    eRaster
};

struct AstPassDecl
{
    AstIdentifier                  name;
    AstPassKind                    kind{AstPassKind::eCompute};
    SourceSpan                     kindSpan;
    bool                           hasProgram{false};
    AstStringLiteral               program;
    uint32_t                       programCount{0u};
    bool                           allowCulling{false};
    SourceSpan                     allowCullingSpan;
    bool                           neverCull{false};
    SourceSpan                     neverCullSpan;
    HeapVector<AstBindStmt>        binds;
    HeapVector<AstDispatchStmt>    dispatches;
    HeapVector<AstCopyBufferStmt>  copyBuffers;
    HeapVector<AstCopyTextureStmt> copyTextures;
    HeapVector<AstColorAttachStmt> colorAttachments;
    HeapVector<AstViewportStmt>    viewports;
    bool                           hasDrawFullscreen{false};
    SourceSpan                     drawFullscreenSpan;
    SourceSpan                     span;
};

struct AstPassOutput
{
    AstIdentifier  outputName;
    AstResourceRef resourceRef;
    SourceSpan     span;
};

struct AstPipelineDecl
{
    AstIdentifier                 name;
    HeapVector<AstPortDecl>       inputs;
    HeapVector<AstRequiresDecl>   requiresDecls;
    HeapVector<AstStepDecl>       steps;
    HeapVector<AstPipelineResult> results;
    SourceSpan                    span;
};

struct AstFeatureDecl
{
    AstIdentifier                   name;
    HeapVector<AstPortDecl>         inputs;
    HeapVector<AstPortDecl>         outputs;
    HeapVector<AstSettingDecl>      settings;
    HeapVector<AstRequiresDecl>     requiresDecls;
    bool                            allowCulling{false};
    SourceSpan                      allowCullingSpan;
    bool                            hasPassBody{false};
    HeapVector<AstStepDecl>         steps;
    HeapVector<AstSubgraphResult>   results;
    HeapVector<AstExprNode>         exprNodes;
    HeapVector<AstImportResDecl>    importResources;
    HeapVector<AstTransientResDecl> transientResources;
    HeapVector<AstHistoryResDecl>   historyResources;
    HeapVector<AstVersionDecl>      versions;
    HeapVector<AstPassDecl>         passes;
    HeapVector<AstPassOutput>       passOutputs;
    SourceSpan                      span;
};

struct AstModule
{
    std::string                 filePath;
    HeapVector<AstImportDecl>   imports;
    HeapVector<AstPipelineDecl> pipelines;
    HeapVector<AstFeatureDecl>  features;
};
} // namespace zen::zrl::detail
