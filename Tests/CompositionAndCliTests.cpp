#include "Profiles/HostProfiles.h"
#include "ZenRenderLang/Compiler.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <Windows.h>
#endif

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

std::filesystem::path Utf8Path(std::string_view utf8)
{
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

bool WriteBytesFile(const std::filesystem::path& path, std::string_view content)
{
    bool            ok = false;
    std::error_code ec;
    if (path.has_parent_path())
    {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (out.is_open())
    {
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        ok = static_cast<bool>(out);
    }
    return ok;
}

bool ReadBytesFile(const std::filesystem::path& path, std::string& outContent)
{
    bool          ok = false;
    std::ifstream in(path, std::ios::binary);
    outContent.clear();
    if (in.is_open())
    {
        std::ostringstream oss;
        oss << in.rdbuf();
        outContent = oss.str();
        ok         = true;
    }
    return ok;
}

bool ConnectionsEqual(const zen::HeapVector<zen::rc::RenderConnection>& a, const zen::HeapVector<zen::rc::RenderConnection>& b)
{
    bool equal = a.size() == b.size();
    for (size_t i = 0u; equal && i < a.size(); ++i)
    {
        equal = a[i].name == b[i].name && a[i].source.instance == b[i].source.instance && a[i].source.port == b[i].source.port;
    }
    return equal;
}

bool ParametersEqual(const zen::HeapVector<zen::rc::RenderParameter>& a, const zen::HeapVector<zen::rc::RenderParameter>& b)
{
    bool equal = a.size() == b.size();
    for (size_t i = 0u; equal && i < a.size(); ++i)
    {
        equal = a[i].name == b[i].name && a[i].value == b[i].value && a[i].minimum == b[i].minimum
             && a[i].maximum == b[i].maximum && a[i].exposed == b[i].exposed;
    }
    return equal;
}

bool PipelinesEqual(const zen::rc::RenderPipeline& a, const zen::rc::RenderPipeline& b)
{
    bool equal = a.inputs.size() == b.inputs.size() && a.steps.size() == b.steps.size() && a.results.size() == b.results.size()
              && a.capabilities.size() == b.capabilities.size();

    for (size_t i = 0u; equal && i < a.inputs.size(); ++i)
    {
        equal = a.inputs[i].name == b.inputs[i].name && a.inputs[i].type == b.inputs[i].type
             && a.inputs[i].format == b.inputs[i].format;
    }
    for (size_t i = 0u; equal && i < a.capabilities.size(); ++i)
    {
        equal = a.capabilities[i] == b.capabilities[i];
    }
    for (size_t i = 0u; equal && i < a.results.size(); ++i)
    {
        equal = a.results[i].instance == b.results[i].instance && a.results[i].port == b.results[i].port;
    }
    for (size_t i = 0u; equal && i < a.steps.size(); ++i)
    {
        equal = a.steps[i].name == b.steps[i].name && a.steps[i].type == b.steps[i].type
             && a.steps[i].enabledBy == b.steps[i].enabledBy && a.steps[i].disabled == b.steps[i].disabled
             && ConnectionsEqual(a.steps[i].inputs, b.steps[i].inputs) && ConnectionsEqual(a.steps[i].bypass, b.steps[i].bypass)
             && ParametersEqual(a.steps[i].parameters, b.steps[i].parameters);
    }
    return equal;
}

bool BuildCppTwoViewsReference(zen::rc::RenderPipeline& outGraph)
{
    using Image = zen::RHIResourcePtr<zen::RHITexture>;
    outGraph    = zen::rc::RenderPipeline{};
    std::string regError;
    bool        ok = zen::zrl::profiles::RegisterTwoViewsProfile(outGraph.registry, regError);
    if (ok)
    {
        const zen::rc::RenderSource src     = outGraph.AddInput<zen::RHITexture*>("source");
        const zen::rc::RenderSource tint    = outGraph.AddInput<zen::Color>("tint");
        const zen::rc::RenderSource dst     = outGraph.AddInput<Image>("target");
        const zen::rc::RenderSource extra   = outGraph.AddInput<Image>("extra");
        const zen::rc::RenderSource enabled = outGraph.AddInput<bool>("enabled");
        const zen::rc::RenderSource first{"First", "color"};

        outGraph.steps.push_back({"Seed", "ClearTarget", {{"target", src}, {"tint", tint}}});
        outGraph.steps.push_back({"First", "CopyTexture", {{"source", {"Seed", "color"}}, {"target", dst}}});
        outGraph.steps.push_back(
            {"Second", "CopyTexture", {{"source", first}, {"target", extra}}, {}, enabled.port, {{"color", first}}});
        outGraph.results = {{"Second", "color"}};

        zen::rc::RenderDiagnostic diag;
        ok = outGraph.Validate(diag);
    }
    return ok;
}

#ifdef _WIN32
bool RunProcessCapture(std::string_view executablePath,
                       std::string_view argsUtf8,
                       unsigned long&   outExitCode,
                       std::string&     outCombinedOutput)
{
    bool ok     = false;
    outExitCode = 255u;
    outCombinedOutput.clear();

    const std::string cmdLineUtf8 = "\"" + std::string(executablePath) + "\" " + std::string(argsUtf8);
    const int wideLen = MultiByteToWideChar(CP_UTF8, 0, cmdLineUtf8.data(), static_cast<int>(cmdLineUtf8.size()), nullptr, 0);
    if (wideLen > 0)
    {
        std::wstring cmdWide(static_cast<size_t>(wideLen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, cmdLineUtf8.data(), static_cast<int>(cmdLineUtf8.size()), cmdWide.data(), wideLen);

        SECURITY_ATTRIBUTES sa{};
        sa.nLength        = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE readPipe   = nullptr;
        HANDLE writePipe  = nullptr;
        if (CreatePipe(&readPipe, &writePipe, &sa, 0))
        {
            SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOW si{};
            si.cb         = sizeof(si);
            si.dwFlags    = STARTF_USESTDHANDLES;
            si.hStdOutput = writePipe;
            si.hStdError  = writePipe;
            si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);

            PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, cmdWide.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
            {
                CloseHandle(writePipe);
                writePipe = nullptr;

                char  buffer[1024];
                DWORD bytesRead = 0u;
                while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) && bytesRead > 0u)
                {
                    outCombinedOutput.append(buffer, bytesRead);
                }

                WaitForSingleObject(pi.hProcess, 30000u);
                GetExitCodeProcess(pi.hProcess, &outExitCode);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                ok = true;
            }
            if (writePipe != nullptr)
            {
                CloseHandle(writePipe);
            }
            CloseHandle(readPipe);
        }
    }
    return ok;
}
#endif

class ConfigurableTestFeature final : public zen::rc::RenderFeature
{
public:
    static zen::rc::RenderFeatureType Type()
    {
        zen::rc::RenderFeatureType type;
        type.name    = zen::NameID("ConfigurableFx");
        type.inputs  = {zen::rc::RenderPort::Texture("source")};
        type.outputs = {zen::rc::RenderPort::Texture("color")};
        type.defaults.push_back(zen::rc::RenderParameter{"enableFx", true});
        type.defaults.push_back(zen::rc::RenderParameter{"iterations", uint32_t(2u), 1.0, 8.0});
        type.defaults.push_back(zen::rc::RenderParameter{"exposure", 1.0f, 0.25, 4.0});
        type.defaults.push_back(zen::rc::RenderParameter{"mode", zen::NameID("fast")});
        type.capabilities.push_back(zen::NameID("FeatureCapA"));
        type.create = [](std::span<const zen::rc::RenderParameter>) -> zen::UniquePtr<zen::rc::RenderFeature> {
            return zen::MakeUnique<ConfigurableTestFeature>();
        };
        return type;
    }

    bool Build(zen::rc::RenderBuild& build) override
    {
        static_cast<void>(build);
        return true;
    }
};

