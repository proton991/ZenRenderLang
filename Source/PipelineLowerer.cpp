#include "PipelineLowerer.h"
#include "AuthoredFeature.h"
#include "FormatNames.h"
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <typeindex>
#include <utility>

namespace zen::zrl::detail
{
namespace
{
struct NamedSpan
{
    std::string name;
    SourceSpan  span;
    SourceSpan  detailSpan;
    std::string sourceText;
    SourceSpan  originSpan;
    std::string originNote;
};

struct ResultSpan
{
    std::string stepName;
    std::string pinName;
    SourceSpan  span;
};

struct StepSourceMap
{
    std::string           stepName;
    std::string           loweredSubgraphType;
    SourceSpan            stepSpan;
    SourceSpan            typeSpan;
    SourceSpan            gateSpan;
    HeapVector<NamedSpan> inputPins;
    HeapVector<NamedSpan> bypassPins;
    HeapVector<NamedSpan> settings;
};

struct SubgraphSourceMap
{
    std::string               subgraphName;
    std::string               sourceFeatureName;
    SourceSpan                featureSpan;
    HeapVector<NamedSpan>     inputs;
    HeapVector<NamedSpan>     outputs;
    HeapVector<NamedSpan>     settings;
    HeapVector<StepSourceMap> steps;
    HeapVector<NamedSpan>     results;
};

struct PipelineSourceMap
{
    std::string                   pipelineName;
    SourceSpan                    pipelineSpan;
    HeapVector<NamedSpan>         inputs;
    HeapVector<NamedSpan>         capabilities;
    HeapVector<StepSourceMap>     steps;
    HeapVector<ResultSpan>        results;
    HeapVector<SubgraphSourceMap> subgraphs;
};

void AddUniqueString(HeapVector<std::string>& items, std::string_view value)
{
    bool found = false;
    for (const std::string& item : items)
    {
        if (item == value)
        {
            found = true;
            break;
        }
    }
    if (!found)
    {
        items.push_back(std::string(value));
    }
}

std::string FormatAstSourceText(const AstSourceExpr& expr)
{
    std::string text;
    if (expr.hasSecond)
    {
        text.assign(expr.first.name);
        text.push_back('.');
        text.append(expr.second.name);
    }
    else
    {
        text.push_back('.');
        text.append(expr.first.name);
    }
    return text;
}

const NamedSpan* FindNamedSpan(const HeapVector<NamedSpan>& items, std::string_view name)
{
    const NamedSpan* found = nullptr;
    for (const NamedSpan& item : items)
    {
        if (item.name == name)
        {
            found = &item;
            break;
        }
    }
    return found;
}

const StepSourceMap* FindStepInList(const HeapVector<StepSourceMap>& steps, std::string_view stepName)
{
    const StepSourceMap* found = nullptr;
    for (const StepSourceMap& step : steps)
    {
        if (step.stepName == stepName)
        {
            found = &step;
            break;
        }
    }
    return found;
}

const SubgraphSourceMap* FindSubgraphMap(const PipelineSourceMap& map, std::string_view subgraphName)
{
    const SubgraphSourceMap* found = nullptr;
    for (const SubgraphSourceMap& sub : map.subgraphs)
    {
        if (sub.subgraphName == subgraphName)
        {
            found = &sub;
            break;
        }
    }
    return found;
}

const ResultSpan* FindResultSpan(const PipelineSourceMap& map, std::string_view stepName, std::string_view pinName)
{
    const ResultSpan* found = nullptr;
    for (const ResultSpan& res : map.results)
    {
        if (res.stepName == stepName && res.pinName == pinName)
        {
            found = &res;
            break;
        }
    }
    return found;
}

const rc::RenderParameter* FindParameterByName(const HeapVector<rc::RenderParameter>& params, std::string_view name)
{
    const rc::RenderParameter* found = nullptr;
    const NameID               id(name);
    for (const rc::RenderParameter& param : params)
    {
        if (param.name == id)
        {
            found = &param;
            break;
        }
    }
    return found;
}

rc::RenderSource ToRenderSource(const AstSourceExpr& expr)
{
    rc::RenderSource source;
    if (expr.hasSecond)
    {
        source.instance = NameID(expr.first.name);
        source.port     = NameID(expr.second.name);
    }
    else
    {
        source.port = NameID(expr.first.name);
    }
    return source;
}

bool ConvertSettingLiteralByVariant(const AstLiteral&                                  lit,
                                    const std::variant<bool, uint32_t, float, NameID>& prototype,
                                    std::string_view                                   featurePath,
                                    std::string_view                                   settingName,
                                    DiagnosticSink&                                    sink,
                                    std::variant<bool, uint32_t, float, NameID>&       outValue)
{
    bool ok = false;
    if (!lit.valid || lit.kind == AstLiteralKind::eInvalid)
    {
        sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                       "Invalid literal for setting '" + std::string(settingName) + "'", featurePath, settingName);
    }
    else if (std::holds_alternative<bool>(prototype))
    {
        if (lit.kind == AstLiteralKind::eBool)
        {
            outValue = lit.boolValue;
            ok       = true;
        }
        else
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                           "Expected 'bool' literal for setting '" + std::string(settingName) + "'", featurePath, settingName);
        }
    }
    else if (std::holds_alternative<uint32_t>(prototype))
    {
        if (lit.kind == AstLiteralKind::eUInt32 && !lit.isNegative)
        {
            outValue = lit.uintValue;
            ok       = true;
        }
        else
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                           "Expected non-negative 'uint32' literal for setting '" + std::string(settingName) + "'", featurePath,
                           settingName);
        }
    }
    else if (std::holds_alternative<float>(prototype))
    {
        if (lit.kind == AstLiteralKind::eFloat)
        {
            if (std::isfinite(lit.floatValue))
            {
                outValue = lit.floatValue;
                ok       = true;
            }
            else
            {
                sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                               "Non-finite float literal for setting '" + std::string(settingName) + "'", featurePath,
                               settingName);
            }
        }
        else if (lit.kind == AstLiteralKind::eUInt32)
        {
            const float converted = static_cast<float>(lit.uintValue);
            const bool  exact     = std::isfinite(converted) && static_cast<uint32_t>(converted) == lit.uintValue;
            if (exact)
            {
                outValue = lit.isNegative ? -converted : converted;
                ok       = true;
            }
            else
            {
                sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                               "Integer literal narrows when converted to 'float' for setting '" + std::string(settingName)
                                   + "'",
                               featurePath, settingName);
            }
        }
        else
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                           "Expected finite numeric literal for 'float' setting '" + std::string(settingName) + "'",
                           featurePath, settingName);
        }
    }
    else if (std::holds_alternative<NameID>(prototype))
    {
        if (lit.kind == AstLiteralKind::eString)
        {
            outValue = NameID(lit.stringValue);
            ok       = true;
        }
        else
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                           "Expected string literal for 'name' setting '" + std::string(settingName) + "'", featurePath,
                           settingName);
        }
    }
    return ok;
}

