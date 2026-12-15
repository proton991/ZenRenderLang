#include "PipelineLowerer.h"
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
    SourceSpan            stepSpan;
    SourceSpan            typeSpan;
    SourceSpan            gateSpan;
    HeapVector<NamedSpan> inputPins;
    HeapVector<NamedSpan> bypassPins;
    HeapVector<NamedSpan> settings;
};

struct PipelineSourceMap
{
    std::string               pipelineName;
    SourceSpan                pipelineSpan;
    HeapVector<NamedSpan>     inputs;
    HeapVector<NamedSpan>     capabilities;
    HeapVector<StepSourceMap> steps;
    HeapVector<ResultSpan>    results;
};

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

const StepSourceMap* FindStepMap(const PipelineSourceMap& map, std::string_view stepName)
{
    const StepSourceMap* found = nullptr;
    for (const StepSourceMap& step : map.steps)
    {
        if (step.stepName == stepName)
        {
            found = &step;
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

const AstFeatureDecl* FindZrlFeatureForStep(const LoadedProgram& program, const AstQualifiedName& qname)
{
    const AstFeatureDecl* found = nullptr;
    if (!program.modules.empty())
    {
        const AstModule& root = program.modules[0];
        if (!qname.qualifier.empty())
        {
            for (const AstImportDecl& imp : root.imports)
            {
                if (imp.hasAlias && imp.alias.name == qname.qualifier && imp.resolvedModuleIndex < program.modules.size())
                {
                    const AstModule& targetMod = program.modules[imp.resolvedModuleIndex];
                    for (const AstFeatureDecl& feat : targetMod.features)
                    {
                        if (feat.name.name == qname.name)
                        {
                            found = &feat;
                            break;
                        }
                    }
                    break;
                }
            }
        }
        else
        {
            for (const AstFeatureDecl& feat : root.features)
            {
                if (feat.name.name == qname.name)
                {
                    found = &feat;
                    break;
                }
            }
            if (found == nullptr)
            {
                for (const AstImportDecl& imp : root.imports)
                {
                    if (!imp.hasAlias && imp.resolvedModuleIndex < program.modules.size())
                    {
                        const AstModule& targetMod = program.modules[imp.resolvedModuleIndex];
                        for (const AstFeatureDecl& feat : targetMod.features)
                        {
                            if (feat.name.name == qname.name)
                            {
                                found = &feat;
                                break;
                            }
                        }
                        if (found != nullptr)
                        {
                            break;
                        }
                    }
                }
            }
        }
    }
    return found;
}

const rc::RenderParameter* FindDefaultParameter(const rc::RenderFeatureType& type, std::string_view name)
{
    const rc::RenderParameter* found = nullptr;
    const NameID               id(name);
    for (const rc::RenderParameter& param : type.defaults)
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

bool ConvertSettingLiteral(const AstLiteral&                            lit,
                           const rc::RenderParameter&                   expected,
                           std::string_view                             stepName,
                           std::string_view                             settingName,
                           DiagnosticSink&                              sink,
                           std::variant<bool, uint32_t, float, NameID>& outValue)
{
    bool ok = false;
    if (!lit.valid || lit.kind == AstLiteralKind::eInvalid)
    {
        sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                       "Invalid literal for setting '" + std::string(settingName) + "'", stepName, settingName);
    }
    else if (std::holds_alternative<bool>(expected.value))
    {
        if (lit.kind == AstLiteralKind::eBool)
        {
            outValue = lit.boolValue;
            ok       = true;
        }
        else
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                           "Expected 'bool' literal for setting '" + std::string(settingName) + "'", stepName, settingName);
        }
    }
    else if (std::holds_alternative<uint32_t>(expected.value))
    {
        if (lit.kind == AstLiteralKind::eUInt32 && !lit.isNegative)
        {
            outValue = lit.uintValue;
            ok       = true;
        }
        else
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                           "Expected non-negative 'uint32' literal for setting '" + std::string(settingName) + "'", stepName,
                           settingName);
        }
    }
    else if (std::holds_alternative<float>(expected.value))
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
                               "Non-finite float literal for setting '" + std::string(settingName) + "'", stepName,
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
                               stepName, settingName);
            }
        }
        else
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                           "Expected finite numeric literal for 'float' setting '" + std::string(settingName) + "'", stepName,
                           settingName);
        }
    }
    else if (std::holds_alternative<NameID>(expected.value))
    {
        if (lit.kind == AstLiteralKind::eString)
        {
            outValue = NameID(lit.stringValue);
            ok       = true;
        }
        else
        {
            sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                           "Expected string literal for 'name' setting '" + std::string(settingName) + "'", stepName,
                           settingName);
        }
    }
    return ok;
}