bool TestTwoViewsEquivalenceAndHostTypes()
{
    zen::rc::RenderFeatureRegistry registry;
    std::string                    regError;
    zen::rc::RenderPipeline        reference;
    bool ok = Expect(zen::zrl::profiles::RegisterTwoViewsProfile(registry, regError), "Registered shared TwoViews profile")
           && Expect(BuildCppTwoViewsReference(reference), "Built C++ TwoViews reference graph");

    if (ok)
    {
        const std::string             specPath = std::string(ZRL_SOURCE_DIR) + "/Examples/Spec/01_gate_with_bypass.zrl";
        zen::zrl::Compiler            compiler;
        const zen::zrl::CompileResult compiled = compiler.CompileFile(specPath, registry);

        ok = Expect(compiled.Succeeded() && !compiled.syntaxOnly, "Compiled 01_gate_with_bypass.zrl against shared registry")
          && Expect(compiled.entryPipelineName == "TwoViews", "Entry pipeline name is TwoViews")
          && Expect(compiled.diagnostics.empty(), "Valid TwoViews source emits zero diagnostics")
          && Expect(compiled.dependencies.size() == 1u, "TwoViews records single root dependency")
          && Expect(PipelinesEqual(compiled.candidate, reference),
                    "Compiled ZRL TwoViews graph matches C++ TwoViews reference exactly");

        // Verify custom host types are distinct from built-in image
        ok = ok
          && Expect(compiled.candidate.inputs[0].type == std::type_index(typeid(zen::RHITexture*)),
                    "source input lowers to custom RHITexture* (RawTexture)")
          && Expect(compiled.candidate.inputs[1].type == std::type_index(typeid(zen::Color)),
                    "tint input lowers to custom zen::Color (Color)")
          && Expect(compiled.candidate.inputs[2].type == std::type_index(typeid(zen::RHIResourcePtr<zen::RHITexture>)),
                    "target input lowers to built-in image (RHIResourcePtr<RHITexture>)")
          && Expect(compiled.candidate.inputs[0].type != compiled.candidate.inputs[2].type,
                    "Custom RawTexture host type is distinct from built-in image")
          && Expect(compiled.candidate.registry.HostName(compiled.candidate.inputs[0].type) == zen::NameID("RawTexture"),
                    "Registry maps RHITexture* back to stable ID RawTexture")
          && Expect(compiled.candidate.registry.HostName(compiled.candidate.inputs[2].type) == zen::NameID("image"),
                    "Registry maps RHIResourcePtr<RHITexture> back to built-in ID image");

        // Verify Validate visitor sees exact 3 steps with conditional Second and requested Second
        struct VisitedStep
        {
            zen::NameID instance;
            bool        conditional{false};
            bool        requested{false};
            bool        feedsResult{false};
        };
        zen::HeapVector<VisitedStep> zrlVisited;
        zen::HeapVector<VisitedStep> cppVisited;
        zen::rc::RenderDiagnostic    diag;
        const bool                   zrlValid = compiled.candidate.Validate(
            diag, {},
            [&zrlVisited](zen::NameID instance, const zen::rc::RenderFeatureType&, bool conditional, bool requested,
                          bool feedsResult) { zrlVisited.push_back({instance, conditional, requested, feedsResult}); });
        const bool cppValid = reference.Validate(
            diag, {},
            [&cppVisited](zen::NameID instance, const zen::rc::RenderFeatureType&, bool conditional, bool requested,
                          bool feedsResult) { cppVisited.push_back({instance, conditional, requested, feedsResult}); });

        ok = ok
          && Expect(zrlValid && cppValid && zrlVisited.size() == cppVisited.size() && zrlVisited.size() == 3u,
                    "Validate visitor reports identical 3 steps for ZRL and C++ TwoViews");
        for (size_t i = 0u; ok && i < zrlVisited.size(); ++i)
        {
            ok = Expect(zrlVisited[i].instance == cppVisited[i].instance
                            && zrlVisited[i].conditional == cppVisited[i].conditional
                            && zrlVisited[i].requested == cppVisited[i].requested
                            && zrlVisited[i].feedsResult == cppVisited[i].feedsResult,
                        "Visited step flags match between ZRL and C++ TwoViews");
        }
    }
    return ok;
}

bool TestSettingsCapabilitiesForwardRefsAndStaticBypass()
{
    zen::rc::RenderFeatureRegistry registry;
    std::string                    regError;
    bool ok = Expect(zen::zrl::profiles::RegisterTwoViewsProfile(registry, regError), "Registered TwoViews base profile")
           && Expect(registry.Register(ConfigurableTestFeature::Type()), "Registered ConfigurableFx test feature");

    zen::zrl::Compiler compiler;

    // 1. Valid pipeline with forward reference, all 4 setting kinds, disabled static bypass, and capability requirement
    {
        const zen::zrl::SourceInput src{"settings_and_caps.zrl",
                                        "pipeline SettingsPipe\n"
                                        "{\n"
                                        "    input src: RawTexture;\n"
                                        "    input tint: Color;\n"
                                        "    input dst: image;\n"
                                        "    requires PipelineCap;\n"
                                        "    step Out: CopyTexture { source = DisabledFx.color; target = dst; }\n"
                                        "    step DisabledFx: ConfigurableFx disabled\n"
                                        "    {\n"
                                        "        source = ActiveFx.color;\n"
                                        "        bypass { color = ActiveFx.color; }\n"
                                        "    }\n"
                                        "    step ActiveFx: ConfigurableFx\n"
                                        "    {\n"
                                        "        source = Seed.color;\n"
                                        "        setting enableFx = false;\n"
                                        "        setting iterations = 4;\n"
                                        "        setting exposure = 2.5;\n"
                                        "        setting mode = \"high\";\n"
                                        "    }\n"
                                        "    step Seed: ClearTarget { target = src; tint = tint; }\n"
                                        "    result Out.color;\n"
                                        "}\n"};

        const zen::NameID             caps[]{zen::NameID("PipelineCap"), zen::NameID("FeatureCapA")};
        const zen::zrl::CompileResult res = compiler.Compile(src, registry, caps);
        ok = ok && Expect(res.Succeeded(), "Valid pipeline with settings, capabilities, forward refs and disabled compiles")
          && Expect(res.candidate.steps.size() == 4u && res.candidate.steps[1].disabled,
                    "Declaration order and disabled static bypass preserved")
          && Expect(res.candidate.steps[2].parameters.size() == 4u, "All four setting kinds lowered");

        // Missing pipeline capability maps back to requires line 6
        const zen::NameID             onlyFeatureCap[]{zen::NameID("FeatureCapA")};
        const zen::zrl::CompileResult missingPipeCap = compiler.Compile(src, registry, onlyFeatureCap);
        ok                                           = ok
                                                    && Expect(!missingPipeCap.Succeeded() && missingPipeCap.diagnostics.size() == 1u
                                                                  && missingPipeCap.diagnostics[0].id == "ZRL6001" && missingPipeCap.diagnostics[0].location.line == 6u,
                                                              "Missing pipeline capability maps back to requires line 6");

        // Missing feature capability maps back to step type span
        const zen::NameID             onlyPipeCap[]{zen::NameID("PipelineCap")};
        const zen::zrl::CompileResult missingFeatCap = compiler.Compile(src, registry, onlyPipeCap);
        ok                                           = ok
                                                    && Expect(!missingFeatCap.Succeeded() && missingFeatCap.diagnostics.size() == 1u
                                                                  && missingFeatCap.diagnostics[0].id == "ZRL6001" && missingFeatCap.diagnostics[0].location.line == 8u,
                                                              "Missing feature capability maps back to step type declaration");
    }

    // 2. Setting range violation maps to setting literal line; narrowing uint32->float and negative uint32 rejected
    {
        const zen::NameID             caps[]{zen::NameID("FeatureCapA")};
        const zen::zrl::SourceInput   outOfRange{"range_err.zrl", "pipeline RangeErr\n"
                                                                  "{\n"
                                                                  "    input src: RawTexture;\n"
                                                                  "    input tint: Color;\n"
                                                                  "    step Seed: ClearTarget { target = src; tint = tint; }\n"
                                                                  "    step Fx: ConfigurableFx\n"
                                                                  "    {\n"
                                                                  "        source = Seed.color;\n"
                                                                  "        setting iterations = 99;\n"
                                                                  "    }\n"
                                                                  "    result Fx.color;\n"
                                                                  "}\n"};
        const zen::zrl::CompileResult rangeRes = compiler.Compile(outOfRange, registry, caps);
        ok                                     = ok
                                              && Expect(!rangeRes.Succeeded() && rangeRes.diagnostics.size() == 1u && rangeRes.diagnostics[0].id == "ZRL6001"
                                                            && rangeRes.diagnostics[0].featurePath == "Fx" && rangeRes.diagnostics[0].pin == "iterations"
                                                            && rangeRes.diagnostics[0].location.line == 9u,
                                                        "Setting range failure maps to Fx.iterations at line 9");

        const zen::zrl::SourceInput   narrowing{"narrow_err.zrl", "pipeline NarrowErr\n"
                                                                  "{\n"
                                                                  "    input src: RawTexture;\n"
                                                                  "    input tint: Color;\n"
                                                                  "    step Seed: ClearTarget { target = src; tint = tint; }\n"
                                                                  "    step Fx: ConfigurableFx\n"
                                                                  "    {\n"
                                                                  "        source = Seed.color;\n"
                                                                  "        setting exposure = 16777217;\n"
                                                                  "    }\n"
                                                                  "    result Fx.color;\n"
                                                                  "}\n"};
        const zen::zrl::CompileResult narrowRes = compiler.Compile(narrowing, registry, caps);
        ok                                      = ok
                                               && Expect(!narrowRes.Succeeded() && !narrowRes.diagnostics.empty() && narrowRes.diagnostics[0].id == "ZRL4002"
                                                             && narrowRes.diagnostics[0].location.line == 9u,
                                                         "Narrowing integer-to-float setting literal rejected with ZRL4002 at line 9");
    }

    return ok;
}