bool LowerPortDecl(const AstPortDecl&               port,
                   bool                             allowResourcePorts,
                   const rc::RenderFeatureRegistry& hostRegistry,
                   std::string_view                 scopePath,
                   DiagnosticSink&                  sink,
                   rc::RenderPort&                  outPort)
{
    bool ok = false;
    outPort = rc::RenderPort{};

    if (port.type.baseType == "texture")
    {
        if (!allowResourcePorts)
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.span,
                           "Pipeline input '" + port.name.name + "' cannot use build-scoped type 'texture'", scopePath,
                           port.name.name);
        }
        else if (port.type.hasFormatParam)
        {
            DataFormat format = DataFormat::eUndefined;
            if (!ParseDataFormatName(port.type.formatParam, format))
            {
                sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.formatSpan,
                               "Unknown or unsupported texture format '" + port.type.formatParam + "' for port '"
                                   + port.name.name + "'",
                               scopePath, port.name.name);
            }
            else
            {
                outPort = rc::RenderPort::Texture(NameID(port.name.name), format);
                ok      = true;
            }
        }
        else
        {
            outPort = rc::RenderPort::Texture(NameID(port.name.name), DataFormat::eUndefined);
            ok      = true;
        }
    }
    else if (port.type.hasFormatParam)
    {
        sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.formatSpan,
                       "Format parameter is only valid on 'texture' ports, not '" + port.type.baseType + "' port '"
                           + port.name.name + "'",
                       scopePath, port.name.name);
    }
    else if (port.type.baseType == "buffer")
    {
        if (!allowResourcePorts)
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.span,
                           "Pipeline input '" + port.name.name + "' cannot use build-scoped type 'buffer'", scopePath,
                           port.name.name);
        }
        else
        {
            outPort = rc::RenderPort::Buffer(NameID(port.name.name));
            ok      = true;
        }
    }
    else
    {
        const std::type_index resolvedType = hostRegistry.HostType(NameID(port.type.baseType));
        if (resolvedType == std::type_index(typeid(void)))
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.span,
                           "Unregistered host type '" + port.type.baseType + "' for port '" + port.name.name + "'", scopePath,
                           port.name.name);
        }
        else
        {
            outPort.name   = NameID(port.name.name);
            outPort.type   = resolvedType;
            outPort.format = DataFormat::eUndefined;
            ok             = true;
        }
    }
    return ok;
}

bool LowerSettingDecl(const AstSettingDecl& setting,
                      std::string_view      featurePath,
                      DiagnosticSink&       sink,
                      rc::RenderParameter&  outParam)
{
    bool ok  = false;
    outParam = rc::RenderParameter{};

    std::variant<bool, uint32_t, float, NameID> prototype;
    bool                                        validScalar = true;
    if (setting.scalarType == "bool")
    {
        prototype = false;
    }
    else if (setting.scalarType == "uint32")
    {
        prototype = uint32_t(0u);
    }
    else if (setting.scalarType == "float")
    {
        prototype = 0.0f;
    }
    else if (setting.scalarType == "name")
    {
        prototype = NameID{};
    }
    else
    {
        validScalar = false;
        sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", setting.scalarTypeSpan,
                       "Unsupported setting scalar type '" + setting.scalarType + "'", featurePath, setting.name.name);
    }

    if (validScalar
        && ConvertSettingLiteralByVariant(setting.defaultValue, prototype, featurePath, setting.name.name, sink,
                                          outParam.value))
    {
        outParam.name = NameID(setting.name.name);
        ok            = true;

        if (setting.range.present)
        {
            std::variant<bool, uint32_t, float, NameID> minVal;
            std::variant<bool, uint32_t, float, NameID> maxVal;
            const bool                                  minOk =
                ConvertSettingLiteralByVariant(setting.range.minValue, prototype, featurePath, setting.name.name, sink, minVal);
            const bool maxOk =
                ConvertSettingLiteralByVariant(setting.range.maxValue, prototype, featurePath, setting.name.name, sink, maxVal);
            if (minOk && maxOk)
            {
                if (const uint32_t* minU = std::get_if<uint32_t>(&minVal))
                {
                    outParam.minimum = static_cast<double>(*minU);
                    outParam.maximum = static_cast<double>(std::get<uint32_t>(maxVal));
                }
                else if (const float* minF = std::get_if<float>(&minVal))
                {
                    outParam.minimum = static_cast<double>(*minF);
                    outParam.maximum = static_cast<double>(std::get<float>(maxVal));
                }
            }
            else
            {
                ok = false;
            }
        }
    }
    return ok;
}

std::string_view ExtractQuotedAfterSubstring(std::string_view text, std::string_view marker)
{
    std::string_view extracted;
    const size_t     pos = text.find(marker);
    if (pos != std::string_view::npos)
    {
        const std::string_view rest  = text.substr(pos + marker.size());
        const size_t           close = rest.find('\'');
        if (close != std::string_view::npos)
        {
            extracted = rest.substr(0u, close);
        }
    }
    return extracted;
}

void AppendBreadcrumbNotes(Diagnostic& diag, const HeapVector<DiagnosticNote>& breadcrumbs)
{
    for (const DiagnosticNote& note : breadcrumbs)
    {
        diag.notes.push_back(note);
    }
}

