#pragma once

#include "ZenRenderLang/Diagnostics.h"
#include "ZenFoundation/Templates/HeapVector.h"
#include <cstdint>
#include <string>

namespace zen::zrl::detail
{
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
    AstIdentifier                 name;
    HeapVector<AstPortDecl>       inputs;
    HeapVector<AstPortDecl>       outputs;
    HeapVector<AstSettingDecl>    settings;
    HeapVector<AstRequiresDecl>   requiresDecls;
    bool                          allowCulling{false};
    SourceSpan                    allowCullingSpan;
    bool                          hasPassBody{false};
    HeapVector<AstStepDecl>       steps;
    HeapVector<AstSubgraphResult> results;
    SourceSpan                    span;
};

struct AstModule
{
    std::string                 filePath;
    HeapVector<AstImportDecl>   imports;
    HeapVector<AstPipelineDecl> pipelines;
    HeapVector<AstFeatureDecl>  features;
};
} // namespace zen::zrl::detail