bool TestDiagnosticMappingShadowingLifetimeAndStatePreservation()
{
    zen::rc::RenderFeatureRegistry registry;
    std::string                    regError;
    bool ok = Expect(zen::zrl::profiles::RegisterTwoViewsProfile(registry, regError), "Registered TwoViews profile");
    zen::zrl::Compiler compiler;

    // 1. Bad edit at Second.source (bool instead of texture) maps to exact line & column
    {
        const zen::zrl::SourceInput   badTwoViews{"bad_two_views.zrl",
                                                  "pipeline TwoViews\n"
                                                  "{\n"
                                                  "    input source:  RawTexture;\n"
                                                  "    input tint:    Color;\n"
                                                  "    input target:  image;\n"
                                                  "    input extra:   image;\n"
                                                  "    input enabled: bool;\n"
                                                  "    step Seed: ClearTarget { target = source; tint = tint; }\n"
                                                  "    step First: CopyTexture { source = Seed.color; target = target; }\n"
                                                  "    step Second: CopyTexture when enabled\n"
                                                  "    {\n"
                                                  "        source = enabled;\n"
                                                  "        target = extra;\n"
                                                  "        bypass { color = First.color; }\n"
                                                  "    }\n"
                                                  "    result Second.color;\n"
                                                  "}\n"};
        const zen::zrl::CompileResult badRes = compiler.Compile(badTwoViews, registry);
        ok                                   = ok
                                            && Expect(!badRes.Succeeded() && badRes.diagnostics.size() == 1u
                                                          && badRes.diagnostics[0].phase == zen::zrl::DiagnosticPhase::eValidate
                                                          && badRes.diagnostics[0].id == "ZRL6001" && badRes.diagnostics[0].featurePath == "Second"
                                                          && badRes.diagnostics[0].pin == "source" && badRes.diagnostics[0].location.line == 12u
                                                          && badRes.diagnostics[0].location.column == 9u && badRes.candidate.steps.empty(),
                                                      "Bad edit at Second.source maps to line 12, col 9 with featurePath=Second, pin=source");
    }

    // 2. Same-frame cycle maps back to pin on cycle
    {
        const zen::zrl::SourceInput   cyclic{"cycle.zrl", "pipeline Cycle\n"
                                                          "{\n"
                                                          "    input target: image;\n"
                                                          "    input extra: image;\n"
                                                          "    step A: CopyTexture { source = B.color; target = target; }\n"
                                                          "    step B: CopyTexture { source = A.color; target = extra; }\n"
                                                          "    result B.color;\n"
                                                          "}\n"};
        const zen::zrl::CompileResult cycleRes = compiler.Compile(cyclic, registry);
        ok                                     = ok
                                              && Expect(!cycleRes.Succeeded() && !cycleRes.diagnostics.empty() && cycleRes.diagnostics[0].id == "ZRL6001"
                                                            && (cycleRes.diagnostics[0].location.line == 5u || cycleRes.diagnostics[0].location.line == 6u)
                                                            && cycleRes.diagnostics[0].pin == "source",
                                                        "Same-frame feature cycle maps back to source pin on cycle");
    }

    // 3. Missing connection has no pin-level binding -> anchors to containing step with explanatory note
    {
        const zen::zrl::SourceInput   missingConn{"missing_conn.zrl",
                                                  "pipeline MissingConn\n"
                                                  "{\n"
                                                  "    input src: RawTexture;\n"
                                                  "    input tint: Color;\n"
                                                  "    step Seed: ClearTarget { target = src; tint = tint; }\n"
                                                  "    step First: CopyTexture { source = Seed.color; }\n"
                                                  "    result First.color;\n"
                                                  "}\n"};
        const zen::zrl::CompileResult missRes = compiler.Compile(missingConn, registry);
        ok                                    = ok
                                             && Expect(!missRes.Succeeded() && missRes.diagnostics.size() == 1u && missRes.diagnostics[0].id == "ZRL6001"
                                                           && missRes.diagnostics[0].featurePath == "First" && missRes.diagnostics[0].pin == "target"
                                                           && missRes.diagnostics[0].location.line == 6u && !missRes.diagnostics[0].notes.empty(),
                                                       "Missing connection anchors to containing step with explanatory note");
    }

    // 4. Native shadowing rejected with ZRL3002
    {
        const zen::zrl::SourceInput   shadow{"shadow.zrl", "feature CopyTexture\n"
                                                           "{\n"
                                                           "    input a: texture;\n"
                                                           "    output b: texture;\n"
                                                           "    result b = a;\n"
                                                           "}\n"
                                                           "pipeline P\n"
                                                           "{\n"
                                                           "    input src: RawTexture;\n"
                                                           "    input tint: Color;\n"
                                                           "    step Seed: ClearTarget { target = src; tint = tint; }\n"
                                                           "    result Seed.color;\n"
                                                           "}\n"};
        const zen::zrl::CompileResult shadowRes = compiler.Compile(shadow, registry);
        ok                                      = ok
                                               && Expect(!shadowRes.Succeeded() && !shadowRes.diagnostics.empty() && shadowRes.diagnostics[0].id == "ZRL3002"
                                                             && shadowRes.diagnostics[0].location.line == 1u,
                                                         "Shadowing native feature CopyTexture emits ZRL3002 at declaration line 1");
    }

    // 5. Destroying/moving source buffers after Compile still leaves candidate valid & serializable;
    //    failed compile preserves caller's active pipeline and registry
    {
        zen::zrl::CompileResult kept;
        {
            zen::zrl::SourceInput ephemeral;
            ephemeral.path = "ephemeral.zrl";
            ephemeral.text = "pipeline Ephemeral {\n"
                             "    input src: RawTexture;\n"
                             "    input tint: Color;\n"
                             "    step Seed: ClearTarget { target = src; tint = tint; }\n"
                             "    result Seed.color;\n"
                             "}\n";
            kept           = compiler.Compile(ephemeral, registry);
            ephemeral.text.assign(ephemeral.text.size(), 'X');
            ephemeral.path.clear();
        }
        zen::rc::RenderDiagnostic diag;
        std::string               bytes;
        std::string               saveErr;
        ok                                          = ok
                                                   && Expect(kept.Succeeded() && kept.candidate.Validate(diag) && kept.candidate.Save(bytes, saveErr) && !bytes.empty(),
                                                             "Compiled candidate stays valid and serializable after source buffers are overwritten and destroyed");

        const size_t                  origTypeCount = registry.Types().size();
        const zen::zrl::SourceInput   broken{"broken.zrl", "pipeline Broken { input x: UnknownHost; }"};
        const zen::zrl::CompileResult brokenRes = compiler.Compile(broken, registry);
        ok                                      = ok
                                               && Expect(!brokenRes.Succeeded() && registry.Types().size() == origTypeCount && kept.candidate.Validate(diag),
                                                         "Failed compile leaves caller registry and prior valid candidate untouched");
    }

    return ok;
}

