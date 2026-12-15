#include "Profiles/HostProfiles.h"
#include "ZenRenderLang/Compiler.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace
{
using namespace zen;
using namespace zen::rc;
using namespace zen::zrl;

bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
}

bool HasDiagnostic(const CompileResult& result, std::string_view id)
{
    bool found = false;
    for (const Diagnostic& diag : result.diagnostics)
    {
        if (diag.id == id)
        {
            found = true;
            break;
        }
    }
    return found;
}

bool HasString(const HeapVector<std::string>& items, std::string_view value)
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
    return found;
}

CompileResult CompileSnippet(const Compiler&              compiler,
                             const RenderFeatureRegistry& registry,
                             const CompileOptions&        options,
                             std::string_view             path,
                             std::string_view             source)
{
    SourceInput input;
    input.path = std::string(path);
    input.text = std::string(source);
    return compiler.Compile(input, registry, {}, options);
}

void AppendWord(HeapVector<uint8_t>& bytes, uint32_t word)
{
    const size_t offset = bytes.size();
    bytes.resize(offset + sizeof(uint32_t));
    std::memcpy(bytes.data() + offset, &word, sizeof(uint32_t));
}

bool TestSpirvReflectionHelpers()
{
    bool ok = true;

    // Minimal valid fragment SPIR-V with:
    //   OpDecorate %out0 Location 0 (vec4 float)
    //   OpDecorate %out1 Location 1 (uvec4 uint)
    //   OpDecorate %fragDepth BuiltIn FragDepth (must be skipped)
    HeapVector<uint8_t> fragSpv;
    AppendWord(fragSpv, 0x07230203u); // Magic
    AppendWord(fragSpv, 0x00010000u); // Version
    AppendWord(fragSpv, 0u);          // Generator
    AppendWord(fragSpv, 20u);         // Bound
    AppendWord(fragSpv, 0u);          // Schema

    // OpDecorate %10 Location 0
    AppendWord(fragSpv, (4u << 16u) | 71u);
    AppendWord(fragSpv, 10u);
    AppendWord(fragSpv, 30u);
    AppendWord(fragSpv, 0u);
    // OpDecorate %11 Location 1
    AppendWord(fragSpv, (4u << 16u) | 71u);
    AppendWord(fragSpv, 11u);
    AppendWord(fragSpv, 30u);
    AppendWord(fragSpv, 1u);
    // OpDecorate %12 BuiltIn 22 (FragDepth)
    AppendWord(fragSpv, (4u << 16u) | 71u);
    AppendWord(fragSpv, 12u);
    AppendWord(fragSpv, 11u);
    AppendWord(fragSpv, 22u);

    // %1 = OpTypeFloat 32
    AppendWord(fragSpv, (3u << 16u) | 22u);
    AppendWord(fragSpv, 1u);
    AppendWord(fragSpv, 32u);
    // %2 = OpTypeInt 32 0 (uint)
    AppendWord(fragSpv, (4u << 16u) | 21u);
    AppendWord(fragSpv, 2u);
    AppendWord(fragSpv, 32u);
    AppendWord(fragSpv, 0u);
    // %3 = OpTypeVector %1 4
    AppendWord(fragSpv, (4u << 16u) | 23u);
    AppendWord(fragSpv, 3u);
    AppendWord(fragSpv, 1u);
    AppendWord(fragSpv, 4u);
    // %4 = OpTypeVector %2 4
    AppendWord(fragSpv, (4u << 16u) | 23u);
    AppendWord(fragSpv, 4u);
    AppendWord(fragSpv, 2u);
    AppendWord(fragSpv, 4u);
    // %5 = OpTypePointer Output %3
    AppendWord(fragSpv, (4u << 16u) | 32u);
    AppendWord(fragSpv, 5u);
    AppendWord(fragSpv, 3u);
    AppendWord(fragSpv, 3u);
    // %6 = OpTypePointer Output %4
    AppendWord(fragSpv, (4u << 16u) | 32u);
    AppendWord(fragSpv, 6u);
    AppendWord(fragSpv, 3u);
    AppendWord(fragSpv, 4u);
    // %7 = OpTypePointer Output %1
    AppendWord(fragSpv, (4u << 16u) | 32u);
    AppendWord(fragSpv, 7u);
    AppendWord(fragSpv, 3u);
    AppendWord(fragSpv, 1u);
    // OpVariable %5 %10 Output
    AppendWord(fragSpv, (4u << 16u) | 59u);
    AppendWord(fragSpv, 5u);
    AppendWord(fragSpv, 10u);
    AppendWord(fragSpv, 3u);
    // OpVariable %6 %11 Output
    AppendWord(fragSpv, (4u << 16u) | 59u);
    AppendWord(fragSpv, 6u);
    AppendWord(fragSpv, 11u);
    AppendWord(fragSpv, 3u);
    // OpVariable %7 %12 Output (BuiltIn)
    AppendWord(fragSpv, (4u << 16u) | 59u);
    AppendWord(fragSpv, 7u);
    AppendWord(fragSpv, 12u);
    AppendWord(fragSpv, 3u);

    HeapVector<ProgramColorOutputContract> fragOutputs;
    ok = ok
      && Expect(ExtractFragmentColorOutputsFromSpirv({fragSpv.data(), fragSpv.size()}, fragOutputs) && fragOutputs.size() == 2u
                    && fragOutputs[0].location == 0u && fragOutputs[0].type == FragmentOutputType::eFloat
                    && fragOutputs[1].location == 1u && fragOutputs[1].type == FragmentOutputType::eUInt,
                "SPIR-V fragment output reflection extracts float+uint locations and skips BuiltIns");

    // Vertex SPIR-V with BuiltIn VertexIndex only -> hasInputs == false
    HeapVector<uint8_t> vertFullscreenSpv;
    AppendWord(vertFullscreenSpv, 0x07230203u);
    AppendWord(vertFullscreenSpv, 0x00010000u);
    AppendWord(vertFullscreenSpv, 0u);
    AppendWord(vertFullscreenSpv, 10u);
    AppendWord(vertFullscreenSpv, 0u);
    AppendWord(vertFullscreenSpv, (4u << 16u) | 71u); // OpDecorate %3 BuiltIn VertexIndex(42)
    AppendWord(vertFullscreenSpv, 3u);
    AppendWord(vertFullscreenSpv, 11u);
    AppendWord(vertFullscreenSpv, 42u);
    AppendWord(vertFullscreenSpv, (4u << 16u) | 59u); // OpVariable %2 %3 Input
    AppendWord(vertFullscreenSpv, 2u);
    AppendWord(vertFullscreenSpv, 3u);
    AppendWord(vertFullscreenSpv, 1u);

    bool hasInputs = true;
    ok             = ok
                  && Expect(ExtractVertexHasInputsFromSpirv({vertFullscreenSpv.data(), vertFullscreenSpv.size()}, hasInputs) && !hasInputs,
                            "SPIR-V vertex reflection reports no vertex inputs when only BuiltIn inputs exist");

    // Add a non-builtin vertex Input variable %4 -> hasInputs == true
    AppendWord(vertFullscreenSpv, (4u << 16u) | 59u);
    AppendWord(vertFullscreenSpv, 2u);
    AppendWord(vertFullscreenSpv, 4u);
    AppendWord(vertFullscreenSpv, 1u);
    ok = ok
      && Expect(ExtractVertexHasInputsFromSpirv({vertFullscreenSpv.data(), vertFullscreenSpv.size()}, hasInputs) && hasInputs,
                "SPIR-V vertex reflection detects non-BuiltIn vertex attribute input");

    // Fragment SPIR-V discard/kill detection
    bool fragMayDiscard = true;
    ok                  = ok
                       && Expect(ExtractFragmentMayDiscardFromSpirv({fragSpv.data(), fragSpv.size()}, fragMayDiscard) && !fragMayDiscard,
                                 "SPIR-V fragment discard scan reports false when no OpKill/OpDemote/OpTerminate exists");
    AppendWord(fragSpv, (1u << 16u) | 252u); // OpKill
    ok = ok
      && Expect(ExtractFragmentMayDiscardFromSpirv({fragSpv.data(), fragSpv.size()}, fragMayDiscard) && fragMayDiscard,
                "SPIR-V fragment discard scan detects OpKill");

    return ok;
}

