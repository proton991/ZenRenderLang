#include "StockExternalAuthoredFixture.h"
#include <ZenRenderLang/Compiler.h>
#include <ZenRender/Renderer/ScenePipeline.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace
{
bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
}

bool ReadTextFile(const std::string& path, std::string& outText)
{
    bool          ok = false;
    std::ifstream in(path, std::ios::binary);
    outText.clear();
    if (in.is_open())
    {
        std::ostringstream oss;
        oss << in.rdbuf();
        outText = oss.str();
        ok      = true;
    }
    return ok;
}

struct NormalizedPort
{
    std::string     name;
    std::string     hostTypeName;
    std::type_index type{typeid(void)};
    DataFormat      format{DataFormat::eUndefined};

    bool operator==(const NormalizedPort& other) const
    {
        return name == other.name && hostTypeName == other.hostTypeName && type == other.type && format == other.format;
    }
};

struct NormalizedSource
{
    std::string instance;
    std::string port;

    bool operator==(const NormalizedSource& other) const
    {
        return instance == other.instance && port == other.port;
    }
};

struct NormalizedConnection
{
    std::string      pin;
    NormalizedSource source;

    bool operator==(const NormalizedConnection& other) const
    {
        return pin == other.pin && source == other.source;
    }
};

struct NormalizedParameter
{
    std::string                                      name;
    std::variant<bool, uint32_t, float, zen::NameID> value;

    bool operator==(const NormalizedParameter& other) const
    {
        return name == other.name && value == other.value;
    }
};

struct NormalizedStep
{
    std::string                           instance;
    std::string                           type;
    std::string                           enabledBy;
    bool                                  disabled{false};
    zen::HeapVector<NormalizedConnection> inputs;
    zen::HeapVector<NormalizedConnection> bypass;
    zen::HeapVector<NormalizedParameter>  parameters;

    bool operator==(const NormalizedStep& other) const
    {
        bool equal = instance == other.instance && type == other.type && enabledBy == other.enabledBy
                  && disabled == other.disabled && inputs.size() == other.inputs.size() && bypass.size() == other.bypass.size()
                  && parameters.size() == other.parameters.size();
        for (size_t i = 0u; equal && i < inputs.size(); ++i)
        {
            equal = inputs[i] == other.inputs[i];
        }
        for (size_t i = 0u; equal && i < bypass.size(); ++i)
        {
            equal = bypass[i] == other.bypass[i];
        }
        for (size_t i = 0u; equal && i < parameters.size(); ++i)
        {
            equal = parameters[i] == other.parameters[i];
        }
        return equal;
    }
};

struct NormalizedGraph
{
    zen::HeapVector<NormalizedPort>   inputs;
    zen::HeapVector<std::string>      capabilities;
    zen::HeapVector<NormalizedStep>   steps;
    zen::HeapVector<NormalizedSource> results;

    bool operator==(const NormalizedGraph& other) const
    {
        bool equal = inputs.size() == other.inputs.size() && capabilities.size() == other.capabilities.size()
                  && steps.size() == other.steps.size() && results.size() == other.results.size();
        for (size_t i = 0u; equal && i < inputs.size(); ++i)
        {
            equal = inputs[i] == other.inputs[i];
        }
        for (size_t i = 0u; equal && i < capabilities.size(); ++i)
        {
            equal = capabilities[i] == other.capabilities[i];
        }
        for (size_t i = 0u; equal && i < steps.size(); ++i)
        {
            equal = steps[i] == other.steps[i];
        }
        for (size_t i = 0u; equal && i < results.size(); ++i)
        {
            equal = results[i] == other.results[i];
        }
        return equal;
    }
};

struct OutputAlias
{
    std::string      scopedInstance;
    std::string      outputPin;
    NormalizedSource resolved;
};

const zen::rc::RenderSubgraph* FindSubgraph(const zen::rc::RenderPipeline& pipeline, zen::NameID name)
{
    const zen::rc::RenderSubgraph* found = nullptr;
    for (const zen::rc::RenderSubgraph& sub : pipeline.subgraphs)
    {
        if (sub.name == name)
        {
            found = &sub;
            break;
        }
    }
    return found;
}

std::string StripKnownPrefix(std::string_view name, std::string_view stripPrefix)
{
    std::string out(name);
    if (!stripPrefix.empty() && name.starts_with(stripPrefix))
    {
        out.assign(name.substr(stripPrefix.size()));
    }
    return out;
}