bool TestDeterministicSaveLoadSaveAndAtomicFailures()
{
    zen::rc::RenderFeatureRegistry registry;
    std::string                    regError;
    bool ok = Expect(zen::zrl::profiles::RegisterTwoViewsProfile(registry, regError), "Registered TwoViews profile");

    const std::string             specPath = std::string(ZRL_SOURCE_DIR) + "/Examples/Spec/01_gate_with_bypass.zrl";
    zen::zrl::Compiler            compiler;
    const zen::zrl::CompileResult compiled = compiler.CompileFile(specPath, registry);
    ok                                     = ok && Expect(compiled.Succeeded(), "Compiled TwoViews for save/load/save test");

    // 1. Deterministic Save -> Load -> Save byte identity
    std::string               bytes1;
    std::string               bytes2;
    std::string               err1;
    std::string               err2;
    std::string               loadErr;
    zen::rc::RenderPipeline   reloaded;
    zen::rc::RenderDiagnostic diag;
    ok = ok && Expect(compiled.candidate.Save(bytes1, err1) && !bytes1.empty(), "First RenderPipeline::Save succeeded")
      && Expect(reloaded.Load(bytes1, registry, loadErr), "RenderPipeline::Load succeeded with matching registry")
      && Expect(reloaded.Validate(diag), "Reloaded pipeline validates cleanly")
      && Expect(PipelinesEqual(compiled.candidate, reloaded), "Reloaded pipeline matches compiled candidate")
      && Expect(reloaded.Save(bytes2, err2) && bytes1 == bytes2, "Deterministic Save/Load/Save produces identical bytes");

    // 2. Loading with mismatched/empty registry fails cleanly
    {
        zen::rc::RenderFeatureRegistry emptyReg;
        zen::rc::RenderPipeline        badLoad;
        std::string                    badErr;
        ok = ok
          && Expect(!badLoad.Load(bytes1, emptyReg, badErr) && !badErr.empty(),
                    "RenderPipeline::Load rejects binary when custom host types are unregistered");
    }

    // 3. Atomic save & failure preservation
    const std::string           tmpDirUtf8 = std::string(ZRL_TEST_TMP_DIR) + "/m2_atomic";
    const std::filesystem::path tmpDir     = Utf8Path(tmpDirUtf8);
    std::error_code             ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    const std::string           outFileUtf8  = tmpDirUtf8 + "/two_views.zenpipeline";
    const std::filesystem::path outFilePath  = Utf8Path(outFileUtf8);
    const std::string           sentinelData = "EXISTING_VALID_SENTINEL_PAYLOAD_V1";
    ok = ok && Expect(WriteBytesFile(outFilePath, sentinelData), "Created existing sentinel output file");

    // 3a. Serialization error (pipeline containing unregistered custom host type) leaves sentinel untouched
    {
        struct UnregisteredHostType
        {
            int v{0};
        };
        zen::rc::RenderPipeline badPipeline;
        badPipeline.AddInput<UnregisteredHostType>("bad");
        zen::zrl::Diagnostic saveDiag;
        const bool           saved = zen::zrl::SavePipelineAtomic(badPipeline, outFileUtf8, saveDiag);
        std::string          after;
        ok = ok && Expect(!saved && saveDiag.id == "ZRL7001", "SavePipelineAtomic fails with ZRL7001 on unserializable graph")
          && Expect(ReadBytesFile(outFilePath, after) && after == sentinelData,
                    "Failed SavePipelineAtomic leaves existing destination file untouched");
    }

    // 3b. Writing to existing directory path fails cleanly
    {
        zen::zrl::Diagnostic dirDiag;
        ok = ok
          && Expect(!zen::zrl::SavePipelineAtomic(compiled.candidate, tmpDirUtf8, dirDiag) && dirDiag.id == "ZRL7002",
                    "SavePipelineAtomic rejects directory path with ZRL7002");
    }

    // 3c. Writing into nonexistent parent directory fails cleanly
    {
        zen::zrl::Diagnostic missingDirDiag;
        ok = ok
          && Expect(
                 !zen::zrl::SavePipelineAtomic(compiled.candidate, tmpDirUtf8 + "/missing_sub/out.zenpipeline", missingDirDiag)
                     && missingDirDiag.id == "ZRL7002",
                 "SavePipelineAtomic rejects nonexistent parent directory with ZRL7002");
    }

    // 3d. Successful atomic write replaces sentinel and leaves zero leftover .tmp files
    {
        zen::zrl::Diagnostic saveDiag;
        ok = ok
          && Expect(zen::zrl::SavePipelineAtomic(compiled.candidate, outFileUtf8, saveDiag),
                    "SavePipelineAtomic succeeds on valid pipeline");
        zen::rc::RenderPipeline loadedFromDisk;
        zen::zrl::Diagnostic    loadDiag;
        ok               = ok
                        && Expect(zen::zrl::LoadPipelineBinary(outFileUtf8, registry, loadedFromDisk, loadDiag)
                                      && loadedFromDisk.Validate(diag) && PipelinesEqual(compiled.candidate, loadedFromDisk),
                                  "LoadPipelineBinary reloads atomically written file cleanly");

        bool leftoverTmp = false;
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(tmpDir, ec))
        {
            if (entry.path().filename().string().find(".tmp.") != std::string::npos)
            {
                leftoverTmp = true;
            }
        }
        ok = ok && Expect(!leftoverTmp, "No leftover .tmp files remain after SavePipelineAtomic");
    }

    std::filesystem::remove_all(tmpDir, ec);
    return ok;
}