std::string_view ExtractQuotedAfterPrefix(std::string_view text, std::string_view prefix)
{
    std::string_view extracted;
    if (text.starts_with(prefix))
    {
        const std::string_view rest  = text.substr(prefix.size());
        const size_t           close = rest.find('\'');
        if (close != std::string_view::npos)
        {
            extracted = rest.substr(0u, close);
        }
    }
    return extracted;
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
            const std::string_view missingCap = ExtractQuotedAfterPrefix(msg, "Missing capability '");
            if (!missingCap.empty())
            {
                const NamedSpan* capSpan = FindNamedSpan(map.capabilities, missingCap);
                if (capSpan != nullptr)
                {
                    diag.location      = capSpan->span;
                    exactLocationFound = true;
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
        const StepSourceMap* stepMap = FindStepMap(map, diag.featurePath);
        if (stepMap != nullptr)
        {
            if (!diag.pin.empty())
            {
                if (msg.find("result") != std::string_view::npos)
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
                    const NamedSpan* settingSpan = FindNamedSpan(stepMap->settings, diag.pin);
                    if (settingSpan != nullptr)
                    {
                        diag.location      = settingSpan->detailSpan.line != 0u ? settingSpan->detailSpan : settingSpan->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound && msg.find("Invalid bool gate") != std::string_view::npos)
                {
                    diag.location      = stepMap->gateSpan.line != 0u ? stepMap->gateSpan : stepMap->stepSpan;
                    exactLocationFound = true;
                }
                if (!exactLocationFound && msg.find("Bypass") != std::string_view::npos)
                {
                    const NamedSpan* bypassSpan = FindNamedSpan(stepMap->bypassPins, diag.pin);
                    if (bypassSpan != nullptr)
                    {
                        diag.location      = bypassSpan->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound)
                {
                    const NamedSpan* inputPin = FindNamedSpan(stepMap->inputPins, diag.pin);
                    if (inputPin != nullptr)
                    {
                        diag.location      = inputPin->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound)
                {
                    const NamedSpan* bypassPin = FindNamedSpan(stepMap->bypassPins, diag.pin);
                    if (bypassPin != nullptr)
                    {
                        diag.location      = bypassPin->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound)
                {
                    const NamedSpan* settingPin = FindNamedSpan(stepMap->settings, diag.pin);
                    if (settingPin != nullptr)
                    {
                        diag.location      = settingPin->span;
                        exactLocationFound = true;
                    }
                }
                if (!exactLocationFound)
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
                diag.location      = stepMap->typeSpan;
                exactLocationFound = true;
            }

            if (!exactLocationFound)
            {
                diag.location = stepMap->stepSpan;
                DiagnosticNote note;
                note.location = stepMap->stepSpan;
                note.message  = "No explicit binding exists for '" + diag.featurePath
                              + (diag.pin.empty() ? std::string() : ("." + diag.pin))
                              + "'; anchored to containing step declaration";
                diag.notes.push_back(std::move(note));
            }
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

    return diag;
}
} // namespace

bool LowerAndValidatePipeline(const LoadedProgram&             program,
                              const rc::RenderFeatureRegistry& hostRegistry,
                              std::span<const NameID>          availableCapabilities,
                              const CompileOptions&            options,
                              DiagnosticSink&                  sink,
                              rc::RenderPipeline&              outPipeline,
                              std::string&                     outEntryPipelineName)
{
    bool success = false;
    outPipeline  = rc::RenderPipeline{};
    outEntryPipelineName.clear();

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
                               "ZRL feature '" + feat.name.name + "' cannot shadow native feature already registered in host "
                                   + "RenderFeatureRegistry",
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

    // 3. Lower selected pipeline into RenderPipeline + source location map.
    if (!sink.HasErrors() && !sink.ShouldStop() && selectedPipeline != nullptr)
    {
        rc::RenderPipeline candidate;
        candidate.registry = hostRegistry;

        PipelineSourceMap sourceMap;
        sourceMap.pipelineName = selectedPipeline->name.name;
        sourceMap.pipelineSpan = selectedPipeline->span;

        // Inputs
        for (const AstPortDecl& port : selectedPipeline->inputs)
        {
            if (sink.ShouldStop())
            {
                break;
            }
            if (port.type.hasFormatParam)
            {
                sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.formatSpan,
                               "Format parameter is only valid on 'texture' ports, not pipeline host input '" + port.name.name
                                   + "'",
                               selectedPipeline->name.name, port.name.name);
            }
            else
            {
                const std::type_index resolvedType = hostRegistry.HostType(NameID(port.type.baseType));
                if (resolvedType == std::type_index(typeid(void)))
                {
                    sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.span,
                                   "Unregistered host input type '" + port.type.baseType + "' for pipeline input '"
                                       + port.name.name + "'",
                                   selectedPipeline->name.name, port.name.name);
                }
                else
                {
                    rc::RenderPort loweredPort;
                    loweredPort.name   = NameID(port.name.name);
                    loweredPort.type   = resolvedType;
                    loweredPort.format = DataFormat::eUndefined;
                    candidate.inputs.push_back(loweredPort);

                    NamedSpan spanEntry;
                    spanEntry.name       = port.name.name;
                    spanEntry.span       = port.span;
                    spanEntry.detailSpan = port.type.span;
                    sourceMap.inputs.push_back(std::move(spanEntry));
                }
            }
        }

        // Required capabilities
        for (const AstRequiresDecl& req : selectedPipeline->requiresDecls)
        {
            for (const AstIdentifier& cap : req.capabilities)
            {
                candidate.capabilities.push_back(NameID(cap.name));
                NamedSpan capEntry;
                capEntry.name = cap.name;
                capEntry.span = cap.span;
                sourceMap.capabilities.push_back(std::move(capEntry));
            }
        }

        // Steps
        for (const AstStepDecl& step : selectedPipeline->steps)
        {
            if (sink.ShouldStop())
            {
                break;
            }

            const AstFeatureDecl* zrlFeature = FindZrlFeatureForStep(program, step.featureType);
            if (zrlFeature != nullptr)
            {
                if (zrlFeature->hasPassBody)
                {
                    sink.EmitError(DiagnosticPhase::eLower, "ZRL5001", step.featureType.span,
                                   "Pass-defined ZRL feature '" + zrlFeature->name.name + "' is not implemented yet (planned "
                                       + "for M4)",
                                   step.name.name);
                }
                else
                {
                    sink.EmitError(DiagnosticPhase::eLower, "ZRL4009", step.featureType.span,
                                   "Reusable ZRL subgraph feature '" + zrlFeature->name.name
                                       + "' lowering is planned for M3; M2 supports flat native composition",
                                   step.name.name);
                }
                continue;
            }

            const rc::RenderFeatureType* nativeType = hostRegistry.Find(NameID(step.featureType.name));
            if (nativeType == nullptr)
            {
                sink.EmitError(DiagnosticPhase::eLower, "ZRL4007", step.featureType.span,
                               "Unknown native feature '" + step.featureType.name + "' at step '" + step.name.name + "'",
                               step.name.name);
                continue;
            }

            rc::RenderStep renderStep;
            renderStep.name = NameID(step.name.name);
            renderStep.type = NameID(step.featureType.name);
            if (step.gateKind == AstStepGateKind::eWhen)
            {
                renderStep.enabledBy = NameID(step.gateInput.name);
            }
            else if (step.gateKind == AstStepGateKind::eDisabled)
            {
                renderStep.disabled = true;
            }

            StepSourceMap stepMap;
            stepMap.stepName = step.name.name;
            stepMap.stepSpan = step.span;
            stepMap.typeSpan = step.featureType.span;
            stepMap.gateSpan = step.gateSpan;

            for (const AstPinBinding& binding : step.pinBindings)
            {
                rc::RenderConnection conn;
                conn.name   = NameID(binding.pin.name);
                conn.source = ToRenderSource(binding.source);
                renderStep.inputs.push_back(conn);

                NamedSpan pinSpan;
                pinSpan.name       = binding.pin.name;
                pinSpan.span       = binding.span;
                pinSpan.detailSpan = binding.source.span;
                stepMap.inputPins.push_back(std::move(pinSpan));
            }

            for (const AstBypassBlock& bypass : step.bypassBlocks)
            {
                for (const AstPinBinding& binding : bypass.bindings)
                {
                    rc::RenderConnection conn;
                    conn.name   = NameID(binding.pin.name);
                    conn.source = ToRenderSource(binding.source);
                    renderStep.bypass.push_back(conn);

                    NamedSpan bypassSpan;
                    bypassSpan.name       = binding.pin.name;
                    bypassSpan.span       = binding.span;
                    bypassSpan.detailSpan = binding.source.span;
                    stepMap.bypassPins.push_back(std::move(bypassSpan));
                }
            }

            for (const AstSettingAssign& assign : step.settingAssigns)
            {
                if (assign.isExposed)
                {
                    continue;
                }
                const rc::RenderParameter* expectedParam = FindDefaultParameter(*nativeType, assign.name.name);
                if (expectedParam == nullptr)
                {
                    sink.EmitError(DiagnosticPhase::eLower, "ZRL4008", assign.name.span,
                                   "Native feature '" + step.featureType.name + "' has no setting named '" + assign.name.name
                                       + "'",
                                   step.name.name, assign.name.name);
                }
                else
                {
                    rc::RenderParameter loweredParam;
                    loweredParam.name = NameID(assign.name.name);
                    if (ConvertSettingLiteral(assign.value, *expectedParam, step.name.name, assign.name.name, sink,
                                              loweredParam.value))
                    {
                        renderStep.parameters.push_back(std::move(loweredParam));

                        NamedSpan settingSpan;
                        settingSpan.name       = assign.name.name;
                        settingSpan.span       = assign.span;
                        settingSpan.detailSpan = assign.value.span;
                        stepMap.settings.push_back(std::move(settingSpan));
                    }
                }
            }

            candidate.steps.push_back(std::move(renderStep));
            sourceMap.steps.push_back(std::move(stepMap));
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

        // 4. Delegate graph validation to public RenderPipeline::Validate and map diagnostics back to source.
        if (!sink.HasErrors() && !sink.ShouldStop())
        {
            rc::RenderDiagnostic nativeDiag;
            if (candidate.Validate(nativeDiag, availableCapabilities))
            {
                outPipeline          = std::move(candidate);
                outEntryPipelineName = selectedPipeline->name.name;
                success              = true;
            }
            else
            {
                sink.Emit(MapNativeValidationDiagnostic(nativeDiag, sourceMap));
            }
        }
    }

    return success;
}
} // namespace zen::zrl::detail