NormalizedSource ResolveScopedSource(const zen::rc::RenderSource&                 src,
                                     std::string_view                             scopePrefix,
                                     const zen::HeapVector<NormalizedConnection>& boundaryInputs,
                                     const zen::HeapVector<OutputAlias>&          outputAliases)
{
    NormalizedSource resolved;
    if (src.instance.IsNone())
    {
        const std::string_view pinName(src.port);
        bool                   mapped = false;
        for (const NormalizedConnection& bnd : boundaryInputs)
        {
            if (bnd.pin == pinName)
            {
                resolved = bnd.source;
                mapped   = true;
                break;
            }
        }
        if (!mapped)
        {
            resolved.port = std::string(pinName);
        }
    }
    else
    {
        std::string fullInst(scopePrefix);
        fullInst.append(src.instance.CStr());
        const std::string_view portName(src.port);

        bool aliased = false;
        for (const OutputAlias& alias : outputAliases)
        {
            if (alias.scopedInstance == fullInst && alias.outputPin == portName)
            {
                resolved = alias.resolved;
                aliased  = true;
                break;
            }
        }
        if (!aliased)
        {
            resolved.instance = fullInst;
            resolved.port     = std::string(portName);
        }
    }
    return resolved;
}

zen::HeapVector<NormalizedParameter> ResolveEffectiveParameters(const zen::HeapVector<zen::rc::RenderParameter>& defaults,
                                                                const zen::HeapVector<zen::rc::RenderParameter>& overrides,
                                                                const zen::HeapVector<NormalizedParameter>&      enclosing)
{
    zen::HeapVector<NormalizedParameter> resolved;
    for (const zen::rc::RenderParameter& def : defaults)
    {
        NormalizedParameter entry;
        entry.name  = def.name.CStr();
        entry.value = def.value;
        for (const zen::rc::RenderParameter& ov : overrides)
        {
            if (ov.name == def.name)
            {
                if (!ov.exposed.IsNone())
                {
                    const std::string_view expName(ov.exposed);
                    for (const NormalizedParameter& parentParam : enclosing)
                    {
                        if (parentParam.name == expName)
                        {
                            entry.value = parentParam.value;
                            break;
                        }
                    }
                }
                else
                {
                    entry.value = ov.value;
                }
                break;
            }
        }
        resolved.push_back(std::move(entry));
    }
    std::sort(resolved.begin(), resolved.end(),
              [](const NormalizedParameter& a, const NormalizedParameter& b) { return a.name < b.name; });
    return resolved;
}

void ExpandScopeSteps(const zen::rc::RenderPipeline&               pipeline,
                      const zen::HeapVector<zen::rc::RenderStep>&  steps,
                      std::string_view                             scopePrefix,
                      const zen::HeapVector<NormalizedConnection>& boundaryInputs,
                      const zen::HeapVector<NormalizedParameter>&  enclosingParams,
                      zen::HeapVector<OutputAlias>&                outputAliases,
                      zen::HeapVector<NormalizedStep>&             outSteps)
{
    // First register subgraph output aliases (recursive expansion), so sibling consumers resolve through subgraph outputs.
    for (const zen::rc::RenderStep& step : steps)
    {
        const zen::rc::RenderSubgraph* sub = FindSubgraph(pipeline, step.type);
        if (sub == nullptr)
        {
            continue;
        }
        std::string subInst(scopePrefix);
        subInst.append(step.name.CStr());
        std::string childPrefix = subInst + "/";

        zen::HeapVector<NormalizedConnection> subBoundary;
        for (const zen::rc::RenderConnection& conn : step.inputs)
        {
            NormalizedConnection nc;
            nc.pin    = conn.name.CStr();
            nc.source = ResolveScopedSource(conn.source, scopePrefix, boundaryInputs, outputAliases);
            subBoundary.push_back(std::move(nc));
        }

        const zen::HeapVector<NormalizedParameter> subParams =
            ResolveEffectiveParameters(sub->defaults, step.parameters, enclosingParams);

        ExpandScopeSteps(pipeline, sub->steps, childPrefix, subBoundary, subParams, outputAliases, outSteps);

        for (const zen::rc::RenderConnection& res : sub->results)
        {
            OutputAlias alias;
            alias.scopedInstance = subInst;
            alias.outputPin      = res.name.CStr();
            alias.resolved       = ResolveScopedSource(res.source, childPrefix, subBoundary, outputAliases);
            outputAliases.push_back(std::move(alias));
        }
    }

    for (const zen::rc::RenderStep& step : steps)
    {
        if (FindSubgraph(pipeline, step.type) != nullptr)
        {
            continue;
        }
        const zen::rc::RenderFeatureType* nativeType = pipeline.registry.Find(step.type);
        NormalizedStep                    ns;
        ns.instance  = std::string(scopePrefix) + step.name.CStr();
        ns.type      = step.type.CStr();
        ns.enabledBy = step.enabledBy.IsNone() ? std::string() : std::string(step.enabledBy.CStr());
        ns.disabled  = step.disabled;

        for (const zen::rc::RenderConnection& conn : step.inputs)
        {
            NormalizedConnection nc;
            nc.pin    = conn.name.CStr();
            nc.source = ResolveScopedSource(conn.source, scopePrefix, boundaryInputs, outputAliases);
            ns.inputs.push_back(std::move(nc));
        }
        std::sort(ns.inputs.begin(), ns.inputs.end(),
                  [](const NormalizedConnection& a, const NormalizedConnection& b) { return a.pin < b.pin; });

        for (const zen::rc::RenderConnection& byp : step.bypass)
        {
            NormalizedConnection nc;
            nc.pin    = byp.name.CStr();
            nc.source = ResolveScopedSource(byp.source, scopePrefix, boundaryInputs, outputAliases);
            ns.bypass.push_back(std::move(nc));
        }
        std::sort(ns.bypass.begin(), ns.bypass.end(),
                  [](const NormalizedConnection& a, const NormalizedConnection& b) { return a.pin < b.pin; });

        if (nativeType != nullptr)
        {
            ns.parameters = ResolveEffectiveParameters(nativeType->defaults, step.parameters, enclosingParams);
        }
        outSteps.push_back(std::move(ns));
    }
}

