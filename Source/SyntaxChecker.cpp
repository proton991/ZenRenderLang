#include "SyntaxChecker.h"
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace zen::zrl::detail
{
namespace
{
struct PortLookupView
{
    const HeapVector<AstPortDecl>*    inputs{nullptr};
    const HeapVector<AstSettingDecl>* settings{nullptr};
    const HeapVector<AstStepDecl>*    steps{nullptr};
    const HeapVector<FeatureRef>*     stepTargets{nullptr};
    bool                              isFeatureScope{false};
};

const AstPortDecl* FindPort(const HeapVector<AstPortDecl>& ports, std::string_view name)
{
    const AstPortDecl* found = nullptr;
    for (const AstPortDecl& port : ports)
    {
        if (port.name.name == name)
        {
            found = &port;
            break;
        }
    }
    return found;
}

const AstSettingDecl* FindSetting(const HeapVector<AstSettingDecl>& settings, std::string_view name)
{
    const AstSettingDecl* found = nullptr;
    for (const AstSettingDecl& setting : settings)
    {
        if (setting.name.name == name)
        {
            found = &setting;
            break;
        }
    }
    return found;
}

size_t FindStepIndex(const HeapVector<AstStepDecl>& steps, std::string_view name)
{
    size_t found = static_cast<size_t>(-1);
    for (size_t i = 0u; i < steps.size(); ++i)
    {
        if (steps[i].name.name == name)
        {
            found = i;
            break;
        }
    }
    return found;
}

bool TryExtractFloatValue(const AstLiteral& lit, float& outValue)
{
    bool ok  = false;
    outValue = 0.0f;
    if (lit.valid)
    {
        if (lit.kind == AstLiteralKind::eFloat)
        {
            if (std::isfinite(lit.floatValue))
            {
                outValue = lit.floatValue;
                ok       = true;
            }
        }
        else if (lit.kind == AstLiteralKind::eUInt32)
        {
            const float converted = static_cast<float>(lit.uintValue);
            outValue              = lit.isNegative ? -converted : converted;
            ok                    = std::isfinite(outValue);
        }
    }
    return ok;
}

bool TryExtractUIntValue(const AstLiteral& lit, uint32_t& outValue)
{
    bool ok  = false;
    outValue = 0u;
    if (lit.valid && lit.kind == AstLiteralKind::eUInt32 && !lit.isNegative)
    {
        outValue = lit.uintValue;
        ok       = true;
    }
    return ok;
}

void EmitDuplicateDiagnostic(DiagnosticSink&   sink,
                             std::string_view  id,
                             const SourceSpan& duplicateSpan,
                             const SourceSpan& firstSpan,
                             std::string_view  kindLabel,
                             std::string_view  name,
                             std::string_view  featurePath = {},
                             std::string_view  pin         = {})
{
    Diagnostic diag;
    diag.phase       = DiagnosticPhase::eResolve;
    diag.severity    = DiagnosticSeverity::eError;
    diag.id          = std::string(id);
    diag.location    = duplicateSpan;
    diag.featurePath = std::string(featurePath);
    diag.pin         = std::string(pin);
    diag.message     = "Duplicate " + std::string(kindLabel) + " '" + std::string(name) + "'";

    DiagnosticNote note;
    note.location = firstSpan;
    note.message  = "First declared here";
    diag.notes.push_back(std::move(note));

    sink.Emit(std::move(diag));
}

class CheckerState
{
public:
    CheckerState(const LoadedProgram& program, const CompileOptions& options, DiagnosticSink& sink) :
        m_program(program), m_options(options), m_sink(sink)
    {}

    void Run(ProgramResolution* outResolution)
    {
        BuildModuleScopes();
        CheckEntryPipelineSelection();

        for (size_t modIdx = 0u; modIdx < m_program.modules.size() && !m_sink.ShouldStop(); ++modIdx)
        {
            CheckModuleDeclarations(modIdx);
        }

        if (!m_sink.ShouldStop())
        {
            CheckSubgraphRecursionAndBudgets();
        }

        if (outResolution != nullptr)
        {
            outResolution->scopes = std::move(m_scopes);
        }
    }

private:
    const AstFeatureDecl& GetFeature(const FeatureRef& ref) const
    {
        return m_program.modules[ref.moduleIndex].features[ref.featureIndex];
    }

    void AddUnqualifiedCandidate(ModuleScope& scope, std::string_view name, const FeatureRef& ref)
    {
        bool foundEntry = false;
        for (UnqualifiedFeatureEntry& entry : scope.unqualifiedFeatures)
        {
            if (entry.name == name)
            {
                foundEntry  = true;
                bool dupRef = false;
                for (const FeatureRef& existing : entry.targets)
                {
                    if (existing == ref)
                    {
                        dupRef = true;
                        break;
                    }
                }
                if (!dupRef)
                {
                    entry.targets.push_back(ref);
                }
                break;
            }
        }
        if (!foundEntry)
        {
            UnqualifiedFeatureEntry entry;
            entry.name = std::string(name);
            entry.targets.push_back(ref);
            scope.unqualifiedFeatures.push_back(std::move(entry));
        }
    }

    const UnqualifiedFeatureEntry* FindUnqualified(size_t moduleIndex, std::string_view name) const
    {
        const UnqualifiedFeatureEntry* found = nullptr;
        for (const UnqualifiedFeatureEntry& entry : m_scopes[moduleIndex].unqualifiedFeatures)
        {
            if (entry.name == name)
            {
                found = &entry;
                break;
            }
        }
        return found;
    }

    const ImportAliasEntry* FindAlias(size_t moduleIndex, std::string_view alias) const
    {
        const ImportAliasEntry* found = nullptr;
        for (const ImportAliasEntry& entry : m_scopes[moduleIndex].aliases)
        {
            if (entry.alias == alias)
            {
                found = &entry;
                break;
            }
        }
        return found;
    }

    void BuildModuleScopes()
    {
        m_scopes.resize(m_program.modules.size());

        for (size_t modIdx = 0u; modIdx < m_program.modules.size() && !m_sink.ShouldStop(); ++modIdx)
        {
            const AstModule& mod   = m_program.modules[modIdx];
            ModuleScope&     scope = m_scopes[modIdx];

            // Duplicate pipeline names in module
            for (size_t i = 0u; i < mod.pipelines.size(); ++i)
            {
                for (size_t j = 0u; j < i; ++j)
                {
                    if (mod.pipelines[i].name.name == mod.pipelines[j].name.name)
                    {
                        EmitDuplicateDiagnostic(m_sink, "ZRL3004", mod.pipelines[i].name.span, mod.pipelines[j].name.span,
                                                "pipeline", mod.pipelines[i].name.name);
                        break;
                    }
                }
            }

            // Duplicate feature names in module + add local features to unqualified scope
            for (size_t i = 0u; i < mod.features.size(); ++i)
            {
                bool duplicate = false;
                for (size_t j = 0u; j < i; ++j)
                {
                    if (mod.features[i].name.name == mod.features[j].name.name)
                    {
                        EmitDuplicateDiagnostic(m_sink, "ZRL3004", mod.features[i].name.span, mod.features[j].name.span,
                                                "feature", mod.features[i].name.name);
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate)
                {
                    FeatureRef ref;
                    ref.moduleIndex  = modIdx;
                    ref.featureIndex = i;
                    AddUnqualifiedCandidate(scope, mod.features[i].name.name, ref);
                }
            }

            // Import aliases and unaliased imports (direct top-level features only; no transitive re-export)
            for (size_t impIdx = 0u; impIdx < mod.imports.size(); ++impIdx)
            {
                const AstImportDecl& imp = mod.imports[impIdx];
                if (imp.hasAlias)
                {
                    const ImportAliasEntry* existing = FindAlias(modIdx, imp.alias.name);
                    if (existing != nullptr)
                    {
                        EmitDuplicateDiagnostic(m_sink, "ZRL3003", imp.alias.span, existing->span, "import alias",
                                                imp.alias.name);
                    }
                    else
                    {
                        ImportAliasEntry entry;
                        entry.alias             = imp.alias.name;
                        entry.importIndex       = impIdx;
                        entry.targetModuleIndex = imp.resolvedModuleIndex;
                        entry.span              = imp.alias.span;
                        scope.aliases.push_back(std::move(entry));
                    }
                }
                else if (imp.resolvedModuleIndex < m_program.modules.size())
                {
                    const AstModule& targetMod = m_program.modules[imp.resolvedModuleIndex];
                    for (size_t fIdx = 0u; fIdx < targetMod.features.size(); ++fIdx)
                    {
                        FeatureRef ref;
                        ref.moduleIndex  = imp.resolvedModuleIndex;
                        ref.featureIndex = fIdx;
                        AddUnqualifiedCandidate(scope, targetMod.features[fIdx].name.name, ref);
                    }
                }
            }

            // Diagnose conflicting unqualified imports / local collisions eagerly.
            for (const UnqualifiedFeatureEntry& entry : scope.unqualifiedFeatures)
            {
                if (entry.targets.size() > 1u)
                {
                    Diagnostic diag;
                    diag.phase         = DiagnosticPhase::eResolve;
                    diag.severity      = DiagnosticSeverity::eError;
                    diag.id            = "ZRL3008";
                    diag.location.file = mod.filePath;
                    // Anchor on the first colliding import or local feature in this file.
                    if (entry.targets[0].moduleIndex == modIdx)
                    {
                        diag.location = GetFeature(entry.targets[0]).name.span;
                    }
                    else
                    {
                        for (const AstImportDecl& imp : mod.imports)
                        {
                            if (!imp.hasAlias && imp.resolvedModuleIndex == entry.targets[1].moduleIndex)
                            {
                                diag.location = imp.span;
                                break;
                            }
                        }
                    }
                    diag.message = "Ambiguous unqualified feature '" + entry.name
                                 + "' declared in multiple modules; use an aliased import to disambiguate";
                    for (const FeatureRef& cand : entry.targets)
                    {
                        DiagnosticNote note;
                        note.location = GetFeature(cand).name.span;
                        note.message  = "Candidate feature declaration";
                        diag.notes.push_back(std::move(note));
                    }
                    m_sink.Emit(std::move(diag));
                }
            }
        }
    }

    void CheckEntryPipelineSelection()
    {
        if (!m_program.modules.empty())
        {
            const AstModule& root = m_program.modules[0];
            if (!m_options.entryPipeline.empty())
            {
                bool found = false;
                for (const AstPipelineDecl& pipeline : root.pipelines)
                {
                    if (pipeline.name.name == m_options.entryPipeline)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    SourceSpan span;
                    span.file = root.filePath;
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3011", span,
                                     "Requested entry pipeline '" + m_options.entryPipeline + "' was not found in root module");
                }
            }
            else if (root.pipelines.size() > 1u)
            {
                Diagnostic diag;
                diag.phase    = DiagnosticPhase::eResolve;
                diag.severity = DiagnosticSeverity::eError;
                diag.id       = "ZRL3012";
                diag.location = root.pipelines[1].name.span;
                diag.message  = "Multiple pipelines declared in root module; specify entry pipeline explicitly";

                DiagnosticNote note;
                note.location = root.pipelines[0].name.span;
                note.message  = "First pipeline declared here";
                diag.notes.push_back(std::move(note));

                m_sink.Emit(std::move(diag));
            }
        }
    }

    void ValidateLiteralMatchesSetting(const AstLiteral&     lit,
                                       std::string_view      scalarType,
                                       const AstRangeClause& range,
                                       std::string_view      featurePath,
                                       std::string_view      settingName)
    {
        if (lit.valid && lit.kind != AstLiteralKind::eInvalid)
        {
            if (scalarType == "bool")
            {
                if (lit.kind != AstLiteralKind::eBool)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                                     "Expected 'bool' literal for setting '" + std::string(settingName) + "'", featurePath,
                                     settingName);
                }
            }
            else if (scalarType == "name")
            {
                if (lit.kind != AstLiteralKind::eString)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                                     "Expected string literal for 'name' setting '" + std::string(settingName) + "'",
                                     featurePath, settingName);
                }
            }
            else if (scalarType == "uint32")
            {
                uint32_t value = 0u;
                if (!TryExtractUIntValue(lit, value))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                                     "Expected non-negative uint32 literal for setting '" + std::string(settingName) + "'",
                                     featurePath, settingName);
                }
                else if (range.present)
                {
                    uint32_t minVal = 0u;
                    uint32_t maxVal = 0u;
                    if (TryExtractUIntValue(range.minValue, minVal) && TryExtractUIntValue(range.maxValue, maxVal)
                        && minVal <= maxVal && (value < minVal || value > maxVal))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4005", lit.span,
                                         "Value for uint32 setting '" + std::string(settingName)
                                             + "' is outside its declared range",
                                         featurePath, settingName);
                    }
                }
            }
            else if (scalarType == "float")
            {
                float value = 0.0f;
                if (!TryExtractFloatValue(lit, value))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", lit.span,
                                     "Expected finite numeric literal for float setting '" + std::string(settingName) + "'",
                                     featurePath, settingName);
                }
                else if (range.present)
                {
                    float minVal = 0.0f;
                    float maxVal = 0.0f;
                    if (TryExtractFloatValue(range.minValue, minVal) && TryExtractFloatValue(range.maxValue, maxVal)
                        && minVal <= maxVal && (value < minVal || value > maxVal))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4005", lit.span,
                                         "Value for float setting '" + std::string(settingName)
                                             + "' is outside its declared range",
                                         featurePath, settingName);
                    }
                }
            }
        }
    }

    void ValidateSettingDeclaration(const AstSettingDecl& setting, std::string_view featurePath)
    {
        if (setting.range.present)
        {
            if (setting.scalarType != "uint32" && setting.scalarType != "float")
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4003", setting.range.span,
                                 "Range clause is only valid for 'uint32' and 'float' settings", featurePath,
                                 setting.name.name);
            }
            else if (setting.scalarType == "uint32")
            {
                uint32_t   minVal = 0u;
                uint32_t   maxVal = 0u;
                const bool minOk  = TryExtractUIntValue(setting.range.minValue, minVal);
                const bool maxOk  = TryExtractUIntValue(setting.range.maxValue, maxVal);
                if (!minOk && setting.range.minValue.valid)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", setting.range.minValue.span,
                                     "Range minimum must be a non-negative uint32 literal", featurePath, setting.name.name);
                }
                if (!maxOk && setting.range.maxValue.valid)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", setting.range.maxValue.span,
                                     "Range maximum must be a non-negative uint32 literal", featurePath, setting.name.name);
                }
                if (minOk && maxOk && minVal > maxVal)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4004", setting.range.span,
                                     "Setting range minimum exceeds maximum", featurePath, setting.name.name);
                }
            }
            else if (setting.scalarType == "float")
            {
                float      minVal = 0.0f;
                float      maxVal = 0.0f;
                const bool minOk  = TryExtractFloatValue(setting.range.minValue, minVal);
                const bool maxOk  = TryExtractFloatValue(setting.range.maxValue, maxVal);
                if (!minOk && setting.range.minValue.valid)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", setting.range.minValue.span,
                                     "Range minimum must be a finite numeric literal", featurePath, setting.name.name);
                }
                if (!maxOk && setting.range.maxValue.valid)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", setting.range.maxValue.span,
                                     "Range maximum must be a finite numeric literal", featurePath, setting.name.name);
                }
                if (minOk && maxOk && minVal > maxVal)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4004", setting.range.span,
                                     "Setting range minimum exceeds maximum", featurePath, setting.name.name);
                }
            }
        }

        ValidateLiteralMatchesSetting(setting.defaultValue, setting.scalarType, setting.range, featurePath, setting.name.name);
    }

    FeatureRef ResolveStepFeatureType(size_t                  moduleIndex,
                                      const AstQualifiedName& qname,
                                      std::string_view        stepPath,
                                      bool                    emitDiagnostics)
    {
        FeatureRef resolved;
        if (!qname.qualifier.empty())
        {
            const ImportAliasEntry* alias = FindAlias(moduleIndex, qname.qualifier);
            if (alias == nullptr)
            {
                if (emitDiagnostics)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3009", qname.qualifierSpan,
                                     "Unknown import alias '" + qname.qualifier + "'", stepPath);
                }
            }
            else if (alias->targetModuleIndex < m_program.modules.size())
            {
                const AstModule& targetMod = m_program.modules[alias->targetModuleIndex];
                for (size_t fIdx = 0u; fIdx < targetMod.features.size(); ++fIdx)
                {
                    if (targetMod.features[fIdx].name.name == qname.name)
                    {
                        resolved.moduleIndex  = alias->targetModuleIndex;
                        resolved.featureIndex = fIdx;
                        break;
                    }
                }
                if (!resolved.IsValid() && emitDiagnostics)
                {
                    m_sink.EmitError(
                        DiagnosticPhase::eResolve, "ZRL3010", qname.span,
                        "Module imported as '" + qname.qualifier + "' does not declare feature '" + qname.name + "'", stepPath);
                }
            }
        }
        else
        {
            const UnqualifiedFeatureEntry* entry = FindUnqualified(moduleIndex, qname.name);
            if (entry != nullptr)
            {
                if (entry->targets.size() == 1u)
                {
                    resolved = entry->targets[0];
                }
                else if (entry->targets.size() > 1u && emitDiagnostics)
                {
                    Diagnostic diag;
                    diag.phase       = DiagnosticPhase::eResolve;
                    diag.severity    = DiagnosticSeverity::eError;
                    diag.id          = "ZRL3008";
                    diag.location    = qname.span;
                    diag.featurePath = std::string(stepPath);
                    diag.message =
                        "Reference to ambiguous unqualified feature '" + qname.name + "'; use an aliased import qualifier";
                    for (const FeatureRef& cand : entry->targets)
                    {
                        DiagnosticNote note;
                        note.location = GetFeature(cand).name.span;
                        note.message  = "Candidate feature declaration";
                        diag.notes.push_back(std::move(note));
                    }
                    m_sink.Emit(std::move(diag));
                }
            }
        }
        return resolved;
    }

    void CheckSourceExpr(const AstSourceExpr&  expr,
                         const PortLookupView& scope,
                         std::string_view      currentStepName,
                         std::string_view      featurePath,
                         std::string_view      pinName)
    {
        if (!expr.hasSecond)
        {
            if (scope.inputs != nullptr && FindPort(*scope.inputs, expr.first.name) == nullptr)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3026", expr.first.span,
                                 "Reference to undeclared boundary input '" + expr.first.name + "'", featurePath, pinName);
            }
        }
        else if (scope.steps != nullptr)
        {
            const size_t stepIdx = FindStepIndex(*scope.steps, expr.first.name);
            if (stepIdx == static_cast<size_t>(-1))
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3027", expr.first.span,
                                 "Reference to undeclared step '" + expr.first.name + "'", featurePath, pinName);
            }
            else if (!currentStepName.empty() && expr.first.name == currentStepName)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3028", expr.span,
                                 "Step '" + std::string(currentStepName) + "' cannot connect to its own output", featurePath,
                                 pinName);
            }
            else if (scope.stepTargets != nullptr && (*scope.stepTargets)[stepIdx].IsValid())
            {
                const AstFeatureDecl& targetFeat = GetFeature((*scope.stepTargets)[stepIdx]);
                if (FindPort(targetFeat.outputs, expr.second.name) == nullptr)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3016", expr.second.span,
                                     "Feature '" + targetFeat.name.name + "' has no output pin named '" + expr.second.name
                                         + "'",
                                     featurePath, pinName);
                }
            }
        }
    }

    void CheckStep(size_t                moduleIndex,
                   const AstStepDecl&    step,
                   const FeatureRef&     targetRef,
                   const PortLookupView& scope,
                   std::string_view      parentPath)
    {
        std::string stepPath;
        if (!parentPath.empty())
        {
            stepPath.assign(parentPath);
            stepPath.push_back('/');
        }
        stepPath.append(step.name.name);

        // Gate check
        if (step.gateKind == AstStepGateKind::eWhen && scope.inputs != nullptr)
        {
            const AstPortDecl* gatePort = FindPort(*scope.inputs, step.gateInput.name);
            if (gatePort == nullptr)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3020", step.gateInput.span,
                                 "Step gate references undeclared input '" + step.gateInput.name + "'", stepPath);
            }
            else if (gatePort->type.baseType != "bool")
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4006", step.gateInput.span,
                                 "Step gate input '" + step.gateInput.name + "' must have type 'bool', found '"
                                     + gatePort->type.baseType + "'",
                                 stepPath);
            }
        }

        // Bypass block checks
        if (step.bypassBlocks.size() > 1u)
        {
            for (size_t i = 1u; i < step.bypassBlocks.size(); ++i)
            {
                m_sink.EmitError(DiagnosticPhase::eParse, "ZRL2011", step.bypassBlocks[i].span,
                                 "Duplicate 'bypass' block inside step '" + step.name.name + "'", stepPath);
            }
        }
        if (!step.bypassBlocks.empty() && step.gateKind == AstStepGateKind::eNone)
        {
            m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3021", step.bypassBlocks[0].span,
                             "'bypass' block requires a 'when' or 'disabled' gate on step '" + step.name.name + "'", stepPath);
        }

        const AstFeatureDecl* targetFeature = targetRef.IsValid() ? &GetFeature(targetRef) : nullptr;

        // Pin bindings
        for (size_t i = 0u; i < step.pinBindings.size(); ++i)
        {
            const AstPinBinding& binding = step.pinBindings[i];
            for (size_t j = 0u; j < i; ++j)
            {
                if (step.pinBindings[j].pin.name == binding.pin.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3022", binding.pin.span, step.pinBindings[j].pin.span, "pin binding",
                                            binding.pin.name, stepPath, binding.pin.name);
                    break;
                }
            }

            CheckSourceExpr(binding.source, scope, step.name.name, stepPath, binding.pin.name);

            if (targetFeature != nullptr && FindPort(targetFeature->inputs, binding.pin.name) == nullptr)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3029", binding.pin.span,
                                 "Feature '" + targetFeature->name.name + "' has no input pin named '" + binding.pin.name + "'",
                                 stepPath, binding.pin.name);
            }
        }

        // Bypass bindings
        HeapVector<std::string_view> bypassedPins;
        HeapVector<SourceSpan>       bypassedSpans;
        for (const AstBypassBlock& bypass : step.bypassBlocks)
        {
            for (const AstPinBinding& binding : bypass.bindings)
            {
                bool duplicate = false;
                for (size_t k = 0u; k < bypassedPins.size(); ++k)
                {
                    if (bypassedPins[k] == binding.pin.name)
                    {
                        EmitDuplicateDiagnostic(m_sink, "ZRL3022", binding.pin.span, bypassedSpans[k], "bypass binding",
                                                binding.pin.name, stepPath, binding.pin.name);
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate)
                {
                    bypassedPins.push_back(binding.pin.name);
                    bypassedSpans.push_back(binding.pin.span);
                }

                CheckSourceExpr(binding.source, scope, step.name.name, stepPath, binding.pin.name);

                if (targetFeature != nullptr && FindPort(targetFeature->outputs, binding.pin.name) == nullptr)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3030", binding.pin.span,
                                     "Feature '" + targetFeature->name.name + "' has no output pin named '" + binding.pin.name
                                         + "'",
                                     stepPath, binding.pin.name);
                }
            }
        }

        if (targetFeature != nullptr && step.gateKind != AstStepGateKind::eNone)
        {
            for (const AstPortDecl& outPort : targetFeature->outputs)
            {
                bool covered = false;
                for (const std::string_view bypassed : bypassedPins)
                {
                    if (bypassed == outPort.name.name)
                    {
                        covered = true;
                        break;
                    }
                }
                if (!covered)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3031", step.gateSpan,
                                     "Gated step '" + step.name.name + "' must provide a bypass binding for output '"
                                         + outPort.name.name + "'",
                                     stepPath, outPort.name.name);
                }
            }
        }

        // Setting assignments
        for (size_t i = 0u; i < step.settingAssigns.size(); ++i)
        {
            const AstSettingAssign& assign = step.settingAssigns[i];
            for (size_t j = 0u; j < i; ++j)
            {
                if (step.settingAssigns[j].name.name == assign.name.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3023", assign.name.span, step.settingAssigns[j].name.span,
                                            "setting assignment", assign.name.name, stepPath, assign.name.name);
                    break;
                }
            }

            const AstSettingDecl* targetSetting = nullptr;
            if (targetFeature != nullptr)
            {
                targetSetting = FindSetting(targetFeature->settings, assign.name.name);
                if (targetSetting == nullptr)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3032", assign.name.span,
                                     "Feature '" + targetFeature->name.name + "' has no setting named '" + assign.name.name
                                         + "'",
                                     stepPath, assign.name.name);
                }
            }

            if (assign.isExposed)
            {
                if (!scope.isFeatureScope)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3024", assign.exposedName.span,
                                     "'expose' is only valid inside a 'feature', not a 'pipeline'", stepPath, assign.name.name);
                }
                else if (scope.settings != nullptr)
                {
                    const AstSettingDecl* outerSetting = FindSetting(*scope.settings, assign.exposedName.name);
                    if (outerSetting == nullptr)
                    {
                        m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3025", assign.exposedName.span,
                                         "Exposed setting '" + assign.exposedName.name
                                             + "' is not declared on enclosing feature",
                                         stepPath, assign.name.name);
                    }
                    else if (targetSetting != nullptr && outerSetting->scalarType != targetSetting->scalarType)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4002", assign.exposedName.span,
                                         "Exposed setting '" + assign.exposedName.name + "' has type '"
                                             + outerSetting->scalarType + "', expected '" + targetSetting->scalarType + "'",
                                         stepPath, assign.name.name);
                    }
                }
            }
            else if (targetSetting != nullptr)
            {
                ValidateLiteralMatchesSetting(assign.value, targetSetting->scalarType, targetSetting->range, stepPath,
                                              assign.name.name);
            }
        }

        static_cast<void>(moduleIndex);
    }

    void CheckModuleDeclarations(size_t moduleIndex)
    {
        const AstModule& mod = m_program.modules[moduleIndex];

        for (const AstFeatureDecl& feat : mod.features)
        {
            if (m_sink.ShouldStop())
            {
                break;
            }
            CheckFeature(moduleIndex, feat);
        }

        for (const AstPipelineDecl& pipeline : mod.pipelines)
        {
            if (m_sink.ShouldStop())
            {
                break;
            }
            CheckPipeline(moduleIndex, pipeline);
        }
    }

    void CheckFeature(size_t moduleIndex, const AstFeatureDecl& feat)
    {
        // Duplicate inputs / outputs / settings
        for (size_t i = 0u; i < feat.inputs.size(); ++i)
        {
            for (size_t j = 0u; j < i; ++j)
            {
                if (feat.inputs[i].name.name == feat.inputs[j].name.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3013", feat.inputs[i].name.span, feat.inputs[j].name.span,
                                            "feature input", feat.inputs[i].name.name, feat.name.name,
                                            feat.inputs[i].name.name);
                    break;
                }
            }
        }

        for (size_t i = 0u; i < feat.outputs.size(); ++i)
        {
            for (size_t j = 0u; j < i; ++j)
            {
                if (feat.outputs[i].name.name == feat.outputs[j].name.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3013", feat.outputs[i].name.span, feat.outputs[j].name.span,
                                            "feature output", feat.outputs[i].name.name, feat.name.name,
                                            feat.outputs[i].name.name);
                    break;
                }
            }
        }

        for (size_t i = 0u; i < feat.settings.size(); ++i)
        {
            for (size_t j = 0u; j < i; ++j)
            {
                if (feat.settings[i].name.name == feat.settings[j].name.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3013", feat.settings[i].name.span, feat.settings[j].name.span,
                                            "feature setting", feat.settings[i].name.name, feat.name.name,
                                            feat.settings[i].name.name);
                    break;
                }
            }
            ValidateSettingDeclaration(feat.settings[i], feat.name.name);
        }

        // Duplicate steps & resolve step targets
        HeapVector<FeatureRef> stepTargets;
        stepTargets.resize(feat.steps.size());
        for (size_t i = 0u; i < feat.steps.size(); ++i)
        {
            for (size_t j = 0u; j < i; ++j)
            {
                if (feat.steps[i].name.name == feat.steps[j].name.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3014", feat.steps[i].name.span, feat.steps[j].name.span, "step",
                                            feat.steps[i].name.name, feat.name.name);
                    break;
                }
            }
            const std::string stepPath = feat.name.name + "/" + feat.steps[i].name.name;
            stepTargets[i]             = ResolveStepFeatureType(moduleIndex, feat.steps[i].featureType, stepPath, true);
        }

        PortLookupView scope;
        scope.inputs         = &feat.inputs;
        scope.settings       = &feat.settings;
        scope.steps          = &feat.steps;
        scope.stepTargets    = &stepTargets;
        scope.isFeatureScope = true;

        for (size_t i = 0u; i < feat.steps.size() && !m_sink.ShouldStop(); ++i)
        {
            CheckStep(moduleIndex, feat.steps[i], stepTargets[i], scope, feat.name.name);
        }

        // Subgraph results
        for (size_t i = 0u; i < feat.results.size(); ++i)
        {
            const AstSubgraphResult& res = feat.results[i];
            if (FindPort(feat.outputs, res.outputName.name) == nullptr)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3017", res.outputName.span,
                                 "Result binds undeclared feature output '" + res.outputName.name + "'", feat.name.name,
                                 res.outputName.name);
            }
            for (size_t j = 0u; j < i; ++j)
            {
                if (feat.results[j].outputName.name == res.outputName.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3018", res.outputName.span, feat.results[j].outputName.span,
                                            "result binding", res.outputName.name, feat.name.name, res.outputName.name);
                    break;
                }
            }
            CheckSourceExpr(res.source, scope, {}, feat.name.name, res.outputName.name);
        }

        if (!feat.hasPassBody)
        {
            for (const AstPortDecl& outPort : feat.outputs)
            {
                bool bound = false;
                for (const AstSubgraphResult& res : feat.results)
                {
                    if (res.outputName.name == outPort.name.name)
                    {
                        bound = true;
                        break;
                    }
                }
                if (!bound)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3019", outPort.name.span,
                                     "Feature output '" + outPort.name.name + "' has no 'result' binding", feat.name.name,
                                     outPort.name.name);
                }
            }
        }
        else
        {
            CheckPassBodySyntax(feat);
        }
    }

    void RecordPassSymbol(HeapVector<std::string_view>& symbolNames,
                          HeapVector<SourceSpan>&       symbolSpans,
                          std::string_view              featureName,
                          std::string_view              name,
                          const SourceSpan&             span,
                          std::string_view              kindLabel)
    {
        bool duplicate = false;
        for (size_t i = 0u; i < symbolNames.size(); ++i)
        {
            if (symbolNames[i] == name)
            {
                EmitDuplicateDiagnostic(m_sink, "ZRL5004", span, symbolSpans[i], kindLabel, name, featureName, name);
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
        {
            symbolNames.push_back(name);
            symbolSpans.push_back(span);
        }
    }

    void CheckPassBodySyntax(const AstFeatureDecl& feat)
    {
        HeapVector<std::string_view> symbolNames;
        HeapVector<SourceSpan>       symbolSpans;

        for (const AstPortDecl& inPort : feat.inputs)
        {
            symbolNames.push_back(inPort.name.name);
            symbolSpans.push_back(inPort.name.span);
        }
        for (const AstImportResDecl& imp : feat.importResources)
        {
            RecordPassSymbol(symbolNames, symbolSpans, feat.name.name, imp.name.name, imp.name.span, "imported resource");
            if (FindPort(feat.inputs, imp.inputPin.name) == nullptr)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL5005", imp.inputPin.span,
                                 "Resource import references undeclared feature input '" + imp.inputPin.name + "'",
                                 feat.name.name, imp.name.name);
            }
        }
        for (const AstTransientResDecl& tr : feat.transientResources)
        {
            RecordPassSymbol(symbolNames, symbolSpans, feat.name.name, tr.name.name, tr.name.span, "transient resource");
        }
        for (const AstHistoryResDecl& hist : feat.historyResources)
        {
            RecordPassSymbol(symbolNames, symbolSpans, feat.name.name, hist.name.name, hist.name.span, "history resource");
            if (hist.hasInvalid)
            {
                if (hist.invalidSource.hasSecond)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL5062", hist.invalidSource.span,
                                     "History 'invalid' flag must reference a single bool feature input", feat.name.name,
                                     hist.name.name);
                }
                else if (FindPort(feat.inputs, hist.invalidSource.first.name) == nullptr)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL5062", hist.invalidSource.span,
                                     "History 'invalid' references undeclared feature input '" + hist.invalidSource.first.name
                                         + "'",
                                     feat.name.name, hist.name.name);
                }
            }
        }
        for (const AstVersionDecl& ver : feat.versions)
        {
            RecordPassSymbol(symbolNames, symbolSpans, feat.name.name, ver.name.name, ver.name.span, "resource version");
        }

        for (size_t i = 0u; i < feat.passes.size(); ++i)
        {
            const AstPassDecl& pass = feat.passes[i];
            for (size_t j = 0u; j < i; ++j)
            {
                if (feat.passes[j].name.name == pass.name.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL5006", pass.name.span, feat.passes[j].name.span, "pass", pass.name.name,
                                            feat.name.name);
                    break;
                }
            }
            const std::string passPath = feat.name.name + "/" + pass.name.name;
            for (size_t b = 0u; b < pass.binds.size(); ++b)
            {
                for (size_t k = 0u; k < b; ++k)
                {
                    if (pass.binds[k].glslName.value == pass.binds[b].glslName.value)
                    {
                        EmitDuplicateDiagnostic(m_sink, "ZRL5030", pass.binds[b].glslName.span, pass.binds[k].glslName.span,
                                                "shader binding", pass.binds[b].glslName.value, passPath,
                                                pass.binds[b].glslName.value);
                        break;
                    }
                }
            }
        }

        for (size_t i = 0u; i < feat.passOutputs.size(); ++i)
        {
            const AstPassOutput& outBind = feat.passOutputs[i];
            if (FindPort(feat.outputs, outBind.outputName.name) == nullptr)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3017", outBind.outputName.span,
                                 "Pass output binds undeclared feature output '" + outBind.outputName.name + "'",
                                 feat.name.name, outBind.outputName.name);
            }
            for (size_t j = 0u; j < i; ++j)
            {
                if (feat.passOutputs[j].outputName.name == outBind.outputName.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3018", outBind.outputName.span, feat.passOutputs[j].outputName.span,
                                            "pass output binding", outBind.outputName.name, feat.name.name,
                                            outBind.outputName.name);
                    break;
                }
            }
        }

        for (const AstPortDecl& outPort : feat.outputs)
        {
            bool bound = false;
            for (const AstPassOutput& outBind : feat.passOutputs)
            {
                if (outBind.outputName.name == outPort.name.name)
                {
                    bound = true;
                    break;
                }
            }
            if (!bound)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3019", outPort.name.span,
                                 "Feature output '" + outPort.name.name + "' has no 'output' binding", feat.name.name,
                                 outPort.name.name);
            }
        }
    }

    void CheckPipeline(size_t moduleIndex, const AstPipelineDecl& pipeline)
    {
        for (size_t i = 0u; i < pipeline.inputs.size(); ++i)
        {
            const AstPortDecl& port = pipeline.inputs[i];
            for (size_t j = 0u; j < i; ++j)
            {
                if (pipeline.inputs[j].name.name == port.name.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3013", port.name.span, pipeline.inputs[j].name.span, "pipeline input",
                                            port.name.name, pipeline.name.name, port.name.name);
                    break;
                }
            }
            if (port.type.baseType == "texture" || port.type.baseType == "buffer")
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.span,
                                 "Pipeline input '" + port.name.name + "' cannot use build-scoped type '" + port.type.baseType
                                     + "'; pipeline inputs must be host types",
                                 pipeline.name.name, port.name.name);
            }
        }

        HeapVector<FeatureRef> stepTargets;
        stepTargets.resize(pipeline.steps.size());
        for (size_t i = 0u; i < pipeline.steps.size(); ++i)
        {
            for (size_t j = 0u; j < i; ++j)
            {
                if (pipeline.steps[i].name.name == pipeline.steps[j].name.name)
                {
                    EmitDuplicateDiagnostic(m_sink, "ZRL3014", pipeline.steps[i].name.span, pipeline.steps[j].name.span, "step",
                                            pipeline.steps[i].name.name, pipeline.name.name);
                    break;
                }
            }
            stepTargets[i] =
                ResolveStepFeatureType(moduleIndex, pipeline.steps[i].featureType, pipeline.steps[i].name.name, true);
        }

        PortLookupView scope;
        scope.inputs         = &pipeline.inputs;
        scope.settings       = nullptr;
        scope.steps          = &pipeline.steps;
        scope.stepTargets    = &stepTargets;
        scope.isFeatureScope = false;

        for (size_t i = 0u; i < pipeline.steps.size() && !m_sink.ShouldStop(); ++i)
        {
            CheckStep(moduleIndex, pipeline.steps[i], stepTargets[i], scope, {});
        }

        for (const AstPipelineResult& res : pipeline.results)
        {
            const size_t stepIdx = FindStepIndex(pipeline.steps, res.stepName.name);
            if (stepIdx == static_cast<size_t>(-1))
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3015", res.stepName.span,
                                 "Pipeline result references undeclared step '" + res.stepName.name + "'", pipeline.name.name);
            }
            else if (stepTargets[stepIdx].IsValid())
            {
                const AstFeatureDecl& targetFeat = GetFeature(stepTargets[stepIdx]);
                if (FindPort(targetFeat.outputs, res.pinName.name) == nullptr)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL3016", res.pinName.span,
                                     "Feature '" + targetFeat.name.name + "' has no output pin named '" + res.pinName.name
                                         + "'",
                                     res.stepName.name, res.pinName.name);
                }
            }
        }
    }

    struct FeatureExpansionMetrics
    {
        uint8_t  visitState{0u}; // 0=unvisited, 1=visiting, 2=visited
        uint32_t maxDepth{0u};
        uint64_t expandedSteps{0u};
    };

    struct CallFrame
    {
        size_t      flatIndex{0u};
        std::string featureName;
        SourceSpan  stepSpan;
    };

    void ComputeFeatureMetrics(size_t                               flatIndex,
                               const HeapVector<FeatureRef>&        flatRefs,
                               HeapVector<FeatureExpansionMetrics>& metrics,
                               HeapVector<CallFrame>&               callStack)
    {
        FeatureExpansionMetrics& self = metrics[flatIndex];
        if (self.visitState == 0u)
        {
            self.visitState             = 1u;
            const FeatureRef&     ref   = flatRefs[flatIndex];
            const AstFeatureDecl& feat  = GetFeature(ref);
            uint32_t              depth = 0u;
            uint64_t              steps = 0u;
            const uint64_t        cap   = static_cast<uint64_t>(m_options.limits.maxExpandedSteps) + 1u;

            for (const AstStepDecl& step : feat.steps)
            {
                if (m_sink.ShouldStop())
                {
                    break;
                }
                const FeatureRef target = ResolveStepFeatureType(ref.moduleIndex, step.featureType, {}, false);
                if (!target.IsValid())
                {
                    if (steps < cap)
                    {
                        ++steps;
                    }
                }
                else
                {
                    size_t childFlat = static_cast<size_t>(-1);
                    for (size_t k = 0u; k < flatRefs.size(); ++k)
                    {
                        if (flatRefs[k] == target)
                        {
                            childFlat = k;
                            break;
                        }
                    }
                    if (childFlat != static_cast<size_t>(-1))
                    {
                        if (metrics[childFlat].visitState == 1u)
                        {
                            Diagnostic diag;
                            diag.phase       = DiagnosticPhase::eResolve;
                            diag.severity    = DiagnosticSeverity::eError;
                            diag.id          = "ZRL3033";
                            diag.location    = step.featureType.span;
                            diag.featurePath = feat.name.name + "/" + step.name.name;
                            diag.message = "Recursive feature instantiation involving '" + GetFeature(target).name.name + "'";
                            for (const CallFrame& frame : callStack)
                            {
                                DiagnosticNote note;
                                note.location = frame.stepSpan;
                                note.message  = "Instantiated from feature '" + frame.featureName + "'";
                                diag.notes.push_back(std::move(note));
                            }
                            m_sink.Emit(std::move(diag));
                        }
                        else if (callStack.size() >= m_options.limits.maxSubgraphDepth)
                        {
                            depth = m_options.limits.maxSubgraphDepth + 1u;
                        }
                        else
                        {
                            CallFrame frame;
                            frame.flatIndex   = flatIndex;
                            frame.featureName = feat.name.name;
                            frame.stepSpan    = step.span;
                            callStack.push_back(std::move(frame));
                            ComputeFeatureMetrics(childFlat, flatRefs, metrics, callStack);
                            callStack.pop_back();

                            const uint32_t candidateDepth = metrics[childFlat].maxDepth + 1u;
                            if (candidateDepth > depth)
                            {
                                depth = candidateDepth;
                            }
                            const uint64_t childSteps = metrics[childFlat].expandedSteps;
                            steps                     = (steps + childSteps > cap) ? cap : (steps + childSteps);
                        }
                    }
                }
            }

            self.maxDepth      = depth;
            self.expandedSteps = steps;
            self.visitState    = 2u;

            if (depth > m_options.limits.maxSubgraphDepth)
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL0011", feat.name.span,
                                 "Feature subgraph nesting depth exceeds configured limit", feat.name.name);
            }
            if (steps > static_cast<uint64_t>(m_options.limits.maxExpandedSteps))
            {
                m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL0012", feat.name.span,
                                 "Expanded step count exceeds configured limit", feat.name.name);
            }
        }
    }

    void CheckSubgraphRecursionAndBudgets()
    {
        HeapVector<FeatureRef> flatRefs;
        for (size_t modIdx = 0u; modIdx < m_program.modules.size(); ++modIdx)
        {
            for (size_t fIdx = 0u; fIdx < m_program.modules[modIdx].features.size(); ++fIdx)
            {
                FeatureRef ref;
                ref.moduleIndex  = modIdx;
                ref.featureIndex = fIdx;
                flatRefs.push_back(ref);
            }
        }

        HeapVector<FeatureExpansionMetrics> metrics;
        metrics.resize(flatRefs.size());
        HeapVector<CallFrame> callStack;

        for (size_t i = 0u; i < flatRefs.size() && !m_sink.ShouldStop(); ++i)
        {
            if (metrics[i].visitState == 0u)
            {
                ComputeFeatureMetrics(i, flatRefs, metrics, callStack);
            }
        }

        // Also validate root pipelines against subgraph depth & expanded step limits.
        if (!m_program.modules.empty() && !m_sink.ShouldStop())
        {
            const AstModule& root = m_program.modules[0];
            const uint64_t   cap  = static_cast<uint64_t>(m_options.limits.maxExpandedSteps) + 1u;
            for (const AstPipelineDecl& pipeline : root.pipelines)
            {
                uint32_t maxDepth      = 0u;
                uint64_t expandedSteps = 0u;
                for (const AstStepDecl& step : pipeline.steps)
                {
                    const FeatureRef target = ResolveStepFeatureType(0u, step.featureType, {}, false);
                    if (!target.IsValid())
                    {
                        if (expandedSteps < cap)
                        {
                            ++expandedSteps;
                        }
                    }
                    else
                    {
                        for (size_t k = 0u; k < flatRefs.size(); ++k)
                        {
                            if (flatRefs[k] == target)
                            {
                                const uint32_t stepDepth = metrics[k].maxDepth + 1u;
                                if (stepDepth > maxDepth)
                                {
                                    maxDepth = stepDepth;
                                }
                                expandedSteps = (expandedSteps + metrics[k].expandedSteps > cap)
                                                  ? cap
                                                  : (expandedSteps + metrics[k].expandedSteps);
                                break;
                            }
                        }
                    }
                }
                if (maxDepth > m_options.limits.maxSubgraphDepth)
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL0011", pipeline.name.span,
                                     "Pipeline subgraph nesting depth exceeds configured limit", pipeline.name.name);
                }
                if (expandedSteps > static_cast<uint64_t>(m_options.limits.maxExpandedSteps))
                {
                    m_sink.EmitError(DiagnosticPhase::eResolve, "ZRL0012", pipeline.name.span,
                                     "Pipeline expanded step count exceeds configured limit", pipeline.name.name);
                }
            }
        }
    }

    const LoadedProgram&    m_program;
    const CompileOptions&   m_options;
    DiagnosticSink&         m_sink;
    HeapVector<ModuleScope> m_scopes;
};
} // namespace