Diagnostic MapNativeValidationDiagnostic(const rc::RenderDiagnostic& nativeDiag, const PipelineSourceMap& map)
{
    Diagnostic diag;
    diag.phase                 = DiagnosticPhase::eValidate;
    diag.severity              = DiagnosticSeverity::eError;
    diag.id                    = "ZRL6001";
    diag.featurePath           = nativeDiag.instance.IsNone() ? std::string() : std::string(nativeDiag.instance.CStr());
    diag.pin                   = nativeDiag.port.IsNone() ? std::string() : std::string(nativeDiag.port.CStr());
    diag.message               = nativeDiag.message;

    const std::string_view msg = nativeDiag.message;
    bool                   exactLocationFound = false;

    if (diag.featurePath.empty())
    {
        if (!diag.pin.empty())
        {
            const NamedSpan* inputSpan = FindNamedSpan(map.inputs, diag.pin);
            if (inputSpan != nullptr)
            {
                diag.location      = inputSpan->span;
                exactLocationFound = true;
            }
        }
        if (!exactLocationFound)
        {
            const std::string_view missingCap = ExtractQuotedAfterSubstring(msg, "Missing capability '");
            if (!missingCap.empty())
            {
                const NamedSpan* capSpan = FindNamedSpan(map.capabilities, missingCap);
                if (capSpan != nullptr)
                {
                    diag.location      = capSpan->span;
                    exactLocationFound = true;
                    if (!capSpan->originNote.empty())
                    {
                        DiagnosticNote note;
                        note.location = capSpan->originSpan;
                        note.message  = capSpan->originNote;
                        diag.notes.push_back(std::move(note));
                    }
                }
            }
        }
        if (!exactLocationFound)
        {
            diag.location = map.pipelineSpan;
            DiagnosticNote note;
            note.location = map.pipelineSpan;
            note.message  = "Validation error has no unique pin-level source location; anchored to containing pipeline '"
                          + map.pipelineName + "'";
            diag.notes.push_back(std::move(note));
        }
    }
    else
    {
        // Walk potentially nested "Outer/Inner/Leaf" instance path through root and lowered subgraphs.
        const HeapVector<StepSourceMap>* currentSteps = &map.steps;
        const StepSourceMap*             resolvedStep = nullptr;
        const SubgraphSourceMap*         resolvedSub  = nullptr;
        HeapVector<DiagnosticNote>       breadcrumbs;

        size_t cursor      = 0u;
        bool   walkMatched = true;
        while (cursor <= diag.featurePath.size())
        {
            const size_t           slash = diag.featurePath.find('/', cursor);
            const std::string_view seg   = (slash == std::string::npos)
                                             ? std::string_view(diag.featurePath).substr(cursor)
                                             : std::string_view(diag.featurePath).substr(cursor, slash - cursor);
            const StepSourceMap*   found = currentSteps != nullptr ? FindStepInList(*currentSteps, seg) : nullptr;
            if (found == nullptr)
            {
                walkMatched = false;
                break;
            }

            resolvedStep = found;
            resolvedSub  = found->loweredSubgraphType.empty() ? nullptr : FindSubgraphMap(map, found->loweredSubgraphType);

            if (slash == std::string::npos)
            {
                break;
            }

            DiagnosticNote crumb;
            crumb.location = found->stepSpan;
            crumb.message  = "In subgraph instance '" + found->stepName + "'"
                           + (resolvedSub != nullptr ? (" (feature '" + resolvedSub->sourceFeatureName + "')") : std::string())
                           + " instantiated here";
            breadcrumbs.push_back(std::move(crumb));

            currentSteps = resolvedSub != nullptr ? &resolvedSub->steps : nullptr;
            cursor       = slash + 1u;
        }

        if (walkMatched && resolvedStep != nullptr)
        {
            const bool isNested = !breadcrumbs.empty();
            if (!diag.pin.empty())
            {
                if (!isNested && msg.find("result") != std::string_view::npos)
                {
                    const ResultSpan* resSpan = FindResultSpan(map, diag.featurePath, diag.pin);
                    if (resSpan != nullptr)
                    {
                        diag.location      = resSpan->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound && msg.find("Parameter") != std::string_view::npos)
                {
                    const NamedSpan* settingSpan = FindNamedSpan(resolvedStep->settings, diag.pin);
                    if (settingSpan != nullptr)
                    {
                        diag.location      = settingSpan->detailSpan.line != 0u ? settingSpan->detailSpan : settingSpan->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound && msg.find("Invalid bool gate") != std::string_view::npos)
                {
                    diag.location      = resolvedStep->gateSpan.line != 0u ? resolvedStep->gateSpan : resolvedStep->stepSpan;
                    exactLocationFound = true;
                }
                if (!exactLocationFound && msg.find("Bypass") != std::string_view::npos)
                {
                    const NamedSpan* bypassSpan = FindNamedSpan(resolvedStep->bypassPins, diag.pin);
                    if (bypassSpan != nullptr)
                    {
                        diag.location      = bypassSpan->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound && resolvedSub != nullptr)
                {
                    // Disambiguate subgraph output `result pin = ...;` vs step input/bypass `pin = ...;`.
                    const NamedSpan*       subRes    = FindNamedSpan(resolvedSub->results, diag.pin);
                    const NamedSpan*       stepIn    = FindNamedSpan(resolvedStep->inputPins, diag.pin);
                    const NamedSpan*       stepByp   = FindNamedSpan(resolvedStep->bypassPins, diag.pin);
                    const std::string_view quotedSrc = ExtractQuotedAfterSubstring(msg, "source '");

                    if (subRes != nullptr
                        && ((stepIn == nullptr && stepByp == nullptr)
                            || (!quotedSrc.empty() && subRes->sourceText == quotedSrc)))
                    {
                        diag.location      = subRes->span;
                        exactLocationFound = true;

                        DiagnosticNote instNote;
                        instNote.location = resolvedStep->stepSpan;
                        instNote.message  = "In subgraph instance '" + resolvedStep->stepName + "' (feature '"
                                          + resolvedSub->sourceFeatureName + "') instantiated here";
                        breadcrumbs.push_back(std::move(instNote));
                    }
                }
                if (!exactLocationFound)
                {
                    const NamedSpan* inputPin = FindNamedSpan(resolvedStep->inputPins, diag.pin);
                    if (inputPin != nullptr)
                    {
                        diag.location      = inputPin->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound)
                {
                    const NamedSpan* bypassPin = FindNamedSpan(resolvedStep->bypassPins, diag.pin);
                    if (bypassPin != nullptr)
                    {
                        diag.location      = bypassPin->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound)
                {
                    const NamedSpan* settingPin = FindNamedSpan(resolvedStep->settings, diag.pin);
                    if (settingPin != nullptr)
                    {
                        diag.location      = settingPin->detailSpan.line != 0u ? settingPin->detailSpan : settingPin->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound && resolvedSub != nullptr)
                {
                    const NamedSpan* subRes = FindNamedSpan(resolvedSub->results, diag.pin);
                    if (subRes != nullptr)
                    {
                        diag.location      = subRes->span;
                        exactLocationFound = true;
                        DiagnosticNote instNote;
                        instNote.location = resolvedStep->stepSpan;
                        instNote.message  = "In subgraph instance '" + resolvedStep->stepName + "' (feature '"
                                          + resolvedSub->sourceFeatureName + "') instantiated here";
                        breadcrumbs.push_back(std::move(instNote));
                    }
                }
                if (!exactLocationFound && !isNested)
                {
                    const ResultSpan* resSpan = FindResultSpan(map, diag.featurePath, diag.pin);
                    if (resSpan != nullptr)
                    {
                        diag.location      = resSpan->span;
                        exactLocationFound = true;
                    }
                }
            }
            else if (msg.starts_with("Missing capability '") || msg.starts_with("Unknown feature '"))
            {
                diag.location      = resolvedStep->typeSpan;
                exactLocationFound = true;
            }

            if (!exactLocationFound)
            {
                diag.location = resolvedStep->stepSpan;
                DiagnosticNote note;
                note.location = resolvedStep->stepSpan;
                note.message  = "No explicit binding exists for '" + diag.featurePath
                              + (diag.pin.empty() ? std::string() : ("." + diag.pin))
                              + "'; anchored to containing step declaration";
                diag.notes.push_back(std::move(note));
            }
            AppendBreadcrumbNotes(diag, breadcrumbs);
        }
        else
        {
            const SubgraphSourceMap* subMap = FindSubgraphMap(map, diag.featurePath);
            if (subMap != nullptr)
            {
                diag.location = subMap->featureSpan;
            }
            else
            {
                const ResultSpan* resSpan = !diag.pin.empty() ? FindResultSpan(map, diag.featurePath, diag.pin) : nullptr;
                if (resSpan != nullptr)
                {
                    diag.location = resSpan->span;
                }
                else
                {
                    diag.location = map.pipelineSpan;
                    DiagnosticNote note;
                    note.location = map.pipelineSpan;
                    note.message  = "Validation error anchored to containing pipeline '" + map.pipelineName + "'";
                    diag.notes.push_back(std::move(note));
                }
            }
        }
    }

    return diag;
}

class LowererState
{
public:
    LowererState(const LoadedProgram&             program,
                 const ProgramResolution&         resolution,
                 const rc::RenderFeatureRegistry& hostRegistry,
                 const HostContract&              hostContract,
                 size_t                           maxNameLength,
                 DiagnosticSink&                  sink,
                 rc::RenderPipeline&              candidate,
                 PipelineSourceMap&               sourceMap,
                 LoweredArtifacts&                artifacts) :
        m_program(program),
        m_resolution(resolution),
        m_hostRegistry(hostRegistry),
        m_hostContract(hostContract),
        m_maxNameLength(maxNameLength),
        m_sink(sink),
        m_candidate(candidate),
        m_sourceMap(sourceMap),
        m_artifacts(artifacts)
    {}

    bool LowerStep(size_t                                 moduleIndex,
                   const AstStepDecl&                     step,
                   std::string_view                       parentPath,
                   const HeapVector<rc::RenderParameter>* enclosingDefaults,
                   rc::RenderStep&                        outStep,
                   StepSourceMap&                         outStepMap)
    {
        bool        ok = false;
        std::string stepPath;
        if (!parentPath.empty())
        {
            stepPath.assign(parentPath);
            stepPath.push_back('/');
        }
        stepPath.append(step.name.name);

        const FeatureRef                       zrlRef = m_resolution.ResolveFeature(m_program, moduleIndex, step.featureType);
        NameID                                 targetTypeName;
        std::string                            loweredSubgraphName;
        const HeapVector<rc::RenderParameter>* targetDefaults = nullptr;
        bool                                   targetResolved = false;

        if (zrlRef.IsValid())
        {
            const AstFeatureDecl& zrlFeat = m_program.modules[zrlRef.moduleIndex].features[zrlRef.featureIndex];
            if (zrlFeat.hasPassBody)
            {
                const size_t authIdx = EnsureAuthoredFeatureRegistered(zrlRef, step.span);
                if (authIdx != static_cast<size_t>(-1))
                {
                    const NameID                 regName(m_authoredRecords[authIdx].registeredName);
                    const rc::RenderFeatureType* regType = m_candidate.registry.Find(regName);
                    if (regType != nullptr)
                    {
                        targetTypeName = regType->name;
                        targetDefaults = &regType->defaults;
                        targetResolved = true;
                    }
                }
            }
            else
            {
                const size_t subIdx = EnsureSubgraphLowered(zrlRef, step.span);
                if (subIdx != static_cast<size_t>(-1))
                {
                    const rc::RenderSubgraph& loweredSub = m_candidate.subgraphs[subIdx];
                    targetTypeName                       = loweredSub.name;
                    loweredSubgraphName                  = loweredSub.name.CStr();
                    targetDefaults                       = &loweredSub.defaults;
                    targetResolved                       = true;
                }
            }
        }
        else
        {
            const rc::RenderFeatureType* nativeType = m_hostRegistry.Find(NameID(step.featureType.name));
            if (nativeType == nullptr)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4007", step.featureType.span,
                                 "Unknown native feature '" + step.featureType.name + "' at step '" + stepPath + "'", stepPath);
            }
            else
            {
                targetTypeName = nativeType->name;
                targetDefaults = &nativeType->defaults;
                targetResolved = true;
            }
        }

        if (targetResolved)
        {
            outStep      = rc::RenderStep{};
            outStep.name = NameID(step.name.name);
            outStep.type = targetTypeName;
            if (step.gateKind == AstStepGateKind::eWhen)
            {
                outStep.enabledBy = NameID(step.gateInput.name);
            }
            else if (step.gateKind == AstStepGateKind::eDisabled)
            {
                outStep.disabled = true;
            }

            outStepMap                     = StepSourceMap{};
            outStepMap.stepName            = step.name.name;
            outStepMap.loweredSubgraphType = std::move(loweredSubgraphName);
            outStepMap.stepSpan            = step.span;
            outStepMap.typeSpan            = step.featureType.span;
            outStepMap.gateSpan            = step.gateSpan;

            for (const AstPinBinding& binding : step.pinBindings)
            {
                rc::RenderConnection conn;
                conn.name   = NameID(binding.pin.name);
                conn.source = ToRenderSource(binding.source);
                outStep.inputs.push_back(conn);

                NamedSpan pinSpan;
                pinSpan.name       = binding.pin.name;
                pinSpan.span       = binding.span;
                pinSpan.detailSpan = binding.source.span;
                pinSpan.sourceText = FormatAstSourceText(binding.source);
                outStepMap.inputPins.push_back(std::move(pinSpan));
            }

            for (const AstBypassBlock& bypass : step.bypassBlocks)
            {
                for (const AstPinBinding& binding : bypass.bindings)
                {
                    rc::RenderConnection conn;
                    conn.name   = NameID(binding.pin.name);
                    conn.source = ToRenderSource(binding.source);
                    outStep.bypass.push_back(conn);

                    NamedSpan bypassSpan;
                    bypassSpan.name       = binding.pin.name;
                    bypassSpan.span       = binding.span;
                    bypassSpan.detailSpan = binding.source.span;
                    bypassSpan.sourceText = FormatAstSourceText(binding.source);
                    outStepMap.bypassPins.push_back(std::move(bypassSpan));
                }
            }

            for (const AstSettingAssign& assign : step.settingAssigns)
            {
                const rc::RenderParameter* expectedParam = FindParameterByName(*targetDefaults, assign.name.name);
                if (expectedParam == nullptr)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4008", assign.name.span,
                                     "Feature '" + std::string(targetTypeName.CStr()) + "' has no setting named '"
                                         + assign.name.name + "'",
                                     stepPath, assign.name.name);
                }
                else if (assign.isExposed)
                {
                    rc::RenderParameter loweredParam;
                    loweredParam.name    = NameID(assign.name.name);
                    loweredParam.exposed = NameID(assign.exposedName.name);
                    loweredParam.value   = expectedParam->value;
                    if (enclosingDefaults != nullptr)
                    {
                        const rc::RenderParameter* outerParam =
                            FindParameterByName(*enclosingDefaults, assign.exposedName.name);
                        if (outerParam != nullptr)
                        {
                            loweredParam.value = outerParam->value;
                        }
                    }
                    outStep.parameters.push_back(std::move(loweredParam));

                    NamedSpan settingSpan;
                    settingSpan.name       = assign.name.name;
                    settingSpan.span       = assign.span;
                    settingSpan.detailSpan = assign.exposedName.span;
                    outStepMap.settings.push_back(std::move(settingSpan));
                }
                else
                {
                    rc::RenderParameter loweredParam;
                    loweredParam.name = NameID(assign.name.name);
                    if (ConvertSettingLiteralByVariant(assign.value, expectedParam->value, stepPath, assign.name.name, m_sink,
                                                       loweredParam.value))
                    {
                        outStep.parameters.push_back(std::move(loweredParam));

                        NamedSpan settingSpan;
                        settingSpan.name       = assign.name.name;
                        settingSpan.span       = assign.span;
                        settingSpan.detailSpan = assign.value.span;
                        outStepMap.settings.push_back(std::move(settingSpan));
                    }
                }
            }

            ok = true;
        }
        return ok;
    }

    void AddCapability(std::string_view  capName,
                       const SourceSpan& span,
                       const SourceSpan& originSpan = {},
                       std::string       originNote = {})
    {
        const NameID capId(capName);
        bool         exists = false;
        for (const NameID existing : m_candidate.capabilities)
        {
            if (existing == capId)
            {
                exists = true;
                break;
            }
        }
        if (!exists)
        {
            m_candidate.capabilities.push_back(capId);
            NamedSpan capEntry;
            capEntry.name       = std::string(capName);
            capEntry.span       = span;
            capEntry.originSpan = originSpan;
            capEntry.originNote = std::move(originNote);
            m_sourceMap.capabilities.push_back(std::move(capEntry));
        }
    }

    size_t EnsureAuthoredFeatureRegistered(const FeatureRef& ref, const SourceSpan& instantiationSpan)
    {
        size_t resultIndex   = static_cast<size_t>(-1);
        bool   alreadyExists = false;
        for (size_t i = 0u; i < m_authoredRecords.size(); ++i)
        {
            if (m_authoredRecords[i].ref == ref)
            {
                resultIndex   = i;
                alreadyExists = true;
                break;
            }
        }

        if (!alreadyExists && !m_sink.ShouldStop())
        {
            const AstFeatureDecl& feat = m_program.modules[ref.moduleIndex].features[ref.featureIndex];
            std::string           registeredName;
            if (!AllocateUniqueSubgraphName(feat.name.name, registeredName))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL0007", feat.name.span,
                                 "Unable to allocate unique feature name within configured name length limit for feature '"
                                     + feat.name.name + "'",
                                 feat.name.name);
            }
            else
            {
                CompiledAuthoredFeature compiled;
                if (CompileAuthoredFeature(feat, registeredName, m_hostRegistry, m_hostContract, m_sink, compiled))
                {
                    if (!m_candidate.registry.Register(std::move(compiled.featureType)))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5017", feat.name.span,
                                         "Failed to register compiled authored feature '" + registeredName
                                             + "' in candidate RenderFeatureRegistry",
                                         feat.name.name);
                    }
                    else
                    {
                        for (const AstRequiresDecl& req : feat.requiresDecls)
                        {
                            for (const AstIdentifier& cap : req.capabilities)
                            {
                                AddCapability(cap.name, cap.span, instantiationSpan,
                                              "Required by authored feature '" + feat.name.name + "'");
                            }
                        }

                        m_artifacts.hasAuthoredFeatures = true;
                        AddUniqueString(m_artifacts.authoredFeatures, registeredName);
                        for (const std::string& prog : compiled.requiredPrograms)
                        {
                            AddUniqueString(m_artifacts.requiredPrograms, prog);
                        }
                        for (const std::string& note : compiled.deferredChecks)
                        {
                            AddUniqueString(m_artifacts.deferredChecks, note);
                        }

                        LoweredAuthoredRecord rec;
                        rec.ref              = ref;
                        rec.registeredName   = std::move(registeredName);
                        rec.outputProvenance = std::move(compiled.outputProvenance);
                        resultIndex          = m_authoredRecords.size();
                        m_authoredRecords.push_back(std::move(rec));
                    }
                }
            }
        }
        return resultIndex;
    }

    void ValidateRootResultsNotTransient()
    {
        for (size_t i = 0u; i < m_candidate.results.size(); ++i)
        {
            const rc::RenderSource& res = m_candidate.results[i];
            std::string             transientResName;
            std::string             transientFeatureName;
            if (ResolvesToTransientOutput(m_candidate.steps, res, transientResName, transientFeatureName, 0u))
            {
                const SourceSpan span =
                    (i < m_sourceMap.results.size()) ? m_sourceMap.results[i].span : m_sourceMap.pipelineSpan;
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5027", span,
                                 "Pipeline root result '" + std::string(res.instance.CStr()) + "."
                                     + std::string(res.port.CStr()) + "' resolves to transient resource '" + transientResName
                                     + "' in authored feature '" + transientFeatureName
                                     + "'; root results must publish the final explicit write of an imported resource",
                                 res.instance.CStr(), res.port.CStr());
            }
        }
    }