bool TestPositiveRasterAndMixedCompilation(const Compiler&              compiler,
                                           const RenderFeatureRegistry& registry,
                                           const CompileOptions&        opts)
{
    bool ok = true;

    // 1. Spec/04 TwoPassDemo compiles cleanly under raster profile
    {
        const CompileResult r =
            compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/Spec/04_two_pass_effect.zrl", registry, {}, opts);
        ok = ok
          && Expect(r.Succeeded() && r.entryPipelineName == "TwoPassDemo" && r.hasAuthoredFeatures
                        && HasString(r.requiredPrograms, "GenerateGradient")
                        && HasString(r.requiredPrograms, "CompositeFullscreen")
                        && HasString(r.authoredFeatures, "ComputeToFullscreenRaster"),
                    "Positive: Spec/04 TwoPassDemo compiles cleanly with raster profile");
    }

    // 2. PresentationOffscreen.zrl compiles cleanly and rejects binary export
    {
        const CompileResult r =
            compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/RasterHost/PresentationOffscreen.zrl", registry, {}, opts);
        ok = ok
          && Expect(r.Succeeded() && r.entryPipelineName == "PresentationOffscreen" && HasString(r.requiredPrograms, "Gradient")
                        && HasString(r.requiredPrograms, "Composite"),
                    "Positive: PresentationOffscreen.zrl compiles cleanly");
        Diagnostic saveErr;
        ok = ok
          && Expect(!SavePipelineAtomic(r.candidate, ZRL_TEST_TMP_DIR "/presentation_disallowed.zenpipeline", saveErr)
                        && saveErr.id == "ZRL7008",
                    "Deployment invariant: authored raster pipeline rejects binary .zenpipeline export");
    }

    // 3. MixedComputeRaster.zrl compiles cleanly with two independent chains + bypass
    {
        const CompileResult r =
            compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/RasterHost/MixedComputeRaster.zrl", registry, {}, opts);
        ok = ok
          && Expect(r.Succeeded() && r.entryPipelineName == "MixedComputeRaster" && r.candidate.steps.size() == 6u
                        && r.candidate.results.size() == 2u && HasString(r.requiredPrograms, "FillImageGuarded")
                        && HasString(r.requiredPrograms, "Composite"),
                    "Positive: MixedComputeRaster.zrl compiles cleanly (6 steps, 2 results)");
    }

    // 4. UnusedTransientCulled.zrl compiles cleanly with imported feature + allow_culling passes
    {
        const CompileResult r =
            compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/RasterHost/UnusedTransientCulled.zrl", registry, {}, opts);
        ok = ok
          && Expect(r.Succeeded() && r.entryPipelineName == "UnusedTransientCulled" && r.dependencies.size() == 2u,
                    "Positive: UnusedTransientCulled.zrl compiles cleanly and tracks import dependency");
    }

    // 5. Valid load: load on preserved imported texture and load: none with full_write, plus moved source buffer independence
    {
        CompileResult movedResult;
        {
            std::string transientSource = R"(
                feature PreservedAndDiscard {
                    input target: image;
                    output color: texture<R8G8B8A8UNORM>;
                    import dst = texture(target, contents: preserve);
                    transient tmp: texture {
                        format: R8G8B8A8UNORM;
                        extent: (dst.width, dst.height);
                        usage: [ColorAttachment, Sampled];
                    };
                    version tmpW = next(tmp);
                    version dstW = next(dst);
                    pass Gen: raster {
                        program: "Gradient";
                        allow_culling;
                        color_attachment(slot: 0, target: tmpW, load: none, store: store, full_write);
                        viewport(0, 0, dst.width, dst.height);
                        draw_fullscreen;
                    }
                    pass Overlay: raster {
                        program: "Composite";
                        color_attachment(slot: 0, target: dstW, load: load, store: store);
                        viewport(0, 0, dst.width, dst.height);
                        bind sampled_texture("gradient") = ("LinearClamp", tmpW);
                        draw_fullscreen;
                    }
                    output color = dstW;
                }
                pipeline P {
                    input target: image;
                    step S: PreservedAndDiscard { target = target; }
                    result S.color;
                }
            )";
            movedResult = CompileSnippet(compiler, registry, opts, "preserved_and_discard.zrl", transientSource);
            transientSource.assign(transientSource.size(), 'X');
        }
        RenderDiagnostic valDiag;
        ok = ok
          && Expect(movedResult.Succeeded() && movedResult.candidate.Validate(valDiag),
                    "Positive: load:load on preserved import + load:none full_write compiles and survives freed source");
    }

    // 6. CompileFeatureLibrary registers raster feature usable from native C++ RenderPipeline
    {
        const CompileResult lib =
            compiler.CompileFeatureLibraryFile(ZRL_SOURCE_DIR "/Examples/RasterHost/PresentationOffscreen.zrl", registry, opts);
        ok = ok
          && Expect(lib.Succeeded() && lib.candidate.registry.Find("PresentationStages") != nullptr,
                    "Positive: CompileFeatureLibrary registers authored raster feature");
    }

    return ok;
}