FeatureRef ProgramResolution::ResolveFeature(const LoadedProgram&    program,
                                             size_t                  moduleIndex,
                                             const AstQualifiedName& qname) const
{
    FeatureRef resolved;
    if (moduleIndex < scopes.size())
    {
        const ModuleScope& scope = scopes[moduleIndex];
        if (!qname.qualifier.empty())
        {
            for (const ImportAliasEntry& alias : scope.aliases)
            {
                if (alias.alias == qname.qualifier && alias.targetModuleIndex < program.modules.size())
                {
                    const AstModule& targetMod = program.modules[alias.targetModuleIndex];
                    for (size_t fIdx = 0u; fIdx < targetMod.features.size(); ++fIdx)
                    {
                        if (targetMod.features[fIdx].name.name == qname.name)
                        {
                            resolved.moduleIndex  = alias.targetModuleIndex;
                            resolved.featureIndex = fIdx;
                            break;
                        }
                    }
                    break;
                }
            }
        }
        else
        {
            for (const UnqualifiedFeatureEntry& entry : scope.unqualifiedFeatures)
            {
                if (entry.name == qname.name && entry.targets.size() == 1u)
                {
                    resolved = entry.targets[0];
                    break;
                }
            }
        }
    }
    return resolved;
}

void CheckProgramSyntaxAndNames(const LoadedProgram&  program,
                                const CompileOptions& options,
                                DiagnosticSink&       sink,
                                ProgramResolution*    outResolution)
{
    CheckerState checker(program, options, sink);
    checker.Run(outResolution);
}
} // namespace zen::zrl::detail