bool TestCliCheckBuildInspectAndFreshProcessBinaryLoad(std::string_view selfExecutable)
{
    bool ok = true;
#if defined(_WIN32) && defined(ZRL_CLI_PATH)
    const std::string           tmpDirUtf8 = std::string(ZRL_TEST_TMP_DIR) + "/m2_cli";
    const std::filesystem::path tmpDir     = Utf8Path(tmpDirUtf8);
    std::error_code             ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    const std::string specPath = std::string(ZRL_SOURCE_DIR) + "/Examples/Spec/01_gate_with_bypass.zrl";
    const std::string binPath  = tmpDirUtf8 + "/two_views_cli.zenpipeline";

    unsigned long exitCode     = 255u;
    std::string   output;

    // 1. zrlc check (full minimal profile) vs --syntax-only
    ok = ok
      && Expect(RunProcessCapture(ZRL_CLI_PATH, "check --profile minimal \"" + specPath + "\"", exitCode, output)
                    && exitCode == 0u && output.find("full check passed") != std::string::npos
                    && output.find("TwoViews") != std::string::npos,
                "zrlc check --profile minimal validates TwoViews offline");

    ok = ok
      && Expect(RunProcessCapture(ZRL_CLI_PATH, "check --syntax-only \"" + specPath + "\"", exitCode, output) && exitCode == 0u
                    && output.find("syntax-only check passed") != std::string::npos,
                "zrlc check --syntax-only explicitly reports syntax-only mode");

    // 2. zrlc inspect
    ok = ok
      && Expect(RunProcessCapture(ZRL_CLI_PATH, "inspect --profile minimal \"" + specPath + "\"", exitCode, output)
                    && exitCode == 0u && output.find("Feature Graph") != std::string::npos
                    && output.find("not an RDG capture") != std::string::npos
                    && output.find("RawTexture (custom-host)") != std::string::npos
                    && output.find("Color (custom-host)") != std::string::npos
                    && output.find("image (built-in)") != std::string::npos && output.find("ClearTarget") != std::string::npos
                    && output.find("CopyTexture") != std::string::npos && output.find("Second.color") != std::string::npos
                    && output.find("01_gate_with_bypass.zrl") != std::string::npos,
                "zrlc inspect lists host types, programs, capabilities, instances, connections, results and deps");

    // 3. zrlc build -> atomic .zenpipeline export
    ok = ok
      && Expect(RunProcessCapture(ZRL_CLI_PATH, "build --profile minimal \"" + specPath + "\" -o \"" + binPath + "\"", exitCode,
                                  output)
                    && exitCode == 0u && output.find("built pipeline 'TwoViews'") != std::string::npos,
                "zrlc build exports validated TwoViews .zenpipeline");

    std::string builtBytes;
    ok = ok
      && Expect(ReadBytesFile(Utf8Path(binPath), builtBytes) && !builtBytes.empty(),
                "Exported .zenpipeline file exists and is non-empty");

    // 4. Fresh-process binary load via zrlc check --binary, zrlc inspect --binary, AND fresh test subprocess
    ok = ok
      && Expect(RunProcessCapture(ZRL_CLI_PATH, "check --binary --profile minimal \"" + binPath + "\"", exitCode, output)
                    && exitCode == 0u && output.find("binary check passed") != std::string::npos,
                "Fresh-process zrlc check --binary loads and validates exported .zenpipeline");

    ok = ok
      && Expect(RunProcessCapture(ZRL_CLI_PATH, "inspect --binary --profile minimal \"" + binPath + "\"", exitCode, output)
                    && exitCode == 0u && output.find("binary .zenpipeline") != std::string::npos
                    && output.find("Second.color") != std::string::npos,
                "Fresh-process zrlc inspect --binary inspects exported .zenpipeline");

    ok = ok
      && Expect(RunProcessCapture(selfExecutable, "--verify-binary \"" + binPath + "\"", exitCode, output) && exitCode == 0u,
                "Fresh-process binary verification loads with shared registry, validates and matches C++ TwoViews");

    // 5. Failed zrlc build on bad edit does NOT overwrite existing valid .zenpipeline
    const std::string badZrlPath = tmpDirUtf8 + "/bad_edit.zrl";
    const std::string badZrlSrc  = "pipeline TwoViews\n"
                                   "{\n"
                                   "    input source: RawTexture;\n"
                                   "    input tint: Color;\n"
                                   "    input target: image;\n"
                                   "    input extra: image;\n"
                                   "    input enabled: bool;\n"
                                   "    step Seed: ClearTarget { target = source; tint = tint; }\n"
                                   "    step First: CopyTexture { source = Seed.color; target = target; }\n"
                                   "    step Second: CopyTexture when enabled\n"
                                   "    {\n"
                                   "        source = enabled;\n"
                                   "        target = extra;\n"
                                   "        bypass { color = First.color; }\n"
                                   "    }\n"
                                   "    result Second.color;\n"
                                   "}\n";
    ok                           = ok && Expect(WriteBytesFile(Utf8Path(badZrlPath), badZrlSrc), "Wrote bad edit .zrl file");
    ok                           = ok
                                && Expect(RunProcessCapture(ZRL_CLI_PATH, "build --profile minimal \"" + badZrlPath + "\" -o \"" + binPath + "\"",
                                                            exitCode, output)
                                              && exitCode == 1u && output.find("Second.source") != std::string::npos
                                              && output.find(":12:9:") != std::string::npos,
                                          "Failed zrlc build reports exact Second.source location at :12:9:");

    std::string afterFailedBuildBytes;
    ok = ok
      && Expect(ReadBytesFile(Utf8Path(binPath), afterFailedBuildBytes) && afterFailedBuildBytes == builtBytes,
                "Failed zrlc build leaves prior valid .zenpipeline completely untouched");

    std::filesystem::remove_all(tmpDir, ec);
#else
    static_cast<void>(selfExecutable);
#endif
    return ok;
}

class CullableExposureFeature final : public zen::rc::RenderFeature
{
public:
    static zen::rc::RenderFeatureType Type()
    {
        zen::rc::RenderFeatureType type;
        type.name         = zen::NameID("AdjustExposure");
        type.inputs       = {zen::rc::RenderPort::Texture("source", DataFormat::eR8G8B8A8UNORM)};
        type.outputs      = {zen::rc::RenderPort::Texture("color", DataFormat::eR8G8B8A8UNORM)};
        type.defaults     = {zen::rc::RenderParameter{"scale", 1.0f, 0.25, 4.0}};
        type.allowCulling = true;
        type.create       = [](std::span<const zen::rc::RenderParameter>) -> zen::UniquePtr<zen::rc::RenderFeature> {
            return zen::MakeUnique<CullableExposureFeature>();
        };
        return type;
    }

    bool Build(zen::rc::RenderBuild& build) override
    {
        static_cast<void>(build);
        return true;
    }
};

class SideEffectProbeFeature final : public zen::rc::RenderFeature
{
public:
    static zen::rc::RenderFeatureType Type()
    {
        zen::rc::RenderFeatureType type;
        type.name         = zen::NameID("SideEffectProbe");
        type.inputs       = {zen::rc::RenderPort::Texture("source")};
        type.outputs      = {zen::rc::RenderPort::Texture("color")};
        type.allowCulling = false;
        type.create       = [](std::span<const zen::rc::RenderParameter>) -> zen::UniquePtr<zen::rc::RenderFeature> {
            return zen::MakeUnique<SideEffectProbeFeature>();
        };
        return type;
    }

    bool Build(zen::rc::RenderBuild& build) override
    {
        static_cast<void>(build);
        return true;
    }
};

class FloatCombineFeature final : public zen::rc::RenderFeature
{
public:
    static zen::rc::RenderFeatureType Type()
    {
        zen::rc::RenderFeatureType type;
        type.name         = zen::NameID("CombineTextures");
        type.inputs       = {zen::rc::RenderPort::Texture("a", DataFormat::eR8G8B8A8UNORM),
                             zen::rc::RenderPort::Texture("b", DataFormat::eR8G8B8A8UNORM)};
        type.outputs      = {zen::rc::RenderPort::Texture("color", DataFormat::eR8G8B8A8UNORM)};
        type.allowCulling = true;
        type.create       = [](std::span<const zen::rc::RenderParameter>) -> zen::UniquePtr<zen::rc::RenderFeature> {
            return zen::MakeUnique<FloatCombineFeature>();
        };
        return type;
    }

    bool Build(zen::rc::RenderBuild& build) override
    {
        static_cast<void>(build);
        return true;
    }
};

class HdrFormatFeature final : public zen::rc::RenderFeature
{
public:
    static zen::rc::RenderFeatureType Type()
    {
        zen::rc::RenderFeatureType type;
        type.name         = zen::NameID("HdrProducer");
        type.inputs       = {zen::rc::RenderPort::Texture("source")};
        type.outputs      = {zen::rc::RenderPort::Texture("hdr", DataFormat::eR16G16B16A16SFloat)};
        type.allowCulling = true;
        type.create       = [](std::span<const zen::rc::RenderParameter>) -> zen::UniquePtr<zen::rc::RenderFeature> {
            return zen::MakeUnique<HdrFormatFeature>();
        };
        return type;
    }

    bool Build(zen::rc::RenderBuild& build) override
    {
        static_cast<void>(build);
        return true;
    }
};