NormalizedGraph NormalizePipeline(const zen::rc::RenderPipeline& pipeline, std::string_view stripPrefix = {})
{
    NormalizedGraph graph;
    for (const zen::rc::RenderPort& port : pipeline.inputs)
    {
        NormalizedPort np;
        np.name                 = port.name.CStr();
        const zen::NameID hName = pipeline.registry.HostName(port.type);
        np.hostTypeName         = hName.IsNone() ? std::string() : std::string(hName.CStr());
        np.type                 = port.type;
        np.format               = port.format;
        graph.inputs.push_back(std::move(np));
    }
    std::sort(graph.inputs.begin(), graph.inputs.end(),
              [](const NormalizedPort& a, const NormalizedPort& b) { return a.name < b.name; });

    for (const zen::NameID cap : pipeline.capabilities)
    {
        graph.capabilities.push_back(cap.CStr());
    }
    std::sort(graph.capabilities.begin(), graph.capabilities.end());

    zen::HeapVector<NormalizedConnection> rootBoundary;
    zen::HeapVector<NormalizedParameter>  rootParams;
    zen::HeapVector<OutputAlias>          aliases;
    ExpandScopeSteps(pipeline, pipeline.steps, {}, rootBoundary, rootParams, aliases, graph.steps);

    for (NormalizedStep& step : graph.steps)
    {
        step.instance = StripKnownPrefix(step.instance, stripPrefix);
        for (NormalizedConnection& conn : step.inputs)
        {
            conn.source.instance = StripKnownPrefix(conn.source.instance, stripPrefix);
        }
        for (NormalizedConnection& byp : step.bypass)
        {
            byp.source.instance = StripKnownPrefix(byp.source.instance, stripPrefix);
        }
    }
    std::sort(graph.steps.begin(), graph.steps.end(),
              [](const NormalizedStep& a, const NormalizedStep& b) { return a.instance < b.instance; });

    for (const zen::rc::RenderSource& res : pipeline.results)
    {
        NormalizedSource ns = ResolveScopedSource(res, {}, rootBoundary, aliases);
        ns.instance         = StripKnownPrefix(ns.instance, stripPrefix);
        graph.results.push_back(std::move(ns));
    }
    return graph;
}

struct VisitedNativeStep
{
    std::string instance;
    std::string type;
    bool        conditional{false};
    bool        requested{false};
    bool        feedsResult{false};

    bool operator==(const VisitedNativeStep& other) const
    {
        return instance == other.instance && type == other.type && conditional == other.conditional
            && requested == other.requested && feedsResult == other.feedsResult;
    }
};