private:
    struct LoweredSubgraphRecord
    {
        FeatureRef  ref;
        size_t      subgraphIndex{static_cast<size_t>(-1)};
        std::string loweredName;
    };

    struct LoweredAuthoredRecord
    {
        FeatureRef                           ref;
        std::string                          registeredName;
        HeapVector<AuthoredOutputProvenance> outputProvenance;
    };

    const LoweredAuthoredRecord* FindAuthoredByTypeName(NameID typeName) const
    {
        const LoweredAuthoredRecord* found = nullptr;
        for (const LoweredAuthoredRecord& rec : m_authoredRecords)
        {
            if (std::string_view(typeName.CStr()) == rec.registeredName)
            {
                found = &rec;
                break;
            }
        }
        return found;
    }

    const rc::RenderSubgraph* FindSubgraphByTypeName(NameID typeName) const
    {
        const rc::RenderSubgraph* found = nullptr;
        for (const rc::RenderSubgraph& sub : m_candidate.subgraphs)
        {
            if (sub.name == typeName)
            {
                found = &sub;
                break;
            }
        }
        return found;
    }

    bool ResolvesToTransientOutput(const HeapVector<rc::RenderStep>& steps,
                                   const rc::RenderSource&           source,
                                   std::string&                      outResName,
                                   std::string&                      outFeatureName,
                                   uint32_t                          depth) const
    {
        bool isTransient = false;
        if (depth < 64u && !source.instance.IsNone())
        {
            const rc::RenderStep* producerStep = nullptr;
            for (const rc::RenderStep& step : steps)
            {
                if (step.name == source.instance)
                {
                    producerStep = &step;
                    break;
                }
            }
            if (producerStep != nullptr)
            {
                if (const LoweredAuthoredRecord* auth = FindAuthoredByTypeName(producerStep->type))
                {
                    for (const AuthoredOutputProvenance& prov : auth->outputProvenance)
                    {
                        if (prov.portName == source.port.CStr())
                        {
                            if (prov.kind == OutputProvenanceKind::eTransient)
                            {
                                outResName     = prov.resourceName;
                                outFeatureName = auth->registeredName;
                                isTransient    = true;
                            }
                            else if (prov.kind == OutputProvenanceKind::eInputPin)
                            {
                                const rc::RenderFeatureType* fType = m_candidate.registry.Find(producerStep->type);
                                if (fType != nullptr && prov.inputPortIndex < fType->inputs.size())
                                {
                                    const NameID inputName = fType->inputs[prov.inputPortIndex].name;
                                    for (const rc::RenderConnection& conn : producerStep->inputs)
                                    {
                                        if (conn.name == inputName)
                                        {
                                            isTransient = ResolvesToTransientOutput(steps, conn.source, outResName,
                                                                                    outFeatureName, depth + 1u);
                                            break;
                                        }
                                    }
                                }
                            }
                            break;
                        }
                    }
                }
                else if (const rc::RenderSubgraph* sub = FindSubgraphByTypeName(producerStep->type))
                {
                    for (const rc::RenderConnection& subRes : sub->results)
                    {
                        if (subRes.name == source.port)
                        {
                            if (subRes.source.instance.IsNone())
                            {
                                for (const rc::RenderConnection& conn : producerStep->inputs)
                                {
                                    if (conn.name == subRes.source.port)
                                    {
                                        isTransient = ResolvesToTransientOutput(steps, conn.source, outResName, outFeatureName,
                                                                                depth + 1u);
                                        break;
                                    }
                                }
                            }
                            else
                            {
                                isTransient = ResolvesToTransientOutput(sub->steps, subRes.source, outResName, outFeatureName,
                                                                        depth + 1u);
                            }
                            break;
                        }
                    }
                }
            }
        }
        return isTransient;
    }

    bool IsSubgraphNameTaken(std::string_view candidateName) const
    {
        bool taken = m_hostRegistry.Find(NameID(candidateName)) != nullptr;
        for (const LoweredSubgraphRecord& rec : m_loweredRecords)
        {
            if (taken)
            {
                break;
            }
            if (rec.loweredName == candidateName)
            {
                taken = true;
            }
        }
        for (const LoweredAuthoredRecord& rec : m_authoredRecords)
        {
            if (taken)
            {
                break;
            }
            if (rec.registeredName == candidateName)
            {
                taken = true;
            }
        }
        return taken;
    }

    bool AllocateUniqueSubgraphName(std::string_view baseName, std::string& outName) const
    {
        bool allocated = false;
        outName.clear();

        if (!baseName.empty() && baseName.size() <= m_maxNameLength && !IsSubgraphNameTaken(baseName))
        {
            outName.assign(baseName);
            allocated = true;
        }
        else
        {
            for (uint32_t suffix = 1u; suffix < 65536u; ++suffix)
            {
                const std::string suffixText = "__" + std::to_string(suffix);
                if (suffixText.size() >= m_maxNameLength)
                {
                    break;
                }
                const size_t maxPrefix = m_maxNameLength - suffixText.size();
                const size_t prefixLen = baseName.size() < maxPrefix ? baseName.size() : maxPrefix;
                std::string  trial(baseName.substr(0u, prefixLen));
                trial.append(suffixText);
                if (!IsSubgraphNameTaken(trial))
                {
                    outName   = std::move(trial);
                    allocated = true;
                    break;
                }
            }
        }
        return allocated;
    }

    size_t EnsureSubgraphLowered(const FeatureRef& ref, const SourceSpan& instantiationSpan)
    {
        size_t resultIndex   = static_cast<size_t>(-1);
        bool   alreadyExists = false;
        for (const LoweredSubgraphRecord& rec : m_loweredRecords)
        {
            if (rec.ref == ref)
            {
                resultIndex   = rec.subgraphIndex;
                alreadyExists = true;
                break;
            }
        }

        if (!alreadyExists && !m_sink.ShouldStop())
        {
            const AstFeatureDecl& feat = m_program.modules[ref.moduleIndex].features[ref.featureIndex];
            std::string           loweredName;
            if (!AllocateUniqueSubgraphName(feat.name.name, loweredName))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL0007", feat.name.span,
                                 "Unable to allocate unique subgraph name within configured name length limit for feature '"
                                     + feat.name.name + "'",
                                 feat.name.name);
            }
            else
            {
                // Reserve this subgraph's unique lowered name BEFORE recursing into child steps so nested
                // imported features sharing the same base name never collide. Track by index (not reference)
                // because recursive lowering may grow m_loweredRecords and m_candidate.subgraphs.
                const size_t          recordIndex = m_loweredRecords.size();
                LoweredSubgraphRecord reserved;
                reserved.ref           = ref;
                reserved.subgraphIndex = static_cast<size_t>(-1);
                reserved.loweredName   = loweredName;
                m_loweredRecords.push_back(std::move(reserved));

                rc::RenderSubgraph subgraph;
                subgraph.name = NameID(loweredName);

                SubgraphSourceMap subMap;
                subMap.subgraphName      = loweredName;
                subMap.sourceFeatureName = feat.name.name;
                subMap.featureSpan       = feat.span;

                // Propagate feature-level required capabilities into pipeline capabilities.
                for (const AstRequiresDecl& req : feat.requiresDecls)
                {
                    for (const AstIdentifier& cap : req.capabilities)
                    {
                        AddCapability(cap.name, cap.span, instantiationSpan,
                                      "Required by subgraph feature '" + feat.name.name + "' instantiated here");
                    }
                }

                // Inputs
                for (const AstPortDecl& port : feat.inputs)
                {
                    if (m_sink.ShouldStop())
                    {
                        break;
                    }
                    rc::RenderPort loweredPort;
                    if (LowerPortDecl(port, true, m_hostRegistry, feat.name.name, m_sink, loweredPort))
                    {
                        subgraph.inputs.push_back(loweredPort);
                        NamedSpan spanEntry;
                        spanEntry.name       = port.name.name;
                        spanEntry.span       = port.span;
                        spanEntry.detailSpan = port.type.span;
                        subMap.inputs.push_back(std::move(spanEntry));
                    }
                }

                // Outputs
                for (const AstPortDecl& port : feat.outputs)
                {
                    if (m_sink.ShouldStop())
                    {
                        break;
                    }
                    rc::RenderPort loweredPort;
                    if (LowerPortDecl(port, true, m_hostRegistry, feat.name.name, m_sink, loweredPort))
                    {
                        subgraph.outputs.push_back(loweredPort);
                        NamedSpan spanEntry;
                        spanEntry.name       = port.name.name;
                        spanEntry.span       = port.span;
                        spanEntry.detailSpan = port.type.span;
                        subMap.outputs.push_back(std::move(spanEntry));
                    }
                }

                // Defaults (settings)
                for (const AstSettingDecl& setting : feat.settings)
                {
                    if (m_sink.ShouldStop())
                    {
                        break;
                    }
                    rc::RenderParameter loweredParam;
                    if (LowerSettingDecl(setting, feat.name.name, m_sink, loweredParam))
                    {
                        subgraph.defaults.push_back(std::move(loweredParam));
                        NamedSpan spanEntry;
                        spanEntry.name       = setting.name.name;
                        spanEntry.span       = setting.span;
                        spanEntry.detailSpan = setting.defaultValue.span;
                        subMap.settings.push_back(std::move(spanEntry));
                    }
                }

                // Steps (nested subgraphs are lowered first in post-order DFS)
                for (const AstStepDecl& step : feat.steps)
                {
                    if (m_sink.ShouldStop())
                    {
                        break;
                    }
                    rc::RenderStep loweredStep;
                    StepSourceMap  stepMap;
                    if (LowerStep(ref.moduleIndex, step, feat.name.name, &subgraph.defaults, loweredStep, stepMap))
                    {
                        subgraph.steps.push_back(std::move(loweredStep));
                        subMap.steps.push_back(std::move(stepMap));
                    }
                }

                // Results
                for (const AstSubgraphResult& res : feat.results)
                {
                    rc::RenderConnection conn;
                    conn.name   = NameID(res.outputName.name);
                    conn.source = ToRenderSource(res.source);
                    subgraph.results.push_back(conn);

                    NamedSpan resSpan;
                    resSpan.name       = res.outputName.name;
                    resSpan.span       = res.span;
                    resSpan.detailSpan = res.source.span;
                    resSpan.sourceText = FormatAstSourceText(res.source);
                    subMap.results.push_back(std::move(resSpan));
                }

                resultIndex = m_candidate.subgraphs.size();
                m_candidate.subgraphs.push_back(std::move(subgraph));
                m_sourceMap.subgraphs.push_back(std::move(subMap));
                m_loweredRecords[recordIndex].subgraphIndex = resultIndex;
            }
        }

        return resultIndex;
    }

    const LoadedProgram&              m_program;
    const ProgramResolution&          m_resolution;
    const rc::RenderFeatureRegistry&  m_hostRegistry;
    const HostContract&               m_hostContract;
    size_t                            m_maxNameLength{4096u};
    DiagnosticSink&                   m_sink;
    rc::RenderPipeline&               m_candidate;
    PipelineSourceMap&                m_sourceMap;
    LoweredArtifacts&                 m_artifacts;
    HeapVector<LoweredSubgraphRecord> m_loweredRecords;
    HeapVector<LoweredAuthoredRecord> m_authoredRecords;
};
} // namespace