bool TestM3SubgraphsTypedBoundariesParametersAliasesLivenessAndErrors()
{
    zen::rc::RenderFeatureRegistry registry;
    std::string                    regError;
    bool ok = Expect(zen::zrl::profiles::RegisterTwoViewsProfile(registry, regError), "Registered base TwoViews profile")
           && Expect(registry.Register(ConfigurableTestFeature::Type()), "Registered ConfigurableFx")
           && Expect(registry.Register(CullableExposureFeature::Type()), "Registered AdjustExposure")
           && Expect(registry.Register(SideEffectProbeFeature::Type()), "Registered SideEffectProbe")
           && Expect(registry.Register(FloatCombineFeature::Type()), "Registered CombineTextures")
           && Expect(registry.Register(HdrFormatFeature::Type()), "Registered HdrProducer");

    zen::zrl::Compiler compiler;

    // 1. Compile Examples/Spec/02_reused_subgraph.zrl: repeated subgraph instances, typed texture<R8G8B8A8UNORM>,
    //    exposed ranged setting, inspection output, and deterministic Save/Load/Save.
    {
        const std::string             spec02 = std::string(ZRL_SOURCE_DIR) + "/Examples/Spec/02_reused_subgraph.zrl";
        const zen::zrl::CompileResult res    = compiler.CompileFile(spec02, registry);
        ok = ok && Expect(res.Succeeded() && res.entryPipelineName == "DualBlit", "Compiled 02_reused_subgraph.zrl")
          && Expect(res.candidate.subgraphs.size() == 1u && res.candidate.subgraphs[0].name == zen::NameID("BlitStage"),
                    "Lowered BlitStage into RenderSubgraph")
          && Expect(res.candidate.subgraphs[0].inputs[0].format == DataFormat::eR8G8B8A8UNORM
                        && res.candidate.subgraphs[0].outputs[0].format == DataFormat::eR8G8B8A8UNORM,
                    "Preserved typed DataFormat::eR8G8B8A8UNORM on subgraph boundaries")
          && Expect(res.candidate.subgraphs[0].defaults.size() == 2u
                        && res.candidate.subgraphs[0].defaults[0].minimum.has_value()
                        && *res.candidate.subgraphs[0].defaults[0].minimum == 0.25
                        && *res.candidate.subgraphs[0].defaults[0].maximum == 4.0,
                    "Preserved ranged subgraph default parameters")
          && Expect(res.candidate.subgraphs[0].steps[0].parameters.size() == 1u
                        && res.candidate.subgraphs[0].steps[0].parameters[0].exposed == zen::NameID("exposure"),
                    "Lowered exposed parameter binding inside subgraph");

        // Validate visitor sees 5 native instances: Read, Primary/Tone, Primary/Write, Secondary/Tone, Secondary/Write
        zen::HeapVector<std::string> visitedNames;
        zen::rc::RenderDiagnostic    valDiag;
        const bool valid = res.candidate.Validate(valDiag, {},
                                                  [&visitedNames](zen::NameID instance, const zen::rc::RenderFeatureType&, bool,
                                                                  bool, bool) { visitedNames.push_back(instance.CStr()); });
        ok               = ok && Expect(valid && visitedNames.size() == 5u, "Expanded DualBlit validates 5 native instances");

        // Deterministic Save -> Load -> Save with subgraphs & exposed settings
        std::string             bytes1;
        std::string             bytes2;
        std::string             err;
        zen::rc::RenderPipeline reloaded;
        ok = ok
          && Expect(res.candidate.Save(bytes1, err) && reloaded.Load(bytes1, registry, err) && reloaded.Validate(valDiag)
                        && reloaded.Save(bytes2, err) && bytes1 == bytes2,
                    "Subgraph pipeline Save/Load/Save is byte-identical");

        const std::string inspected =
            zen::zrl::FormatPipelineInspection(res.candidate, res.entryPipelineName, "test", {}, false);
        ok = ok
          && Expect(inspected.find("Subgraphs (1):") != std::string::npos
                        && inspected.find("expose exposure") != std::string::npos,
                    "FormatPipelineInspection reports subgraphs and exposed parameters");
    }

    // 2. Imported aliased same-name features, fan-out, gates, disabled subgraph, unused cullable vs side-effect branch,
    //    and subgraph capability propagation.
    {
        zen::zrl::MemorySourceResolver mem;
        ok = ok
          && Expect(mem.AddFile("lib_a.zrl", "feature Stage\n"
                                             "{\n"
                                             "    input source: texture<R8G8B8A8UNORM>;\n"
                                             "    output color: texture<R8G8B8A8UNORM>;\n"
                                             "    setting gain: float = 1.0 range 0.25 .. 4.0;\n"
                                             "    requires SubgraphCapA;\n"
                                             "    step Tone: AdjustExposure\n"
                                             "    {\n"
                                             "        source = source;\n"
                                             "        setting scale = expose gain;\n"
                                             "    }\n"
                                             "    result color = Tone.color;\n"
                                             "}\n"),
                    "Added lib_a.zrl")
          && Expect(mem.AddFile("lib_b.zrl", "feature Stage\n"
                                             "{\n"
                                             "    input source: texture;\n"
                                             "    output color: texture;\n"
                                             "    step Probe: SideEffectProbe\n"
                                             "    {\n"
                                             "        source = source;\n"
                                             "    }\n"
                                             "    result color = Probe.color;\n"
                                             "}\n"),
                    "Added lib_b.zrl")
          && Expect(mem.AddFile("main.zrl", "import \"lib_a.zrl\" as A;\n"
                                            "import \"lib_b.zrl\" as B;\n"
                                            "pipeline Composed\n"
                                            "{\n"
                                            "    input inImg: image;\n"
                                            "    input outImg: image;\n"
                                            "    input gate: bool;\n"
                                            "    step Read: TextureInput { image = inImg; }\n"
                                            "    step Gated: A::Stage when gate\n"
                                            "    {\n"
                                            "        source = Read.color;\n"
                                            "        setting gain = 2.0;\n"
                                            "        bypass { color = Read.color; }\n"
                                            "    }\n"
                                            "    step Disabled: A::Stage disabled\n"
                                            "    {\n"
                                            "        source = Read.color;\n"
                                            "        setting gain = 1.5;\n"
                                            "        bypass { color = Gated.color; }\n"
                                            "    }\n"
                                            "    step UnusedCullable: A::Stage\n"
                                            "    {\n"
                                            "        source = Read.color;\n"
                                            "        setting gain = 1.0;\n"
                                            "    }\n"
                                            "    step UnusedSideEffect: B::Stage\n"
                                            "    {\n"
                                            "        source = Read.color;\n"
                                            "    }\n"
                                            "    step FanCombine: CombineTextures\n"
                                            "    {\n"
                                            "        a = Gated.color;\n"
                                            "        b = Disabled.color;\n"
                                            "    }\n"
                                            "    step Out: CopyTexture\n"
                                            "    {\n"
                                            "        source = FanCombine.color;\n"
                                            "        target = outImg;\n"
                                            "    }\n"
                                            "    result Out.color;\n"
                                            "}\n"),
                    "Added main.zrl");

        zen::zrl::CompileOptions opts;
        opts.resolver = &mem;

        // Missing SubgraphCapA fails and maps back to lib_a.zrl's `requires SubgraphCapA;` with instantiation note
        const zen::zrl::CompileResult missingCap = compiler.CompileFile("main.zrl", registry, {}, opts);
        ok                                       = ok
                                                && Expect(!missingCap.Succeeded() && missingCap.diagnostics.size() == 1u && missingCap.diagnostics[0].id == "ZRL6001"
                                                              && missingCap.diagnostics[0].location.file == "lib_a.zrl"
                                                              && missingCap.diagnostics[0].location.line == 6u && !missingCap.diagnostics[0].notes.empty(),
                                                          "Missing subgraph capability maps to lib_a.zrl requires line 6 with instantiation note");

        // Supplying SubgraphCapA succeeds; verify liveness (UnusedCullable + Disabled culled, UnusedSideEffect retained!)
        const zen::NameID             caps[]{zen::NameID("SubgraphCapA")};
        const zen::zrl::CompileResult compiled        = compiler.CompileFile("main.zrl", registry, caps, opts);
        ok                                            = ok
                                                     && Expect(compiled.Succeeded() && compiled.candidate.subgraphs.size() == 2u
                                                                   && compiled.candidate.subgraphs[0].name != compiled.candidate.subgraphs[1].name,
                                                               "Cross-module aliased same-name subgraphs lowered with distinct RenderSubgraph names");

        bool                      sawGatedTone        = false;
        bool                      gatedToneCond       = false;
        bool                      sawDisabledTone     = false;
        bool                      sawUnusedCullTone   = false;
        bool                      sawUnusedSideEffect = false;
        bool                      sideEffectFeedsRes  = true;
        zen::rc::RenderDiagnostic valDiag;
        const bool                valOk = compiled.candidate.Validate(
            valDiag, caps,
            [&](zen::NameID instance, const zen::rc::RenderFeatureType&, bool conditional, bool, bool feedsResult) {
                const std::string_view name(instance);
                if (name == "Gated/Tone")
                {
                    sawGatedTone  = true;
                    gatedToneCond = conditional;
                }
                else if (name == "Disabled/Tone")
                {
                    sawDisabledTone = true;
                }
                else if (name == "UnusedCullable/Tone")
                {
                    sawUnusedCullTone = true;
                }
                else if (name == "UnusedSideEffect/Probe")
                {
                    sawUnusedSideEffect = true;
                    sideEffectFeedsRes  = feedsResult;
                }
            });
        ok = ok && Expect(valOk && sawGatedTone && gatedToneCond, "Gated subgraph child is live and marked conditional")
          && Expect(!sawDisabledTone, "Disabled subgraph primary branch is pruned by liveness")
          && Expect(!sawUnusedCullTone, "Unused cullable subgraph branch is pruned by liveness")
          && Expect(sawUnusedSideEffect && !sideEffectFeedsRes,
                    "Unused side-effect subgraph child is retained with feedsResult=false");

        // 2b. Local wrapper feature `Blit` calling aliased `L::Blit` via `Inner`, instantiated in pipeline as `Outer`.
        //     Verifies outer name is reserved before recursing into child and expands to `Outer/Inner/Copy`.
        {
            zen::zrl::MemorySourceResolver wrapMem;
            ok = ok
              && Expect(wrapMem.AddFile("lib_blit.zrl", "feature Blit\n"
                                                        "{\n"
                                                        "    input source: texture;\n"
                                                        "    input target: image;\n"
                                                        "    output color: texture;\n"
                                                        "    step Copy: CopyTexture\n"
                                                        "    {\n"
                                                        "        source = source;\n"
                                                        "        target = target;\n"
                                                        "    }\n"
                                                        "    result color = Copy.color;\n"
                                                        "}\n"),
                        "Added lib_blit.zrl")
              && Expect(wrapMem.AddFile("wrap_main.zrl", "import \"lib_blit.zrl\" as L;\n"
                                                         "feature Blit\n"
                                                         "{\n"
                                                         "    input source: texture;\n"
                                                         "    input target: image;\n"
                                                         "    output color: texture;\n"
                                                         "    step Inner: L::Blit\n"
                                                         "    {\n"
                                                         "        source = source;\n"
                                                         "        target = target;\n"
                                                         "    }\n"
                                                         "    result color = Inner.color;\n"
                                                         "}\n"
                                                         "pipeline WrappedBlit\n"
                                                         "{\n"
                                                         "    input inImg: image;\n"
                                                         "    input outImg: image;\n"
                                                         "    step Read: TextureInput { image = inImg; }\n"
                                                         "    step Outer: Blit\n"
                                                         "    {\n"
                                                         "        source = Read.color;\n"
                                                         "        target = outImg;\n"
                                                         "    }\n"
                                                         "    result Outer.color;\n"
                                                         "}\n"),
                        "Added wrap_main.zrl");

            zen::zrl::CompileOptions wrapOpts;
            wrapOpts.resolver                           = &wrapMem;
            const zen::zrl::CompileResult wrapRes       = compiler.CompileFile("wrap_main.zrl", registry, {}, wrapOpts);
            ok                                          = ok
                                                       && Expect(wrapRes.Succeeded() && wrapRes.candidate.subgraphs.size() == 2u
                                                                     && wrapRes.candidate.subgraphs[0].name == zen::NameID("Blit__1")
                                                                     && wrapRes.candidate.subgraphs[1].name == zen::NameID("Blit"),
                                                                 "Nested same-name wrapper reserves outer 'Blit' and disambiguates inner to 'Blit__1'");

            bool                      sawRead           = false;
            bool                      sawOuterInnerCopy = false;
            size_t                    visitCount        = 0u;
            zen::rc::RenderDiagnostic wrapValDiag;
            const bool                wrapValid = wrapRes.candidate.Validate(
                wrapValDiag, {},
                [&](zen::NameID instance, const zen::rc::RenderFeatureType& type, bool, bool requested, bool feedsResult) {
                    ++visitCount;
                    const std::string_view name(instance);
                    if (name == "Read" && type.name == zen::NameID("TextureInput"))
                    {
                        sawRead = feedsResult;
                    }
                    else if (name == "Outer/Inner/Copy" && type.name == zen::NameID("CopyTexture"))
                    {
                        sawOuterInnerCopy = requested && feedsResult;
                    }
                });
            ok = ok
              && Expect(wrapValid && visitCount == 2u && sawRead && sawOuterInnerCopy,
                        "Nested same-name wrapper expands to live Outer/Inner/Copy native instance");

            // Deterministic Save/Load/Save round-trip for nested same-name wrapper
            std::string             b1;
            std::string             b2;
            std::string             ioErr;
            zen::rc::RenderPipeline wrapReloaded;
            ok = ok
              && Expect(wrapRes.candidate.Save(b1, ioErr) && wrapReloaded.Load(b1, registry, ioErr)
                            && wrapReloaded.Validate(wrapValDiag) && wrapReloaded.Save(b2, ioErr) && b1 == b2,
                        "Nested same-name wrapper Save/Load/Save is deterministic");

            // Respect configured maxNameLength when disambiguating nested same-name subgraphs
            zen::zrl::MemorySourceResolver lenMem;
            ok = ok
              && Expect(lenMem.AddFile("lib_long.zrl", "feature VeryLongBlitName\n"
                                                       "{\n"
                                                       "    input source: texture;\n"
                                                       "    input target: image;\n"
                                                       "    output color: texture;\n"
                                                       "    step Copy: CopyTexture { source = source; target = target; }\n"
                                                       "    result color = Copy.color;\n"
                                                       "}\n"),
                        "Added lib_long.zrl")
              && Expect(lenMem.AddFile("long_main.zrl",
                                       "import \"lib_long.zrl\" as L;\n"
                                       "feature VeryLongBlitName\n"
                                       "{\n"
                                       "    input source: texture;\n"
                                       "    input target: image;\n"
                                       "    output color: texture;\n"
                                       "    step Inner: L::VeryLongBlitName { source = source; target = target; }\n"
                                       "    result color = Inner.color;\n"
                                       "}\n"
                                       "pipeline LongWrap\n"
                                       "{\n"
                                       "    input inImg: image;\n"
                                       "    input outImg: image;\n"
                                       "    step Read: TextureInput { image = inImg; }\n"
                                       "    step Outer: VeryLongBlitName { source = Read.color; target = outImg; }\n"
                                       "    result Outer.color;\n"
                                       "}\n"),
                        "Added long_main.zrl");
            zen::zrl::CompileOptions lenOpts;
            lenOpts.resolver                     = &lenMem;
            lenOpts.limits.maxIdentifierBytes    = 16u;
            const zen::zrl::CompileResult lenRes = compiler.CompileFile("long_main.zrl", registry, {}, lenOpts);
            ok                                   = ok
                                                && Expect(lenRes.Succeeded() && lenRes.candidate.subgraphs.size() == 2u
                                                              && lenRes.candidate.subgraphs[0].name != lenRes.candidate.subgraphs[1].name
                                                              && lenRes.candidate.subgraphs[0].name.Length() <= 16u
                                                              && lenRes.candidate.subgraphs[1].name.Length() <= 16u,
                                                          "Disambiguated nested subgraph name respects maxIdentifierBytes=16");
        }
    }

    // 3. Bad formats, format mismatch, nested diagnostic in imported subgraph, and recursion rejection.
    {
        // 3a. Unknown format name & explicit Undefined rejected at format span
        const zen::zrl::SourceInput   badFmt{"bad_fmt.zrl", "feature BadFmt\n"
                                                            "{\n"
                                                            "    input src: texture<NotARealFormat>;\n"
                                                            "    output out: texture;\n"
                                                            "    result out = src;\n"
                                                            "}\n"
                                                            "pipeline P\n"
                                                            "{\n"
                                                            "    input img: image;\n"
                                                            "    step R: TextureInput { image = img; }\n"
                                                            "    step B: BadFmt { src = R.color; }\n"
                                                            "    result B.out;\n"
                                                            "}\n"};
        const zen::zrl::CompileResult badFmtRes = compiler.Compile(badFmt, registry);
        ok                                      = ok
                                               && Expect(!badFmtRes.Succeeded() && !badFmtRes.diagnostics.empty() && badFmtRes.diagnostics[0].id == "ZRL4001"
                                                             && badFmtRes.diagnostics[0].location.line == 3u,
                                                         "Unknown texture format rejected with ZRL4001 at line 3");

        // 3b. Format mismatch between texture<R16G16B16A16SFloat> and texture<R8G8B8A8UNORM> inside nested subgraph
        zen::zrl::MemorySourceResolver mem;
        ok = ok
          && Expect(mem.AddFile("inner.zrl", "feature Inner\n"
                                             "{\n"
                                             "    input src: texture;\n"
                                             "    output out: texture<R8G8B8A8UNORM>;\n"
                                             "    step Hdr: HdrProducer { source = src; }\n"
                                             "    step Tone: AdjustExposure { source = Hdr.hdr; }\n"
                                             "    result out = Tone.color;\n"
                                             "}\n"),
                    "Added inner.zrl")
          && Expect(mem.AddFile("root.zrl", "import \"inner.zrl\" as In;\n"
                                            "pipeline Root\n"
                                            "{\n"
                                            "    input img: image;\n"
                                            "    step R: TextureInput { image = img; }\n"
                                            "    step Sub: In::Inner { src = R.color; }\n"
                                            "    result Sub.out;\n"
                                            "}\n"),
                    "Added root.zrl");
        zen::zrl::CompileOptions opts;
        opts.resolver                             = &mem;
        const zen::zrl::CompileResult mismatchRes = compiler.CompileFile("root.zrl", registry, {}, opts);
        ok                                        = ok
                                                 && Expect(!mismatchRes.Succeeded() && mismatchRes.diagnostics.size() == 1u
                                                               && mismatchRes.diagnostics[0].id == "ZRL6001" && mismatchRes.diagnostics[0].featurePath == "Sub/Tone"
                                                               && mismatchRes.diagnostics[0].pin == "source" && mismatchRes.diagnostics[0].location.file == "inner.zrl"
                                                               && mismatchRes.diagnostics[0].location.line == 6u && !mismatchRes.diagnostics[0].notes.empty()
                                                               && mismatchRes.diagnostics[0].notes[0].location.file == "root.zrl"
                                                               && mismatchRes.diagnostics[0].notes[0].location.line == 6u,
                                                           "Nested format mismatch maps to inner.zrl:6 with breadcrumb to root.zrl:6");

        // 3c. Subgraph output `result` mismatch maps directly to subgraph result line + caller breadcrumb
        zen::zrl::MemorySourceResolver memRes;
        ok                                      = ok
                                               && Expect(memRes.AddFile("bad_res.zrl", "feature BadRes\n"
                                                                                       "{\n"
                                                                                       "    input src: texture;\n"
                                                                                       "    output out: texture<R8G8B8A8UNORM>;\n"
                                                                                       "    step Hdr: HdrProducer { source = src; }\n"
                                                                                       "    result out = Hdr.hdr;\n"
                                                                                       "}\n"),
                                                         "Added bad_res.zrl")
                                               && Expect(memRes.AddFile("caller.zrl", "import \"bad_res.zrl\" as B;\n"
                                                                                      "pipeline Caller\n"
                                                                                      "{\n"
                                                                                      "    input img: image;\n"
                                                                                      "    step R: TextureInput { image = img; }\n"
                                                                                      "    step Sub: B::BadRes { src = R.color; }\n"
                                                                                      "    result Sub.out;\n"
                                                                                      "}\n"),
                                                         "Added caller.zrl");
        opts.resolver                           = &memRes;
        const zen::zrl::CompileResult badOutRes = compiler.CompileFile("caller.zrl", registry, {}, opts);
        ok                                      = ok
                                               && Expect(!badOutRes.Succeeded() && badOutRes.diagnostics.size() == 1u && badOutRes.diagnostics[0].id == "ZRL6001"
                                                             && badOutRes.diagnostics[0].featurePath == "Sub" && badOutRes.diagnostics[0].pin == "out"
                                                             && badOutRes.diagnostics[0].location.file == "bad_res.zrl"
                                                             && badOutRes.diagnostics[0].location.line == 6u && !badOutRes.diagnostics[0].notes.empty(),
                                                         "Subgraph result mismatch maps to bad_res.zrl:6 with instantiation breadcrumb");

        // 3d. Mutual recursion rejected cleanly
        const zen::zrl::SourceInput   recSrc{"rec.zrl", "feature A\n"
                                                        "{\n"
                                                        "    input x: texture;\n"
                                                        "    output y: texture;\n"
                                                        "    step S: B { x = x; }\n"
                                                        "    result y = S.y;\n"
                                                        "}\n"
                                                        "feature B\n"
                                                        "{\n"
                                                        "    input x: texture;\n"
                                                        "    output y: texture;\n"
                                                        "    step S: A { x = x; }\n"
                                                        "    result y = S.y;\n"
                                                        "}\n"
                                                        "pipeline RecPipe\n"
                                                        "{\n"
                                                        "    input img: image;\n"
                                                        "    step R: TextureInput { image = img; }\n"
                                                        "    step Top: A { x = R.color; }\n"
                                                        "    result Top.y;\n"
                                                        "}\n"};
        const zen::zrl::CompileResult recRes = compiler.Compile(recSrc, registry);
        ok                                   = ok
                                            && Expect(!recRes.Succeeded() && !recRes.diagnostics.empty() && recRes.diagnostics[0].id == "ZRL3033",
                                                      "Mutual subgraph recursion rejected with ZRL3033");
    }

    return ok;
}