bool TestNegativeRasterCases(const Compiler& compiler, const RenderFeatureRegistry& registry, const CompileOptions& opts)
{
    bool ok = true;

    // 1. Invalid load: load from undefined imported contents (ZRL5025)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "bad_load_undefined.zrl", R"(
            feature BadLoad {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass P: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: dstW, load: load, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadLoad { target = target; } result S.color; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5025") && r.candidate.steps.empty(),
                                       "Negative: load:load from undefined contents rejected (ZRL5025) with empty candidate");
    }

    // 2. Invalid load: none + store: store without full_write (both undefined AND preserved contents!) -> ZRL5026
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "bad_load_none_no_fw.zrl", R"(
            feature BadNone {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass P: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: dstW, load: none, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadNone { target = target; } result S.color; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5026"),
                                       "Negative: load:none on undefined contents without full_write rejected (ZRL5026)");

        // Adversarial manager case: preserved import + load:none without full_write MUST also be rejected!
        const CompileResult rPreservedNoFw = CompileSnippet(compiler, registry, opts, "bad_preserve_load_none_no_fw.zrl", R"(
            feature BadPreserveNone {
                input target: image;
                output color: texture<R8G8B8A8UNORM>;
                import dst = texture(target, contents: preserve);
                transient grad: texture { format: dst.format; extent: (dst.width, dst.height); usage: [ColorAttachment, Sampled]; };
                version gradW = next(grad);
                version dstW = next(dst);
                pass Gradient: raster {
                    program: "Gradient";
                    allow_culling;
                    color_attachment(slot: 0, target: gradW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                pass Composite: raster {
                    program: "Composite";
                    color_attachment(slot: 0, target: dstW, load: none, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    bind sampled_texture("gradient") = ("LinearClamp", gradW);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadPreserveNone { target = target; } result S.color; }
        )");
        ok                                 = ok
                                          && Expect(!rPreservedNoFw.Succeeded() && HasDiagnostic(rPreservedNoFw, "ZRL5026"),
                                                    "Negative: load:none+store:store without full_write rejected even on contents:preserve (ZRL5026)");

        // Preserved transient + load:none + full_write with partial static viewport MUST also be rejected!
        const CompileResult rPreservedPartialNone =
            CompileSnippet(compiler, registry, opts, "bad_preserve_partial_none.zrl", R"(
            feature BadPreservePartialNone {
                output color: texture;
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (32, 32); usage: [ColorAttachment, Sampled]; };
                version tmpInit = next(tmp);
                version tmpNext = next(tmpInit);
                pass Init: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpInit, load: clear, store: store);
                    viewport(0, 0, 32, 32);
                    draw_fullscreen;
                }
                pass PartialNone: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpNext, load: none, store: store, full_write);
                    viewport(0, 0, 16, 16);
                    draw_fullscreen;
                }
                output color = tmpNext;
            }
            pipeline P { step S: BadPreservePartialNone {} result S.color; }
        )");
        ok =
            ok
            && Expect(
                !rPreservedPartialNone.Succeeded() && HasDiagnostic(rPreservedPartialNone, "ZRL5026"),
                "Negative: partial-viewport load:none+store:store+full_write rejected even when prior version defined (ZRL5026)");

        // Unguaranteed program (guaranteesFullRasterCoverage = false) claiming full_write rejected for BOTH static & dynamic!
        CompileOptions unguaranteedOpts = opts;
        for (ProgramContract& prog : unguaranteedOpts.host.programs)
        {
            if (prog.name == "Gradient")
            {
                prog.guaranteesFullRasterCoverage = false;
            }
        }
        const CompileResult rStaticNoGuar = CompileSnippet(compiler, registry, unguaranteedOpts, "bad_static_no_guar.zrl", R"(
            feature StaticNoGuar {
                output color: texture;
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (32, 32); usage: [ColorAttachment, Sampled]; };
                version tmpW = next(tmp);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: none, store: store, full_write);
                    viewport(0, 0, 32, 32);
                    draw_fullscreen;
                }
                output color = tmpW;
            }
            pipeline P { step S: StaticNoGuar {} result S.color; }
        )");
        ok                                = ok
                                         && Expect(
                                                !rStaticNoGuar.Succeeded() && HasDiagnostic(rStaticNoGuar, "ZRL5037"),
                                                "Negative: static full_write rejected when host contract does not guarantee full raster coverage (ZRL5037)");

        const CompileResult rDynNoGuar    = CompileSnippet(compiler, registry, unguaranteedOpts, "bad_dyn_no_guar.zrl", R"(
            feature DynNoGuar {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: dstW, load: clear, store: store, full_write);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: DynNoGuar { target = target; } result S.color; }
        )");
        ok                                = ok
                                         && Expect(!rDynNoGuar.Succeeded() && HasDiagnostic(rDynNoGuar, "ZRL5037"),
                                                   "Negative: dynamic full_write overclaim rejected when host contract does not guarantee coverage (ZRL5037)");

        // Deferred (no offline program contract) claiming full_write rejected (reflection cannot prove no discard!)
        CompileOptions deferredOpts;
        deferredOpts.host.requireProgramContracts = false;
        const CompileResult rDeferredFw = CompileSnippet(compiler, registry, deferredOpts, "bad_deferred_fw.zrl", R"(
            feature DeferredFw {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: dstW, load: none, store: store, full_write);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: DeferredFw { target = target; } result S.color; }
        )");
        ok                              = ok
                                       && Expect(!rDeferredFw.Succeeded() && HasDiagnostic(rDeferredFw, "ZRL5037"),
                                                 "Negative: deferred full_write without host coverage contract rejected (ZRL5037)");
    }

    // 3. Invalid load: load combined with full_write (ZRL5031)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "bad_load_with_fw.zrl", R"(
            feature BadLoadFw {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: preserve);
                version dstW = next(dst);
                pass P: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: dstW, load: load, store: store, full_write);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadLoadFw { target = target; } result S.color; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5031"), "Negative: load:load with full_write rejected (ZRL5031)");
    }

    // 4. store: none leaves contents undefined for downstream output/read (ZRL5025)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "bad_store_none.zrl", R"(
            feature BadStore {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass P: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: dstW, load: clear, store: none);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadStore { target = target; } result S.color; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5025"),
                                       "Negative: publishing store:none attachment rejected as undefined (ZRL5025)");
    }

    // 5. Partial-viewport load: clear on undefined static transient (ZRL5026) and viewport exceeding attachment (ZRL5056)
    {
        const CompileResult rPartial = CompileSnippet(compiler, registry, opts, "bad_partial_vp.zrl", R"(
            feature BadPartial {
                output color: texture;
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (64, 64); usage: [ColorAttachment, Sampled]; };
                version tmpW = next(tmp);
                pass P: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: clear, store: store);
                    viewport(0, 0, 32, 32);
                    draw_fullscreen;
                }
                output color = tmpW;
            }
            pipeline P { step S: BadPartial {} result S.color; }
        )");
        ok                           = ok
                                    && Expect(!rPartial.Succeeded() && HasDiagnostic(rPartial, "ZRL5026"),
                                              "Negative: partial-viewport load:clear on undefined transient rejected (ZRL5026)");

        const CompileResult rExceeds = CompileSnippet(compiler, registry, opts, "bad_vp_exceeds.zrl", R"(
            feature BadExceeds {
                output color: texture;
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (64, 48); usage: [ColorAttachment, Sampled]; };
                version tmpW = next(tmp);
                pass P: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: clear, store: store);
                    viewport(16, 0, 64, 48);
                    draw_fullscreen;
                }
                output color = tmpW;
            }
            pipeline P { step S: BadExceeds {} result S.color; }
        )");
        ok                           = ok
                                    && Expect(!rExceeds.Succeeded() && HasDiagnostic(rExceeds, "ZRL5056"),
                                              "Negative: viewport exceeding attachment extent rejected (ZRL5056)");
    }

    // 6. Missing sampler on sampled_texture (ZRL5034) and unknown host sampler (ZRL5033)
    {
        const CompileResult rMissingSampler = CompileSnippet(compiler, registry, opts, "bad_missing_sampler.zrl", R"(
            feature BadMissingSampler {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (dst.width, dst.height); usage: [ColorAttachment, Sampled]; };
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                pass C: raster {
                    program: "Composite";
                    color_attachment(slot: 0, target: dstW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    bind sampled_texture("gradient") = tmpW;
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadMissingSampler { target = target; } result S.color; }
        )");
        ok                                  = ok
                                           && Expect(!rMissingSampler.Succeeded() && HasDiagnostic(rMissingSampler, "ZRL5034"),
                                                     "Negative: sampled_texture without sampler rejected (ZRL5034)");

        const CompileResult rUnknownSampler = CompileSnippet(compiler, registry, opts, "bad_unknown_sampler.zrl", R"(
            feature BadUnknownSampler {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (dst.width, dst.height); usage: [ColorAttachment, Sampled]; };
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                pass C: raster {
                    program: "Composite";
                    color_attachment(slot: 0, target: dstW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    bind sampled_texture("gradient") = ("NoSuchSampler", tmpW);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadUnknownSampler { target = target; } result S.color; }
        )");
        ok                                  = ok
                                           && Expect(!rUnknownSampler.Succeeded() && HasDiagnostic(rUnknownSampler, "ZRL5033"),
                                                     "Negative: unknown host sampler rejected (ZRL5033)");
    }

    // 7. Incompatible attachment format: UInt attachment with float fragment shader (ZRL5055) & output port format mismatch (ZRL5034)
    {
        const CompileResult rUIntFmt    = CompileSnippet(compiler, registry, opts, "bad_uint_attach.zrl", R"(
            feature BadUIntFmt {
                output color: texture;
                transient tmp: texture { format: R8G8B8A8UInt; extent: (32, 32); usage: [ColorAttachment, Sampled]; };
                version tmpW = next(tmp);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: clear, store: store);
                    viewport(0, 0, 32, 32);
                    draw_fullscreen;
                }
                output color = tmpW;
            }
            pipeline P { step S: BadUIntFmt {} result S.color; }
        )");
        ok                              = ok
                                       && Expect(!rUIntFmt.Succeeded() && HasDiagnostic(rUIntFmt, "ZRL5055"),
                                                 "Negative: R8G8B8A8UInt color attachment rejected for float fragment shader (ZRL5055)");

        const CompileResult rOutPortFmt = CompileSnippet(compiler, registry, opts, "bad_out_port_fmt.zrl", R"(
            feature BadOutFmt {
                output color: texture<R16G16B16A16SFloat>;
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (32, 32); usage: [ColorAttachment, Sampled]; };
                version tmpW = next(tmp);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: clear, store: store);
                    viewport(0, 0, 32, 32);
                    draw_fullscreen;
                }
                output color = tmpW;
            }
            pipeline P { step S: BadOutFmt {} result S.color; }
        )");
        ok                              = ok
                                       && Expect(!rOutPortFmt.Succeeded() && HasDiagnostic(rOutPortFmt, "ZRL5034"),
                                                 "Negative: texture output port format mismatch rejected (ZRL5034)");
    }

    // 8. Reflection disagreement: compute shader in raster pass, vertex-input shader, missing binding, extra slot, mismatched multi-attachment extents
    {
        const CompileResult rWrongStage = CompileSnippet(compiler, registry, opts, "bad_stage.zrl", R"(
            feature BadStage {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass G: raster {
                    program: "FillImageGuarded";
                    color_attachment(slot: 0, target: dstW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadStage { target = target; } result S.color; }
        )");
        ok                              = ok
                                       && Expect(!rWrongStage.Succeeded() && HasDiagnostic(rWrongStage, "ZRL5034"),
                                                 "Negative: compute shader in raster pass rejected (ZRL5034)");

        CompileOptions  vtxInOpts       = opts;
        ProgramContract vtxInProg;
        vtxInProg.name = "MeshShader";
        vtxInProg.stages.SetFlags(RHIShaderStageFlagBits::eVertex, RHIShaderStageFlagBits::eFragment);
        vtxInProg.hasVertexInputs    = true;
        vtxInProg.hasColorOutputInfo = true;
        vtxInProg.colorOutputs.push_back({0u, FragmentOutputType::eFloat});
        vtxInOpts.host.programs.push_back(std::move(vtxInProg));

        ProgramContract mrtProg;
        mrtProg.name = "TwoColorOut";
        mrtProg.stages.SetFlags(RHIShaderStageFlagBits::eVertex, RHIShaderStageFlagBits::eFragment);
        mrtProg.hasVertexInputs    = false;
        mrtProg.hasColorOutputInfo = true;
        mrtProg.colorOutputs.push_back({0u, FragmentOutputType::eFloat});
        mrtProg.colorOutputs.push_back({1u, FragmentOutputType::eFloat});
        vtxInOpts.host.programs.push_back(std::move(mrtProg));

        const CompileResult rVtxIn           = CompileSnippet(compiler, registry, vtxInOpts, "bad_vtx_in.zrl", R"(
            feature BadVtx {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass G: raster {
                    program: "MeshShader";
                    color_attachment(slot: 0, target: dstW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadVtx { target = target; } result S.color; }
        )");
        ok                                   = ok
                                            && Expect(!rVtxIn.Succeeded() && HasDiagnostic(rVtxIn, "ZRL5034"),
                                                      "Negative: vertex-input shader rejected for draw_fullscreen (ZRL5034)");

        const CompileResult rMissingBind     = CompileSnippet(compiler, registry, opts, "bad_missing_bind.zrl", R"(
            feature BadMissingBind {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass C: raster {
                    program: "Composite";
                    color_attachment(slot: 0, target: dstW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadMissingBind { target = target; } result S.color; }
        )");
        ok                                   = ok
                                            && Expect(!rMissingBind.Succeeded() && HasDiagnostic(rMissingBind, "ZRL5032"),
                                                      "Negative: missing required sampled_texture binding rejected (ZRL5032)");

        const CompileResult rMissingFragSlot = CompileSnippet(compiler, registry, vtxInOpts, "bad_missing_mrt_slot.zrl", R"(
            feature BadMissingSlot {
                output color: texture;
                transient a: texture { format: R8G8B8A8UNORM; extent: (32, 32); usage: [ColorAttachment, Sampled]; };
                version aW = next(a);
                pass G: raster {
                    program: "TwoColorOut";
                    color_attachment(slot: 0, target: aW, load: clear, store: store);
                    viewport(0, 0, 32, 32);
                    draw_fullscreen;
                }
                output color = aW;
            }
            pipeline P { step S: BadMissingSlot {} result S.color; }
        )");
        ok                                   = ok
                                            && Expect(!rMissingFragSlot.Succeeded() && HasDiagnostic(rMissingFragSlot, "ZRL5055"),
                                                      "Negative: missing color_attachment for fragment output location 1 rejected (ZRL5055)");

        const CompileResult rMismatchedExt   = CompileSnippet(compiler, registry, vtxInOpts, "bad_mrt_extents.zrl", R"(
            feature BadMrtExt {
                output color: texture;
                transient a: texture { format: R8G8B8A8UNORM; extent: (32, 32); usage: [ColorAttachment, Sampled]; };
                transient b: texture { format: R8G8B8A8UNORM; extent: (16, 32); usage: [ColorAttachment, Sampled]; };
                version aW = next(a);
                version bW = next(b);
                pass G: raster {
                    program: "TwoColorOut";
                    color_attachment(slot: 0, target: aW, load: clear, store: store);
                    color_attachment(slot: 1, target: bW, load: clear, store: store);
                    viewport(0, 0, 16, 32);
                    draw_fullscreen;
                }
                output color = aW;
            }
            pipeline P { step S: BadMrtExt {} result S.color; }
        )");
        ok                                   = ok
                                            && Expect(!rMismatchedExt.Succeeded() && HasDiagnostic(rMismatchedExt, "ZRL5056"),
                                                      "Negative: mismatched color attachment extents rejected (ZRL5056)");
    }

    // 9. Aliasing (same texture sampled and color attachment in same raster pass -> ZRL5029), allow_culling on imported write (ZRL5028), missing usage (ZRL5034), missing draw_fullscreen (ZRL5052)
    {
        const CompileResult rAlias      = CompileSnippet(compiler, registry, opts, "bad_raster_alias.zrl", R"(
            feature BadAlias {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: preserve);
                version dstW = next(dst);
                pass C: raster {
                    program: "Composite";
                    color_attachment(slot: 0, target: dstW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    bind sampled_texture("gradient") = ("LinearClamp", dst);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadAlias { target = target; } result S.color; }
        )");
        ok                              = ok
                                       && Expect(!rAlias.Succeeded() && HasDiagnostic(rAlias, "ZRL5029"),
                                                 "Negative: sampling and writing same texture allocation in one raster pass rejected (ZRL5029)");

        const CompileResult rCullImport = CompileSnippet(compiler, registry, opts, "bad_raster_cull.zrl", R"(
            feature BadCull {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass G: raster {
                    program: "Gradient";
                    allow_culling;
                    color_attachment(slot: 0, target: dstW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                    draw_fullscreen;
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadCull { target = target; } result S.color; }
        )");
        ok                              = ok
                                       && Expect(!rCullImport.Succeeded() && HasDiagnostic(rCullImport, "ZRL5028"),
                                                 "Negative: allow_culling on raster pass writing imported texture rejected (ZRL5028)");

        const CompileResult rNoUsage    = CompileSnippet(compiler, registry, opts, "bad_raster_usage.zrl", R"(
            feature BadUsage {
                output color: texture;
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (16, 16); usage: [Sampled]; };
                version tmpW = next(tmp);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: clear, store: store);
                    viewport(0, 0, 16, 16);
                    draw_fullscreen;
                }
                output color = tmpW;
            }
            pipeline P { step S: BadUsage {} result S.color; }
        )");
        ok                              = ok
                                       && Expect(!rNoUsage.Succeeded() && HasDiagnostic(rNoUsage, "ZRL5034"),
                                                 "Negative: transient lacking ColorAttachment usage rejected (ZRL5034)");

        const CompileResult rNoDraw     = CompileSnippet(compiler, registry, opts, "bad_no_draw.zrl", R"(
            feature BadNoDraw {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                version dstW = next(dst);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: dstW, load: clear, store: store);
                    viewport(0, 0, dst.width, dst.height);
                }
                output color = dstW;
            }
            pipeline P { input target: image; step S: BadNoDraw { target = target; } result S.color; }
        )");
        ok                              = ok
                                       && Expect(!rNoDraw.Succeeded() && HasDiagnostic(rNoDraw, "ZRL5052"),
                                                 "Negative: raster pass missing draw_fullscreen rejected (ZRL5052)");
    }

    // 10. Setting override breaking viewport bounds fails factory validation cleanly
    {
        const CompileResult r = compiler.CompileFeatureLibrary({"setting_vp_override.zrl", R"(
            feature VpSetting {
                output color: texture;
                setting vpW: uint32 = 32 range 1 .. 128;
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (32, 32); usage: [ColorAttachment, Sampled]; };
                version tmpW = next(tmp);
                pass G: raster {
                    program: "Gradient";
                    color_attachment(slot: 0, target: tmpW, load: clear, store: store);
                    viewport(0, 0, setting.vpW, 32);
                    draw_fullscreen;
                }
                output color = tmpW;
            }
        )"},
                                                               registry, opts);
        ok = ok && Expect(r.Succeeded(), "Valid compile with setting override deferred to feature instantiation");
        if (r.Succeeded())
        {
            const RenderFeatureType* ft = r.candidate.registry.Find("VpSetting");
            ok                          = ok && Expect(ft != nullptr, "Authored VpSetting feature registered");
            if (ft != nullptr)
            {
                const RenderParameter          badParam{NameID("vpW"), uint32_t(64u), 1.0, 128.0, {}};
                const UniquePtr<RenderFeature> badInst = ft->create({&badParam, 1u});
                const RenderParameter          goodParam{NameID("vpW"), uint32_t(32u), 1.0, 128.0, {}};
                const UniquePtr<RenderFeature> goodInst = ft->create({&goodParam, 1u});
                ok                                      = ok
                                                       && Expect(!static_cast<bool>(badInst) && static_cast<bool>(goodInst),
                                                                 "Factory ValidateResolvedSettings rejects out-of-bounds raster viewport override");
            }
        }
    }

    return ok;
}
} // namespace

int main()
{
    bool                  ok = TestSpirvReflectionHelpers();
    RenderFeatureRegistry registry;
    HostContract          hostContract;
    std::string           profileErr;
    ok = ok && Expect(profiles::RegisterRasterProfile(registry, hostContract, profileErr), "RegisterRasterProfile succeeded");

    if (ok)
    {
        Compiler       compiler;
        CompileOptions opts;
        opts.host = std::move(hostContract);
        ok        = ok && TestPositiveRasterAndMixedCompilation(compiler, registry, opts)
                 && TestNegativeRasterCases(compiler, registry, opts);
    }

    std::printf("ZenRenderLangAuthoredRasterTests: %s\n", ok ? "PASSED" : "FAILED");
    return ok ? 0 : 1;
}