bool CollectVisited(const zen::rc::RenderPipeline&      pipeline,
                    zen::HeapVector<VisitedNativeStep>& outVisited,
                    std::string_view                    stripPrefix = {})
{
    outVisited.clear();
    zen::rc::RenderDiagnostic diag;
    const bool ok = pipeline.Validate(diag, {},
                                      [&outVisited, stripPrefix](zen::NameID instance, const zen::rc::RenderFeatureType& type,
                                                                 bool conditional, bool requested, bool feedsResult) {
                                          VisitedNativeStep entry;
                                          entry.instance    = StripKnownPrefix(instance.CStr(), stripPrefix);
                                          entry.type        = type.name.CStr();
                                          entry.conditional = conditional;
                                          entry.requested   = requested;
                                          entry.feedsResult = feedsResult;
                                          outVisited.push_back(std::move(entry));
                                      });
    std::sort(outVisited.begin(), outVisited.end(),
              [](const VisitedNativeStep& a, const VisitedNativeStep& b) { return a.instance < b.instance; });
    return ok;
}
} // namespace

int main()
{
    // Obtain trusted registry ONLY from reference CreateScenePipeline; never copy steps/inputs/results into ZRL candidates.
    zen::rc::RenderPipeline   cppRef;
    zen::rc::RenderDiagnostic diagnostic;
    bool ok = Expect(zen::rc::CreateScenePipeline(cppRef) && cppRef.Validate(diagnostic),
                     "Created and validated C++ stock scene reference pipeline")
           && Expect(cppRef.inputs.size() == 10u && cppRef.steps.size() == 18u && cppRef.results.size() == 1u,
                     "C++ stock reference has 10 inputs, 18 steps, 1 result");

    const zen::rc::RenderFeatureRegistry stockRegistry = cppRef.registry;
    const NormalizedGraph                cppNorm       = NormalizePipeline(cppRef);
    zen::HeapVector<VisitedNativeStep>   cppVisited;
    ok = ok
      && Expect(CollectVisited(cppRef, cppVisited) && cppVisited.size() == 18u,
                "Collected 18 visited native steps from C++ stock reference");

    zen::zrl::Compiler compiler;

    // 1. Empty pipeline still fails via RenderPipeline::Validate (ZRL6001).
    {
        const zen::zrl::CompileResult emptyRes = compiler.Compile({"stock_probe.zrl", "pipeline StockProbe {}"}, stockRegistry);
        ok                                     = ok
                                              && Expect(!emptyRes.Succeeded() && !emptyRes.diagnostics.empty() && emptyRes.diagnostics[0].id == "ZRL6001"
                                                            && emptyRes.candidate.steps.empty(),
                                                        "Empty stock pipeline fails validation with ZRL6001");
    }

    // 2. Handwritten flat stock ZRL pipeline matches C++ reference after normalization + Validate visitor + Save/Load/Save.
    const std::string flatPath = std::string(ZRL_SOURCE_DIR) + "/Examples/Stock/StockScene.zrl";
    {
        const zen::zrl::CompileResult flatRes       = compiler.CompileFile(flatPath, stockRegistry);
        ok                                          = ok
                                                   && Expect(flatRes.Succeeded() && flatRes.entryPipelineName == "StockScene" && flatRes.diagnostics.empty(),
                                                             "Compiled flat StockScene.zrl from source")
                                                   && Expect(flatRes.candidate.inputs.size() == 10u && flatRes.candidate.steps.size() == 18u
                                                                 && flatRes.candidate.subgraphs.empty() && flatRes.candidate.results.size() == 1u
                                                                 && flatRes.candidate.results[0].instance == zen::NameID("Presentation")
                                                                 && flatRes.candidate.results[0].port == zen::NameID("color"),
                                                             "Flat ZRL stock pipeline has 10 inputs, 18 steps, 0 subgraphs, Presentation.color result");

        const NormalizedGraph              flatNorm = NormalizePipeline(flatRes.candidate);
        zen::HeapVector<VisitedNativeStep> flatVisited;
        ok = ok && Expect(flatNorm == cppNorm, "Normalized flat ZRL stock graph equals C++ reference exactly")
          && Expect(CollectVisited(flatRes.candidate, flatVisited) && flatVisited.size() == cppVisited.size(),
                    "Flat ZRL Validate visitor reports 18 native steps");
        for (size_t i = 0u; ok && i < cppVisited.size(); ++i)
        {
            ok = Expect(flatVisited[i] == cppVisited[i], "Flat ZRL visited step flags match C++ reference");
        }

        // Deterministic Save -> Load -> Save with fresh stock registry
        zen::rc::RenderPipeline freshRef;
        std::string             bytes1;
        std::string             bytes2;
        std::string             err;
        zen::rc::RenderPipeline reloaded;
        ok = ok
          && Expect(zen::rc::CreateScenePipeline(freshRef) && flatRes.candidate.Save(bytes1, err)
                        && reloaded.Load(bytes1, freshRef.registry, err) && reloaded.Validate(diagnostic)
                        && reloaded.Save(bytes2, err) && bytes1 == bytes2,
                    "Flat ZRL stock pipeline Save/Load/Save is byte-identical");
    }

    // 3. Handwritten GI-grouped stock ZRL pipeline (importing ScreenProbeGI.zrl) matches expanded C++ reference.
    const std::string groupedPath = std::string(ZRL_SOURCE_DIR) + "/Examples/Stock/StockSceneGroupedGI.zrl";
    {
        const zen::zrl::CompileResult groupedRes = compiler.CompileFile(groupedPath, stockRegistry);
        ok                                       = ok
                                                && Expect(groupedRes.Succeeded() && groupedRes.entryPipelineName == "StockSceneGroupedGI"
                                                              && groupedRes.diagnostics.empty() && groupedRes.dependencies.size() == 2u,
                                                          "Compiled GI-grouped StockSceneGroupedGI.zrl + ScreenProbeGI.zrl")
                                                && Expect(groupedRes.candidate.inputs.size() == 10u && groupedRes.candidate.steps.size() == 15u
                                                              && groupedRes.candidate.subgraphs.size() == 1u
                                                              && groupedRes.candidate.subgraphs[0].name == zen::NameID("ScreenProbeGI")
                                                              && groupedRes.candidate.results.size() == 1u,
                                                          "GI-grouped stock pipeline lowers 1 ScreenProbeGI subgraph + 15 root steps (18 expanded)");

        // Confirm raw visited names include the 4 GI/* nested instances
        uint32_t   giPrefixedCount = 0u;
        const bool rawValid        = groupedRes.candidate.Validate(
            diagnostic, {}, [&giPrefixedCount](zen::NameID instance, const zen::rc::RenderFeatureType&, bool, bool, bool) {
                const std::string_view name(instance);
                if (name == "GI/ScreenProbe" || name == "GI/GlossyReflections" || name == "GI/ScreenProbeGather"
                    || name == "GI/PixelGather")
                {
                    ++giPrefixedCount;
                }
            });
        ok = ok && Expect(rawValid && giPrefixedCount == 4u, "GI-grouped Validate expands all 4 GI/* nested instances");

        const NormalizedGraph              groupedNorm = NormalizePipeline(groupedRes.candidate, "GI/");
        zen::HeapVector<VisitedNativeStep> groupedVisited;
        ok = ok && Expect(groupedNorm == cppNorm, "Expanded normalized GI-grouped ZRL graph equals C++ reference exactly")
          && Expect(CollectVisited(groupedRes.candidate, groupedVisited, "GI/") && groupedVisited.size() == cppVisited.size(),
                    "Expanded GI-grouped Validate visitor matches C++ 18 native steps");
        for (size_t i = 0u; ok && i < cppVisited.size(); ++i)
        {
            ok = Expect(groupedVisited[i] == cppVisited[i], "Expanded GI-grouped visited flags match C++ reference");
        }

        // Deterministic Save -> Load -> Save for GI-grouped stock pipeline
        std::string             bytes1;
        std::string             bytes2;
        std::string             err;
        zen::rc::RenderPipeline reloaded;
        ok = ok
          && Expect(groupedRes.candidate.Save(bytes1, err) && reloaded.Load(bytes1, stockRegistry, err)
                        && reloaded.Validate(diagnostic) && reloaded.Save(bytes2, err) && bytes1 == bytes2,
                    "GI-grouped ZRL stock pipeline Save/Load/Save is byte-identical");
    }

    // 4. ScenePipeline regression: wiring ScreenProbeGather.probeSources directly to Lighting.sources MUST be rejected
    //    in both flat ZRL (Lighting.sources) and GI-grouped ZRL (GI.sources -> ScreenProbeGI.zrl result line).
    {
        std::string flatText;
        ok = ok && Expect(ReadTextFile(flatPath, flatText), "Read flat StockScene.zrl for mutation tests");
        const std::string needle = "sources    = PixelGather.sources;";
        const size_t      pos    = flatText.find(needle);
        ok = ok && Expect(pos != std::string::npos, "Found Lighting.sources binding in flat StockScene.zrl");
        if (ok)
        {
            std::string badFlat = flatText;
            badFlat.replace(pos, needle.size(), "sources    = ScreenProbeGather.probeSources;");
            const zen::zrl::CompileResult badRes = compiler.Compile({flatPath, badFlat}, stockRegistry);
            ok                                   = ok
                                                && Expect(!badRes.Succeeded() && badRes.diagnostics.size() == 1u && badRes.diagnostics[0].id == "ZRL6001"
                                                              && badRes.diagnostics[0].featurePath == "Lighting" && badRes.diagnostics[0].pin == "sources",
                                                          "Flat ZRL rejects wiring ScreenProbeGather.probeSources straight to Lighting.sources");
        }

        // Grouped GI regression via MemorySourceResolver
        std::string       groupedText;
        std::string       giLibText;
        const std::string giLibPath = std::string(ZRL_SOURCE_DIR) + "/Examples/Stock/ScreenProbeGI.zrl";
        ok                          = ok
                                   && Expect(ReadTextFile(groupedPath, groupedText) && ReadTextFile(giLibPath, giLibText),
                                             "Read grouped stock ZRL files for GI regression");
        const std::string giNeedle  = "result sources = PixelGather.sources;";
        const size_t      giPos     = giLibText.find(giNeedle);
        ok                          = ok && Expect(giPos != std::string::npos, "Found ScreenProbeGI result binding");
        if (ok)
        {
            std::string badGiLib = giLibText;
            badGiLib.replace(giPos, giNeedle.size(), "result sources = ScreenProbeGather.probeSources;");

            zen::zrl::MemorySourceResolver mem;
            mem.AddFile("ScreenProbeGI.zrl", badGiLib);
            mem.AddFile("StockSceneGroupedGI.zrl", groupedText);
            zen::zrl::CompileOptions opts;
            opts.resolver                        = &mem;
            const zen::zrl::CompileResult badRes = compiler.CompileFile("StockSceneGroupedGI.zrl", stockRegistry, {}, opts);
            ok                                   = ok
                                                && Expect(!badRes.Succeeded() && badRes.diagnostics.size() == 1u && badRes.diagnostics[0].id == "ZRL6001"
                                                              && badRes.diagnostics[0].featurePath == "GI" && badRes.diagnostics[0].pin == "sources"
                                                              && badRes.diagnostics[0].location.file == "ScreenProbeGI.zrl"
                                                              && !badRes.diagnostics[0].notes.empty(),
                                                          "GI-grouped ZRL rejects wiring ScreenProbeGather.probeSources directly to GI.sources with nested "
                                                          "diagnostic in ScreenProbeGI.zrl");
        }

        // 5. Mutating one valid connection or setting MUST change the normalized comparison!
        if (ok)
        {
            // 5a. Mutate Skybox setting visible = false
            std::string       skyOffFlat = flatText;
            const std::string skyNeedle  = "color     = Workspace.color;";
            const size_t      skyPos     = skyOffFlat.find(skyNeedle);
            ok = ok && Expect(skyPos != std::string::npos, "Found Skybox color binding for setting mutation");
            if (ok)
            {
                skyOffFlat.replace(skyPos, skyNeedle.size(), "color     = Workspace.color;\n        setting visible = false;");
                const zen::zrl::CompileResult skyOffRes = compiler.Compile({flatPath, skyOffFlat}, stockRegistry);
                ok                                      = ok
                                                       && Expect(skyOffRes.Succeeded() && !(NormalizePipeline(skyOffRes.candidate) == cppNorm),
                                                                 "Mutating Skybox.visible=false changes normalized graph comparison");
            }

            // 5b. Mutate one valid connection (Presentation.color = ToneMapping.color instead of Debug.color)
            std::string       connMutFlat = flatText;
            const std::string presNeedle  = "color        = Debug.color;";
            const size_t      presPos     = connMutFlat.find(presNeedle);
            ok = ok && Expect(presPos != std::string::npos, "Found Presentation.color binding for connection mutation");
            if (ok)
            {
                connMutFlat.replace(presPos, presNeedle.size(), "color        = ToneMapping.color;");
                const zen::zrl::CompileResult connMutRes = compiler.Compile({flatPath, connMutFlat}, stockRegistry);
                ok                                       = ok
                                                        && Expect(connMutRes.Succeeded() && !(NormalizePipeline(connMutRes.candidate) == cppNorm),
                                                                  "Mutating one valid source connection changes normalized graph comparison");
            }
        }
    }

    // 6. Importing Examples/Spec/03_typed_gi_bundle.zrl via importRoots compiles cleanly against stock registry.
    {
        std::string groupedText;
        ok = ok && Expect(ReadTextFile(groupedPath, groupedText), "Read grouped ZRL for Spec/03 import test");
        const std::string impNeedle = "import \"ScreenProbeGI.zrl\" as GI;";
        const size_t      impPos    = groupedText.find(impNeedle);
        if (ok && impPos != std::string::npos)
        {
            std::string specImportText = groupedText;
            specImportText.replace(impPos, impNeedle.size(), "import \"03_typed_gi_bundle.zrl\" as GI;");
            zen::zrl::CompileOptions opts;
            opts.importRoots.push_back(std::string(ZRL_SOURCE_DIR) + "/Examples/Spec");
            const zen::zrl::CompileResult specRes =
                compiler.Compile({"stock_spec_gi.zrl", specImportText}, stockRegistry, {}, opts);
            ok = ok
              && Expect(specRes.Succeeded() && NormalizePipeline(specRes.candidate, "GI/") == cppNorm,
                        "Importing Examples/Spec/03_typed_gi_bundle.zrl compiles and matches C++ stock reference");
        }
    }

    // 7. M7: File-based stock composition asset Save -> Load (native registry alone) -> Save + separate layout sidecar
    //    + visual edit export to separate asset leaving .zrl untouched.
    if (ok)
    {
        const std::filesystem::path assetDir = std::filesystem::path(ZRL_TEST_TMP_DIR) / "m7_stock_assets";
        std::error_code             ec;
        std::filesystem::remove_all(assetDir, ec);
        std::filesystem::create_directories(assetDir, ec);

        const zen::zrl::CompileResult flatRes    = compiler.CompileFile(flatPath, stockRegistry);
        const zen::zrl::CompileResult groupedRes = compiler.CompileFile(groupedPath, stockRegistry);
        ok =
            ok && Expect(flatRes.Succeeded() && groupedRes.Succeeded(), "Compiled flat & grouped stock ZRL for M7 asset tests");

        const std::string flatAsset1    = (assetDir / "StockScene.zenpipeline").generic_string();
        const std::string flatAsset2    = (assetDir / "StockScene.roundtrip.zenpipeline").generic_string();
        const std::string flatLayout    = (assetDir / "StockScene.zenpipeline.layout").generic_string();
        const std::string groupedAsset1 = (assetDir / "StockSceneGroupedGI.zenpipeline").generic_string();
        const std::string groupedAsset2 = (assetDir / "StockSceneGroupedGI.roundtrip.zenpipeline").generic_string();
        const std::string visualEditOut = (assetDir / "StockScene.sky_off_edit.zenpipeline").generic_string();

        zen::zrl::Diagnostic    ioErr;
        zen::rc::RenderPipeline nativeOnlyRef;
        ok = ok && Expect(zen::rc::CreateScenePipeline(nativeOnlyRef), "Built fresh native-only stock registry");

        // Write sidecar layout file beside flatAsset1 to confirm layout stays separate from .zenpipeline binary.
        {
            std::ofstream layoutOut(flatLayout, std::ios::binary | std::ios::trunc);
            layoutOut << "{\"zoom\":1.0,\"nodes\":{\"Skybox\":{\"x\":120,\"y\":240}}}\n";
        }

        zen::rc::RenderPipeline loadedFlat;
        std::string             flatBytes1;
        std::string             flatBytes2;
        ok = ok
          && Expect(zen::zrl::SavePipelineAtomic(flatRes.candidate, flatAsset1, ioErr),
                    "Saved flat stock composition to .zenpipeline file atomically")
          && Expect(zen::zrl::LoadPipelineBinary(flatAsset1, nativeOnlyRef.registry, loadedFlat, ioErr)
                        && loadedFlat.Validate(diagnostic),
                    "Loaded flat stock .zenpipeline with native registry alone")
          && Expect(zen::zrl::SavePipelineAtomic(loadedFlat, flatAsset2, ioErr),
                    "Re-saved loaded flat stock composition to second .zenpipeline file")
          && Expect(ReadTextFile(flatAsset1, flatBytes1) && ReadTextFile(flatAsset2, flatBytes2) && !flatBytes1.empty()
                        && flatBytes1 == flatBytes2 && flatBytes1.find("zoom") == std::string::npos,
                    "Flat stock .zenpipeline Save->Load->Save is byte-identical and keeps layout metadata separate")
          && Expect(NormalizePipeline(loadedFlat) == cppNorm,
                    "Loaded flat stock .zenpipeline matches normalized native reference");

        zen::rc::RenderPipeline loadedGrouped;
        std::string             groupedBytes1;
        std::string             groupedBytes2;
        ok = ok
          && Expect(zen::zrl::SavePipelineAtomic(groupedRes.candidate, groupedAsset1, ioErr),
                    "Saved GI-grouped stock composition to .zenpipeline file atomically")
          && Expect(zen::zrl::LoadPipelineBinary(groupedAsset1, nativeOnlyRef.registry, loadedGrouped, ioErr)
                        && loadedGrouped.Validate(diagnostic),
                    "Loaded GI-grouped stock .zenpipeline with native registry alone")
          && Expect(zen::zrl::SavePipelineAtomic(loadedGrouped, groupedAsset2, ioErr),
                    "Re-saved loaded GI-grouped stock composition")
          && Expect(ReadTextFile(groupedAsset1, groupedBytes1) && ReadTextFile(groupedAsset2, groupedBytes2)
                        && !groupedBytes1.empty() && groupedBytes1 == groupedBytes2,
                    "GI-grouped stock .zenpipeline Save->Load->Save is byte-identical")
          && Expect(NormalizePipeline(loadedGrouped, "GI/") == cppNorm,
                    "Loaded GI-grouped stock .zenpipeline matches expanded normalized native reference");

        // Export a simulated visual edit (Skybox.visible = false) to a separate asset; .zrl remains untouched.
        zen::rc::RenderPipeline visualEditPipe = loadedFlat;
        for (zen::rc::RenderStep& step : visualEditPipe.steps)
        {
            if (step.name == zen::NameID("Skybox"))
            {
                step.parameters.push_back({zen::NameID("visible"), false});
            }
        }
        zen::rc::RenderPipeline reloadedEdit;
        ok = ok
          && Expect(
                 visualEditPipe.Validate(diagnostic) && zen::zrl::SavePipelineAtomic(visualEditPipe, visualEditOut, ioErr)
                     && zen::zrl::LoadPipelineBinary(visualEditOut, nativeOnlyRef.registry, reloadedEdit, ioErr)
                     && reloadedEdit.Validate(diagnostic) && !(NormalizePipeline(reloadedEdit) == cppNorm),
                 "Visual edit exported to separate .zenpipeline loads with native registry and reflects Skybox.visible=false");

        std::filesystem::remove_all(assetDir, ec);
    }

    // 8. M7: Stock candidate referencing an external pass-defined authored feature fails safely against
    //    the trusted native registry alone (unknown feature type), and valid stock composition recovers cleanly.
    if (ok)
    {
        std::string flatText;
        std::string authoredStockSrc;
        ok = ok
          && Expect(ReadTextFile(flatPath, flatText)
                        && zen::zrl::test::BuildStockWithExternalAuthoredFeature(flatText, authoredStockSrc),
                    "Built stock ZRL candidate with external authored feature");
        if (ok)
        {
            const zen::zrl::CompileResult authoredRes =
                compiler.Compile({"stock_with_authored.zrl", authoredStockSrc}, stockRegistry);
            ok = ok
              && Expect(authoredRes.Succeeded() && authoredRes.hasAuthoredFeatures && authoredRes.authoredFeatures.size() == 1u
                            && authoredRes.authoredFeatures[0] == "ExternalStockOverlay",
                        "Stock candidate with external authored pass feature compiles for generic Renderer");

            // Trusted native registry alone MUST reject the unknown external pass-defined type.
            zen::rc::RenderPipeline   trustedCandidate;
            zen::rc::RenderDiagnostic trustedDiag;
            ok = ok && Expect(zen::rc::CreateScenePipeline(trustedCandidate), "Created trusted native candidate");
            if (ok)
            {
                trustedCandidate.steps        = authoredRes.candidate.steps;
                trustedCandidate.subgraphs    = authoredRes.candidate.subgraphs;
                trustedCandidate.results      = authoredRes.candidate.results;
                trustedCandidate.capabilities = authoredRes.candidate.capabilities;
                ok                            = ok
                                             && Expect(!trustedCandidate.Validate(trustedDiag)
                                                           && trustedDiag.message.find("Unknown feature 'ExternalStockOverlay'") != std::string::npos,
                                                       "Trusted native stock registry rejects unknown external pass-defined feature safely");
            }

            // Valid recovery with stock composition.
            const zen::zrl::CompileResult recoveryRes = compiler.CompileFile(flatPath, stockRegistry);
            ok                                        = ok
                                                     && Expect(recoveryRes.Succeeded() && NormalizePipeline(recoveryRes.candidate) == cppNorm,
                                                               "Valid stock composition recovers cleanly after external authored feature rejection");
        }
    }

    if (!ok)
    {
        std::fprintf(stderr, "Stock profile parity & normalization tests failed.\n");
    }
    return ok ? 0 : 1;
}