int VerifyBinaryInFreshProcess(std::string_view binaryPath)
{
    zen::rc::RenderFeatureRegistry registry;
    std::string                    regError;
    zen::rc::RenderPipeline        loaded;
    zen::rc::RenderPipeline        reference;
    zen::zrl::Diagnostic           loadDiag;
    zen::rc::RenderDiagnostic      valDiag;

    bool ok = Expect(zen::zrl::profiles::RegisterTwoViewsProfile(registry, regError),
                     "Fresh process registered shared TwoViews profile")
           && Expect(zen::zrl::LoadPipelineBinary(binaryPath, registry, loaded, loadDiag),
                     "Fresh process loaded .zenpipeline via RenderPipeline::Load")
           && Expect(loaded.Validate(valDiag), "Fresh process validated loaded pipeline")
           && Expect(BuildCppTwoViewsReference(reference), "Fresh process built C++ TwoViews reference")
           && Expect(PipelinesEqual(loaded, reference), "Fresh process loaded pipeline matches C++ TwoViews");

    if (ok)
    {
        std::string origBytes;
        std::string resavedBytes;
        std::string saveErr;
        ok = Expect(ReadBytesFile(Utf8Path(binaryPath), origBytes) && loaded.Save(resavedBytes, saveErr)
                        && origBytes == resavedBytes,
                    "Fresh process Save matches on-disk bytes deterministically");
    }
    return ok ? 0 : 1;
}
} // namespace

int main(int argc, char** argv)
{
    int exitCode = 1;
    if (argc == 3 && std::string_view(argv[1]) == "--verify-binary")
    {
        exitCode = VerifyBinaryInFreshProcess(argv[2]);
    }
    else
    {
        const std::string_view selfExe = (argc > 0 && argv[0] != nullptr) ? std::string_view(argv[0]) : std::string_view{};
        const bool passed = TestTwoViewsEquivalenceAndHostTypes() && TestSettingsCapabilitiesForwardRefsAndStaticBypass()
                         && TestDiagnosticMappingShadowingLifetimeAndStatePreservation()
                         && TestDeterministicSaveLoadSaveAndAtomicFailures()
                         && TestCliCheckBuildInspectAndFreshProcessBinaryLoad(selfExe)
                         && TestM3SubgraphsTypedBoundariesParametersAliasesLivenessAndErrors();
        exitCode          = passed ? 0 : 1;
    }
    return exitCode;
}