bool LowerAndValidatePipeline(const LoadedProgram&             program,
                              const ProgramResolution&         resolution,
                              const rc::RenderFeatureRegistry& hostRegistry,
                              std::span<const NameID>          availableCapabilities,
                              const CompileOptions&            options,
                              DiagnosticSink&                  sink,
                              LoweredArtifacts&                outArtifacts)
{
    bool success = false;
    outArtifacts = LoweredArtifacts{};

    // 1. Reject any .zrl feature declaration attempting to shadow a host-registered native feature (ZRL3002).
    for (const AstModule& mod : program.modules)
    {
        for (const AstFeatureDecl& feat : mod.features)
        {
            if (sink.ShouldStop())
            {
                break;
            }
            if (hostRegistry.Find(NameID(feat.name.name)) != nullptr)
            {
                sink.EmitError(DiagnosticPhase::eResolve, "ZRL3002", feat.name.span,
                               "ZRL feature '" + feat.name.name
                                   + "' cannot shadow native feature already registered in host RenderFeatureRegistry",
                               feat.name.name);
            }
        }
    }

    // 2. Select entry pipeline from root module.
    const AstPipelineDecl* selectedPipeline = nullptr;
    if (!sink.ShouldStop() && !program.modules.empty())
    {
        const AstModule& root = program.modules[0];
        if (root.pipelines.empty())
        {
            SourceSpan span;
            span.file = root.filePath;
            sink.EmitError(DiagnosticPhase::eResolve, "ZRL3011", span,
                           "No entry 'pipeline' declaration found in root module; a feature library cannot be compiled as a "
                           "standalone pipeline");
        }
        else if (!options.entryPipeline.empty())
        {
            for (const AstPipelineDecl& pipeline : root.pipelines)
            {
                if (pipeline.name.name == options.entryPipeline)
                {
                    selectedPipeline = &pipeline;
                    break;
                }
            }
        }
        else if (root.pipelines.size() == 1u)
        {
            selectedPipeline = &root.pipelines[0];
        }
    }

    // 3. Lower selected pipeline, reachable subgraphs, and authored pass features into RenderPipeline + source map.
    if (!sink.HasErrors() && !sink.ShouldStop() && selectedPipeline != nullptr)
    {
        rc::RenderPipeline candidate;
        candidate.registry = hostRegistry;

        PipelineSourceMap sourceMap;
        sourceMap.pipelineName  = selectedPipeline->name.name;
        sourceMap.pipelineSpan  = selectedPipeline->span;

        const size_t maxNameLen = options.limits.maxIdentifierBytes < 4096u ? options.limits.maxIdentifierBytes : 4096u;
        LowererState lowerer(program, resolution, hostRegistry, options.host, maxNameLen, sink, candidate, sourceMap,
                             outArtifacts);

        // Inputs
        for (const AstPortDecl& port : selectedPipeline->inputs)
        {
            if (sink.ShouldStop())
            {
                break;
            }
            rc::RenderPort loweredPort;
            if (LowerPortDecl(port, false, hostRegistry, selectedPipeline->name.name, sink, loweredPort))
            {
                candidate.inputs.push_back(loweredPort);

                NamedSpan spanEntry;
                spanEntry.name       = port.name.name;
                spanEntry.span       = port.span;
                spanEntry.detailSpan = port.type.span;
                sourceMap.inputs.push_back(std::move(spanEntry));
            }
        }

        // Pipeline-level required capabilities
        for (const AstRequiresDecl& req : selectedPipeline->requiresDecls)
        {
            for (const AstIdentifier& cap : req.capabilities)
            {
                lowerer.AddCapability(cap.name, cap.span);
            }
        }

        // Steps (lowers reachable composition features and authored pass features on demand)
        for (const AstStepDecl& step : selectedPipeline->steps)
        {
            if (sink.ShouldStop())
            {
                break;
            }
            rc::RenderStep loweredStep;
            StepSourceMap  stepMap;
            if (lowerer.LowerStep(0u, step, {}, nullptr, loweredStep, stepMap))
            {
                candidate.steps.push_back(std::move(loweredStep));
                sourceMap.steps.push_back(std::move(stepMap));
            }
        }

        // Results
        for (const AstPipelineResult& res : selectedPipeline->results)
        {
            rc::RenderSource src;
            src.instance = NameID(res.stepName.name);
            src.port     = NameID(res.pinName.name);
            candidate.results.push_back(src);

            ResultSpan resSpan;
            resSpan.stepName = res.stepName.name;
            resSpan.pinName  = res.pinName.name;
            resSpan.span     = res.span;
            sourceMap.results.push_back(std::move(resSpan));
        }

        // Check that no root result directly publishes a transient resource from an authored feature
        if (!sink.HasErrors() && !sink.ShouldStop())
        {
            lowerer.ValidateRootResultsNotTransient();
        }

        // 4. Delegate graph validation to public RenderPipeline::Validate and map diagnostics back to source.
        if (!sink.HasErrors() && !sink.ShouldStop())
        {
            rc::RenderDiagnostic nativeDiag;
            if (candidate.Validate(nativeDiag, availableCapabilities))
            {
                outArtifacts.pipeline          = std::move(candidate);
                outArtifacts.entryPipelineName = selectedPipeline->name.name;
                success                        = true;
            }
            else
            {
                sink.Emit(MapNativeValidationDiagnostic(nativeDiag, sourceMap));
            }
        }
    }

    return success;
}

bool LowerFeatureLibrary(const LoadedProgram&             program,
                         const ProgramResolution&         resolution,
                         const rc::RenderFeatureRegistry& hostRegistry,
                         const CompileOptions&            options,
                         DiagnosticSink&                  sink,
                         LoweredArtifacts&                outArtifacts)
{
    bool success = false;
    outArtifacts = LoweredArtifacts{};

    for (const AstModule& mod : program.modules)
    {
        for (const AstFeatureDecl& feat : mod.features)
        {
            if (sink.ShouldStop())
            {
                break;
            }
            if (hostRegistry.Find(NameID(feat.name.name)) != nullptr)
            {
                sink.EmitError(DiagnosticPhase::eResolve, "ZRL3002", feat.name.span,
                               "ZRL feature '" + feat.name.name
                                   + "' cannot shadow native feature already registered in host RenderFeatureRegistry",
                               feat.name.name);
            }
        }
    }

    if (!sink.HasErrors() && !sink.ShouldStop() && !program.modules.empty())
    {
        rc::RenderPipeline candidate;
        candidate.registry = hostRegistry;

        PipelineSourceMap sourceMap;
        const size_t      maxNameLen = options.limits.maxIdentifierBytes < 4096u ? options.limits.maxIdentifierBytes : 4096u;
        LowererState      lowerer(program, resolution, hostRegistry, options.host, maxNameLen, sink, candidate, sourceMap,
                                  outArtifacts);

        for (size_t modIdx = 0u; modIdx < program.modules.size() && !sink.ShouldStop(); ++modIdx)
        {
            const AstModule& mod = program.modules[modIdx];
            for (size_t fIdx = 0u; fIdx < mod.features.size() && !sink.ShouldStop(); ++fIdx)
            {
                if (mod.features[fIdx].hasPassBody)
                {
                    FeatureRef ref;
                    ref.moduleIndex  = modIdx;
                    ref.featureIndex = fIdx;
                    lowerer.EnsureAuthoredFeatureRegistered(ref, mod.features[fIdx].span);
                }
            }
        }

        if (!sink.HasErrors() && !sink.ShouldStop())
        {
            outArtifacts.pipeline = std::move(candidate);
            success               = true;
        }
    }

    return success;
}
} // namespace zen::zrl::detail
