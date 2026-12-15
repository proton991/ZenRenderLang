#include "Profiles/HostProfiles.h"
#include "ZenRenderLang/Compiler.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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

bool HasDiagnostic(const HeapVector<Diagnostic>& diagnostics, std::string_view id)
{
    bool found = false;
    for (const Diagnostic& diag : diagnostics)
    {
        if (diag.id == id)
        {
            found = true;
            break;
        }
    }
    return found;
}

bool HasDiagnostic(const CompileResult& result, std::string_view id)
{
    return HasDiagnostic(result.diagnostics, id);
}

bool HasDiagnosticContaining(const CompileResult& result, std::string_view id, std::string_view substr)
{
    bool found = false;
    for (const Diagnostic& diag : result.diagnostics)
    {
        if (diag.id == id && diag.message.find(substr) != std::string::npos)
        {
            found = true;
            break;
        }
    }
    return found;
}

CompileOptions MakeComputeCompileOptions(RenderFeatureRegistry& outRegistry, bool withTightLimits = false)
{
    CompileOptions opts;
    std::string    err;
    profiles::RegisterComputeProfile(outRegistry, opts.host, err);
    if (withTightLimits)
    {
        DeviceLimits limits;
        limits.maxComputeWorkGroupCount       = {16u, 16u, 4u};
        limits.maxComputeWorkGroupSize        = {64u, 64u, 16u};
        limits.maxComputeWorkGroupInvocations = 256u;
        limits.maxStorageBufferRange          = 4096u;
        limits.maxTextureDimension2D          = 256u;
        opts.host.deviceLimits                = limits;
    }
    return opts;
}

#ifdef _WIN32
bool RunProcessCapture(const std::string& commandLine, int& outExitCode, std::string& outCombined)
{
    bool launched = false;
    outExitCode   = -1;
    outCombined.clear();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe   = nullptr;
    HANDLE writePipe  = nullptr;
    if (CreatePipe(&readPipe, &writePipe, &sa, 0) != 0)
    {
        SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOA si{};
        si.cb         = sizeof(si);
        si.dwFlags    = STARTF_USESTDHANDLES;
        si.hStdOutput = writePipe;
        si.hStdError  = writePipe;
        si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi{};
        std::string         mutableCmd = commandLine;
        if (CreateProcessA(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)
            != 0)
        {
            CloseHandle(writePipe);
            writePipe = nullptr;

            char  buffer[1024];
            DWORD bytesRead = 0u;
            while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) != 0 && bytesRead > 0u)
            {
                outCombined.append(buffer, bytesRead);
            }
            WaitForSingleObject(pi.hProcess, 30000);
            DWORD code = 1u;
            GetExitCodeProcess(pi.hProcess, &code);
            outExitCode = static_cast<int>(code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            launched = true;
        }
        if (writePipe != nullptr)
        {
            CloseHandle(writePipe);
        }
        CloseHandle(readPipe);
    }
    return launched;
}
#endif

bool TestPositiveComputeReadbackAndGuarded()
{
    RenderFeatureRegistry registry;
    const CompileOptions  opts = MakeComputeCompileOptions(registry, false);
    Compiler              compiler;

    // 1. Compile Examples/ComputeHost/ComputeReadback.zrl (imports PatternReadback from Spec/04!)
    const std::string   crPath = ZRL_SOURCE_DIR "/Examples/ComputeHost/ComputeReadback.zrl";
    const CompileResult cr     = compiler.CompileFile(crPath, registry, {}, opts);

    bool ok = Expect(cr.Succeeded(), "ComputeReadback.zrl (importing Spec/04 PatternReadback) compiles cleanly")
           && Expect(cr.entryPipelineName == "ComputeReadback", "Entry pipeline name is ComputeReadback")
           && Expect(cr.hasAuthoredFeatures && cr.authoredFeatures.size() == 1u && cr.authoredFeatures[0] == "PatternReadback",
                     "Authored feature PatternReadback registered")
           && Expect(cr.requiredPrograms.size() == 1u && cr.requiredPrograms[0] == "WritePattern",
                     "Required program WritePattern recorded")
           && Expect(cr.dependencies.size() == 2u, "Tracked both ComputeReadback.zrl and 04_two_pass_effect.zrl dependencies")
           && Expect(registry.Find("PatternReadback") == nullptr,
                     "Host registry remains unmodified; authored factory lives only in candidate registry")
           && Expect(cr.candidate.registry.Find("PatternReadback") != nullptr,
                     "Candidate registry exposes compiled PatternReadback factory");

    // 2. Import PatternReadback directly from Examples/Spec/04_two_pass_effect.zrl using importRoots
    {
        CompileOptions spec04Opts = opts;
        spec04Opts.importRoots.push_back(ZRL_SOURCE_DIR "/Examples");
        const std::string   src = R"(
            import "Spec/04_two_pass_effect.zrl";
            pipeline FromSpec04 {
                input readback: ReadbackBuffer;
                step S: PatternReadback { readback = readback; }
                result S.data;
            }
        )";
        const CompileResult r   = compiler.Compile({"from_spec04.zrl", src}, registry, {}, spec04Opts);
        ok                      = ok
                               && Expect(r.Succeeded() && r.entryPipelineName == "FromSpec04",
                                         "Importing PatternReadback directly from Spec/04 compiles cleanly without tripping M5 raster");
    }

    // 3. Compile Examples/ComputeHost/GuardedOddReadback.zrl
    const std::string   oddPath = ZRL_SOURCE_DIR "/Examples/ComputeHost/GuardedOddReadback.zrl";
    const CompileResult odd     = compiler.CompileFile(oddPath, registry, {}, opts);
    ok                          = ok && Expect(odd.Succeeded(), "GuardedOddReadback.zrl compiles cleanly")
                               && Expect(odd.requiredPrograms.size() == 1u && odd.requiredPrograms[0] == "WritePatternGuarded",
                                         "GuardedOddReadback records required program WritePatternGuarded");

    // 3. Compile from ephemeral memory buffer and wipe source buffer immediately; factory still instantiates!
    if (ok)
    {
        CompileResult ephemeralResult;
        {
            std::string src = R"(
                feature InlineCompute {
                    input readback: ReadbackBuffer;
                    output outBuf: buffer;
                    transient tmp: buffer {
                        size: 256 * 4;
                        usage: [StorageBuffer, TransferSrcBuffer];
                    };
                    import dst = buffer(readback, contents: undefined);
                    version tmpW = next(tmp);
                    version dstW = next(dst);
                    pass Gen: compute {
                        program: "WritePattern";
                        allow_culling;
                        bind storage_buffer("Pattern") = tmpW full_write;
                        dispatch(4, 1, 1) workgroup(64, 1, 1);
                    }
                    pass Copy: transfer {
                        copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024);
                    }
                    output outBuf = dstW;
                }
                pipeline Main {
                    input readback: ReadbackBuffer;
                    step S: InlineCompute { readback = readback; }
                    result S.outBuf;
                }
            )";
            ephemeralResult = compiler.Compile({"ephemeral.zrl", src}, registry, {}, opts);
            src.assign(src.size(), 'X');
        }
        const RenderFeatureType* fType = ephemeralResult.candidate.registry.Find("InlineCompute");
        ok                             = ok
                                      && Expect(ephemeralResult.Succeeded() && fType != nullptr && bool(fType->create),
                                                "Ephemeral source compiled and factory survives after source buffer wiped");
        if (ok)
        {
            UniquePtr<RenderFeature> inst = fType->create(fType->defaults);
            ok = Expect(static_cast<bool>(inst), "Authored feature factory instantiates cleanly from immutable desc");
        }
    }

    return ok;
}

bool TestFeatureLibraryCallableFromNativeGraph()
{
    RenderFeatureRegistry hostRegistry;
    const CompileOptions  opts = MakeComputeCompileOptions(hostRegistry, false);

    MemorySourceResolver resolver;
    resolver.AddFile("lib/pattern.zrl", R"(
        feature LibPattern {
            input readback: ReadbackBuffer;
            output data: buffer;
            transient tmp: buffer {
                size: 1024;
                usage: [StorageBuffer, TransferSrcBuffer];
            };
            import dst = buffer(readback, contents: undefined);
            version tmpW = next(tmp);
            version dstW = next(dst);
            pass Gen: compute {
                program: "WritePattern";
                allow_culling;
                bind storage_buffer("Pattern") = tmpW full_write;
                dispatch(4, 1, 1) workgroup(64, 1, 1);
            }
            pass Copy: transfer {
                copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024);
            }
            output data = dstW;
        }
    )");
    resolver.AddFile("root_lib.zrl", R"(
        import "lib/pattern.zrl";
        feature RootHelper {
            input srcBuf: buffer;
            input readback: ReadbackBuffer;
            output outBuf: buffer;
            import dst = buffer(readback, contents: undefined);
            version dstW = next(dst);
            pass ForwardCopy: transfer {
                copy_buffer(srcBuf -> dstW, src_offset: 0, dst_offset: 0, size: srcBuf.size);
            }
            output outBuf = dstW;
        }
    )");

    CompileOptions libOpts = opts;
    libOpts.resolver       = &resolver;

    Compiler            compiler;
    const CompileResult libRes = compiler.CompileFeatureLibraryFile("root_lib.zrl", hostRegistry, libOpts);

    bool ok                    = Expect(libRes.Succeeded() && libRes.hasAuthoredFeatures,
                                        "CompileFeatureLibrary succeeds on feature-only library with imported pass feature")
                              && Expect(libRes.candidate.registry.Find("LibPattern") != nullptr
                                            && libRes.candidate.registry.Find("RootHelper") != nullptr,
                                        "Both imported LibPattern and local RootHelper registered in candidate registry")
                              && Expect(hostRegistry.Find("LibPattern") == nullptr, "Original host registry untouched");

    // Build a native C++ RenderPipeline calling the imported ZRL feature directly!
    if (ok)
    {
        RenderPipeline nativePipeline;
        nativePipeline.registry = libRes.candidate.registry;
        const RenderSource rbIn = nativePipeline.AddInput<RHIResourcePtr<RHIBuffer>>("readback");
        nativePipeline.steps.push_back(RenderStep{"NativeStep", "LibPattern", {{"readback", rbIn}}, {}, {}, {}, false});
        nativePipeline.results.push_back(RenderSource{"NativeStep", "data"});

        RenderDiagnostic diag;
        ok = Expect(nativePipeline.Validate(diag),
                    "Native C++ RenderPipeline validates cleanly when instantiating imported ZRL pass feature");
    }

    return ok;
}

bool TestTextureComputeAndCopyAndValidPartialCopy()
{
    RenderFeatureRegistry registry;
    const CompileOptions  opts = MakeComputeCompileOptions(registry, false);
    Compiler              compiler;

    // 1. Image import + transient texture + storage_image + copy_texture
    const std::string   texSrc = R"(
        feature ImageCopyEffect {
            input target: image;
            output outTex: texture;
            setting bias: uint32 = 42 range 0 .. 255;

            import dst = texture(target, contents: undefined);
            transient tmp: texture {
                format: dst.format;
                extent: (dst.width, dst.height);
                usage: [Storage, TransferSrc];
            };
            version tmpW = next(tmp);
            version dstW = next(dst);

            pass Fill: compute {
                program: "FillImageGuarded";
                allow_culling;
                bind storage_image("OutImage") = tmpW full_write;
                bind value("BiasParams")       = setting.bias;
                dispatch(ceil_div(dst.width, 8), ceil_div(dst.height, 8), 1) workgroup(8, 8, 1);
            }
            pass Blit: transfer {
                copy_texture(tmpW -> dstW);
            }
            output outTex = dstW;
        }
        pipeline TexPipe {
            input target: image;
            step E: ImageCopyEffect { target = target; }
            result E.outTex;
        }
    )";
    const CompileResult texRes = compiler.Compile({"tex.zrl", texSrc}, registry, {}, opts);
    bool ok = Expect(texRes.Succeeded(), "Image import + transient texture + storage_image + copy_texture compiles cleanly");

    // 2. Valid partial copy onto a defined (host_written or previously written) buffer
    const std::string   partialOkSrc = R"(
        feature ValidPartialCopy {
            input readback: ReadbackBuffer;
            output data: buffer;
            transient tmp: buffer {
                size: 1024;
                usage: [StorageBuffer, TransferSrcBuffer];
            };
            import dst = buffer(readback, contents: host_written);
            version tmpW = next(tmp);
            version dstW = next(dst);
            pass Gen: compute {
                program: "WritePattern";
                allow_culling;
                bind storage_buffer("Pattern") = tmpW full_write;
                dispatch(4, 1, 1) workgroup(64, 1, 1);
            }
            pass Patch: transfer {
                copy_buffer(tmpW -> dstW, src_offset: 256, dst_offset: 256, size: 256);
            }
            output data = dstW;
        }
        pipeline PartialOk {
            input readback: ReadbackBuffer;
            step S: ValidPartialCopy { readback = readback; }
            result S.data;
        }
    )";
    const CompileResult partialOkRes = compiler.Compile({"partial_ok.zrl", partialOkSrc}, registry, {}, opts);
    ok = ok && Expect(partialOkRes.Succeeded(), "Valid partial copy_buffer onto host_written defined buffer compiles cleanly");

    return ok;
}

CompileResult CompileSnippet(const Compiler&              compiler,
                             const RenderFeatureRegistry& registry,
                             const CompileOptions&        opts,
                             const char*                  name,
                             const char*                  src)
{
    return compiler.Compile({name, src}, registry, {}, opts);
}

bool TestAllM4NegativeCases()
{
    RenderFeatureRegistry registry;
    const CompileOptions  opts      = MakeComputeCompileOptions(registry, false);
    const CompileOptions  tightOpts = MakeComputeCompileOptions(registry, true);
    Compiler              compiler;

    bool ok = true;

    // 1. Missing required shader binding (ZRL5032)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "missing_binding.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePatternGuarded";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok = ok && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5032"), "Negative: missing binding rejected with ZRL5032");
    }

    // 2. Wrong storage type (uniform_buffer bound to storage_buffer descriptor, ZRL5034)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "wrong_storage.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [UniformBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind uniform_buffer("Pattern") = tmpW;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok = ok && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5034"), "Negative: wrong storage type rejected with ZRL5034");
    }

    // 3. Out-of-range buffer copy (ZRL5039)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "oob_copy.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 512, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok = ok && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5039"), "Negative: out-of-range copy rejected with ZRL5039");
    }

    // 4. Unwritten read (reading transient base resource without a producer, ZRL5025)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "unwritten_read.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version dstW = next(dst);
                pass Copy: transfer { copy_buffer(tmp -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok = ok && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5025"), "Negative: unwritten read rejected with ZRL5025");
    }

    // 5. Stale version output (publishing v1 when v2 = next(v1) exists, ZRL5024)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "stale_version.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstV1 = next(dst);
                version dstV2 = next(dstV1);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy1: transfer { copy_buffer(tmpW -> dstV1, src_offset: 0, dst_offset: 0, size: 1024); }
                pass Copy2: transfer { copy_buffer(tmpW -> dstV2, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstV1;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok =
            ok && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5024"), "Negative: stale version output rejected with ZRL5024");
    }

    // 6. Transient root result (ZRL5027)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "transient_root.zrl", R"(
            feature TransientOnly {
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer]; };
                version tmpW = next(tmp);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                output data = tmpW;
            }
            pipeline P {
                step S: TransientOnly {}
                result S.data;
            }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5027"), "Negative: transient root result rejected with ZRL5027");
    }

    // 7. Over-dispatch of unguarded shader (5 * 64 = 320 > 256 elements, ZRL5036)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "over_dispatch.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(5, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5036"),
                                       "Negative: over-dispatch of unguarded shader rejected with ZRL5036");
    }

    // 8. Under-coverage claiming full_write (3 * 64 = 192 < 256 elements, ZRL5037)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "under_coverage.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(3, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5037"), "Negative: under-coverage full_write rejected with ZRL5037");
    }

    // 9. Partial copy into undefined buffer (dst_offset != 0 on undefined, ZRL5038)
    {
        const CompileResult r = CompileSnippet(compiler, registry, opts, "partial_copy_undef.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 64, size: 512); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5038"),
                                       "Negative: partial copy into undefined buffer rejected with ZRL5038");
    }

    // 10. Device limits exceeded (dispatch > maxComputeWorkGroupCount and buffer > maxStorageBufferRange)
    {
        const CompileResult r = CompileSnippet(compiler, registry, tightOpts, "limits_exceeded.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 8192; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(32, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 8192); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && (HasDiagnostic(r, "ZRL5046") || HasDiagnostic(r, "ZRL5035")),
                                       "Negative: device storage/dispatch limits enforced at compile time");
    }

    // 11. Aliasing: duplicate import of same host pin (ZRL5011) & same-pass write+read alias (ZRL5029)
    {
        const CompileResult r1 = CompileSnippet(compiler, registry, opts, "dup_import_alias.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                import a = buffer(readback, contents: undefined);
                import b = buffer(readback, contents: undefined);
                version bW = next(b);
                pass Copy: transfer { copy_buffer(a -> bW, src_offset: 0, dst_offset: 0, size: 4); }
                output data = bW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                     = ok
                              && Expect(!r1.Succeeded() && HasDiagnostic(r1, "ZRL5011"),
                                        "Negative: duplicate import of same host input rejected with ZRL5011");

        const CompileResult r2 = CompileSnippet(compiler, registry, opts, "same_pass_alias.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW1 = next(tmp);
                version tmpW2 = next(tmpW1);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW1 full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass BadAlias: compute {
                    program: "AddOffsetGuarded";
                    bind storage_buffer("InputPattern")  = tmpW1;
                    bind storage_buffer("OutputPattern") = tmpW2 full_write;
                    bind value("Params")                 = 256;
                    bind value("OffsetParams")           = 1;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW2 -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                     = ok
                              && Expect(!r2.Succeeded() && HasDiagnostic(r2, "ZRL5029"),
                                        "Negative: same-pass read+write alias on same allocation rejected with ZRL5029");
    }

    // 12. Branching version (ZRL5020), division by zero (ZRL5045), allow_culling on imported write (ZRL5028)
    {
        const CompileResult rBranch  = CompileSnippet(compiler, registry, opts, "branch_ver.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                import dst = buffer(readback, contents: undefined);
                version a = next(dst);
                version b = next(dst);
                output data = b;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                           = ok
                                    && Expect(!rBranch.Succeeded() && HasDiagnostic(rBranch, "ZRL5020"),
                                              "Negative: branching version chain rejected with ZRL5020");

        const CompileResult rDivZero = CompileSnippet(compiler, registry, opts, "div_zero.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024 / 0; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                           = ok
                                    && Expect(!rDivZero.Succeeded() && HasDiagnostic(rDivZero, "ZRL5045"),
                                              "Negative: division by zero in expression rejected with ZRL5045");

        const CompileResult rCull    = CompileSnippet(compiler, registry, opts, "bad_cull.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                allow_culling;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                           = ok
                                    && Expect(!rCull.Succeeded() && HasDiagnostic(rCull, "ZRL5028"),
                                              "Negative: allow_culling on feature writing imported resource rejected with ZRL5028");
    }

    // 13. Compute-only contract rejects unregistered raster programs in Spec/04 (ZRL5010) and M6 history (ZRL5003)
    {
        const CompileResult rSpec04 =
            compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/Spec/04_two_pass_effect.zrl", registry, {}, opts);
        ok                        = ok
                                 && Expect(!rSpec04.Succeeded() && HasDiagnostic(rSpec04, "ZRL5010"),
                                           "Negative: Spec/04 TwoPassDemo rejects unregistered raster programs under compute-only profile");

        const CompileResult rHist = CompileSnippet(compiler, registry, opts, "m6_history.zrl", R"(
            feature HistFeat {
                input target: image;
                output color: texture;
                import dst = texture(target, contents: undefined);
                history h: texture { format: R8G8B8A8UNORM; extent: (16, 16); usage: [Storage, Sampled]; };
                version dstW = next(dst);
                output color = dstW;
            }
            pipeline P { input target: image; step S: HistFeat { target = target; } result S.color; }
        )");
        ok                        = ok
                                 && Expect(!rHist.Succeeded() && HasDiagnostic(rHist, "ZRL5064"),
                                           "Negative: M6 history resource without explicit write to h.next rejected with ZRL5064");
    }

    // 14. Value binding layout byte size mismatch (e.g. 32-byte uniform block vs 4-byte scalar, ZRL5034)
    {
        CompileOptions badLayoutOpts = opts;
        for (ProgramContract& prog : badLayoutOpts.host.programs)
        {
            if (prog.name == "WritePatternGuarded")
            {
                for (ProgramBindingContract& b : prog.bindings)
                {
                    if (b.name == "Params")
                    {
                        b.valueByteSize = 32u;
                    }
                }
            }
        }
        const CompileResult r = CompileSnippet(compiler, registry, badLayoutOpts, "bad_value_layout.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePatternGuarded";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    bind value("Params") = 256;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                    = ok
                             && Expect(!r.Succeeded() && HasDiagnostic(r, "ZRL5034"),
                                       "Negative: scalar value binding disagrees with 32-byte uniform block layout (ZRL5034)");
    }

    // 15. Dimensionality enforcement: 1D non-unit Y/Z dispatch and 2D non-unit Z dispatch (ZRL5035)
    {
        const CompileResult r1dY = CompileSnippet(compiler, registry, opts, "dim_1d_y.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(2, 2, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                       = ok
                                && Expect(!r1dY.Succeeded() && HasDiagnostic(r1dY, "ZRL5035"),
                                          "Negative: 1D WritePattern dispatch(2, 2, 1) rejected with ZRL5035");

        const CompileResult r1dZ = CompileSnippet(compiler, registry, opts, "dim_1d_z.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(2, 1, 2) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                       = ok
                                && Expect(!r1dZ.Succeeded() && HasDiagnostic(r1dZ, "ZRL5035"),
                                          "Negative: 1D WritePattern dispatch(2, 1, 2) rejected with ZRL5035");

        const CompileResult r2dZ = CompileSnippet(compiler, registry, opts, "dim_2d_z.zrl", R"(
            feature Bad {
                input target: image;
                output outTex: texture;
                import dst = texture(target, contents: undefined);
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (16, 16); usage: [Storage, TransferSrc]; };
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Fill: compute {
                    program: "FillImageGuarded";
                    bind storage_image("OutImage") = tmpW full_write;
                    bind value("BiasParams")       = 1;
                    dispatch(2, 2, 2) workgroup(8, 8, 1);
                }
                pass Copy: transfer { copy_texture(tmpW -> dstW); }
                output outTex = dstW;
            }
            pipeline P { input target: image; step S: Bad { target = target; } result S.outTex; }
        )");
        ok                       = ok
                                && Expect(!r2dZ.Succeeded() && HasDiagnostic(r2dZ, "ZRL5035"),
                                          "Negative: 2D FillImageGuarded dispatch(2, 2, 2) rejected with ZRL5035");
    }

    // 16. Guarded Params constraints: uncovered count=1 (ZRL5037), overrun count=257 (ZRL5036), float/bool kind (ZRL5034),
    //     and input storage buffer overrun (ZRL5036)
    {
        const CompileResult rUncovered = CompileSnippet(compiler, registry, opts, "params_uncovered.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePatternGuarded";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    bind value("Params")           = 1;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                             = ok
                                      && Expect(!rUncovered.Succeeded() && HasDiagnostic(rUncovered, "ZRL5037"),
                                                "Negative: WritePatternGuarded Params=1 with full_write on 1024B rejected (ZRL5037)");

        const CompileResult rOverrun   = CompileSnippet(compiler, registry, opts, "params_overrun.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePatternGuarded";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    bind value("Params")           = 257;
                    dispatch(5, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                             = ok
                                      && Expect(!rOverrun.Succeeded() && HasDiagnostic(rOverrun, "ZRL5036"),
                                                "Negative: WritePatternGuarded Params=257 overrun on 1024B rejected (ZRL5036)");

        const CompileResult rFloat     = CompileSnippet(compiler, registry, opts, "params_float.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePatternGuarded";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    bind value("Params")           = 1.0;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                             = ok
                                      && Expect(!rFloat.Succeeded() && HasDiagnostic(rFloat, "ZRL5034"),
                                                "Negative: WritePatternGuarded Params=1.0 float rejected with ZRL5034");

        const CompileResult rBool      = CompileSnippet(compiler, registry, opts, "params_bool.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePatternGuarded";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    bind value("Params")           = true;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                             = ok
                                      && Expect(!rBool.Succeeded() && HasDiagnostic(rBool, "ZRL5034"),
                                                "Negative: WritePatternGuarded Params=true bool rejected with ZRL5034");

        const CompileResult rInOverrun = CompileSnippet(compiler, registry, opts, "input_buf_overrun.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient smallIn: buffer { size: 512; usage: [StorageBuffer]; };
                transient bigOut: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version inW = next(smallIn);
                version outW = next(bigOut);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePatternGuarded";
                    bind storage_buffer("Pattern") = inW full_write;
                    bind value("Params")           = 128;
                    dispatch(2, 1, 1) workgroup(64, 1, 1);
                }
                pass Shift: compute {
                    program: "AddOffsetGuarded";
                    bind storage_buffer("InputPattern")  = inW;
                    bind storage_buffer("OutputPattern") = outW full_write;
                    bind value("Params")                 = 256;
                    bind value("OffsetParams")           = 5;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(outW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                             = ok
                                      && Expect(!rInOverrun.Succeeded() && HasDiagnostic(rInOverrun, "ZRL5036"),
                                                "Negative: AddOffsetGuarded input buffer smaller than Params*4 rejected (ZRL5036)");
    }

    // 17. Incompatible storage image format and invalid binding access contract (ZRL5034)
    {
        const CompileResult rBadFmt  = CompileSnippet(compiler, registry, opts, "bad_storage_fmt.zrl", R"(
            feature Bad {
                input target: image;
                output outTex: texture;
                import dst = texture(target, contents: undefined);
                transient tmp: texture { format: R16G16B16A16SFloat; extent: (16, 16); usage: [Storage, TransferSrc]; };
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Fill: compute {
                    program: "FillImageGuarded";
                    bind storage_image("OutImage") = tmpW full_write;
                    bind value("BiasParams")       = 1;
                    dispatch(2, 2, 1) workgroup(8, 8, 1);
                }
                pass Copy: transfer { copy_texture(tmpW -> dstW); }
                output outTex = dstW;
            }
            pipeline P { input target: image; step S: Bad { target = target; } result S.outTex; }
        )");
        ok                           = ok
                                    && Expect(!rBadFmt.Succeeded() && HasDiagnostic(rBadFmt, "ZRL5034"),
                                              "Negative: incompatible storage image format (R16G16B16A16SFloat vs R8G8B8A8UNorm) rejected (ZRL5034)");

        CompileOptions badAccessOpts = opts;
        for (ProgramContract& prog : badAccessOpts.host.programs)
        {
            if (prog.name == "WritePattern")
            {
                for (ProgramBindingContract& b : prog.bindings)
                {
                    if (b.name == "Pattern")
                    {
                        b.readable = false;
                        b.writable = false;
                    }
                }
            }
        }
        const CompileResult rBadAccess = CompileSnippet(compiler, registry, badAccessOpts, "bad_access.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = tmpW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                             = ok
                                      && Expect(!rBadAccess.Succeeded() && HasDiagnostic(rBadAccess, "ZRL5034"),
                                                "Negative: invalid non-readable/non-writable storage binding rejected (ZRL5034)");
    }

    // 18. Deep flat binary expression chain regression (thousands of "+ 0" bounded before recursive descent, ZRL0008)
    {
        std::string deepExpr = "256";
        for (uint32_t i = 0u; i < 4000u; ++i)
        {
            deepExpr += " + 0";
        }
        const std::string deepSrc =
            "feature DeepExpr {\n"
            "    input readback: ReadbackBuffer;\n"
            "    output data: buffer;\n"
            "    transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };\n"
            "    import dst = buffer(readback, contents: undefined);\n"
            "    version tmpW = next(tmp);\n"
            "    version dstW = next(dst);\n"
            "    pass Gen: compute {\n"
            "        program: \"WritePatternGuarded\";\n"
            "        bind storage_buffer(\"Pattern\") = tmpW full_write;\n"
            "        bind value(\"Params\") = "
            + deepExpr
            + ";\n"
              "        dispatch(4, 1, 1) workgroup(64, 1, 1);\n"
              "    }\n"
              "    pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }\n"
              "    output data = dstW;\n"
              "}\n"
              "pipeline P { input readback: ReadbackBuffer; step S: DeepExpr { readback = readback; } result S.data; }\n";

        const CompileResult synRes = compiler.CheckSyntaxOnly({"deep_chain.zrl", deepSrc}, opts);
        const CompileResult cmpRes = compiler.Compile({"deep_chain.zrl", deepSrc}, registry, {}, opts);
        ok                         = ok
                                  && Expect(!synRes.Succeeded() && HasDiagnostic(synRes, "ZRL0008"),
                                            "Negative: 4000-term '+ 0' flat chain rejected cleanly by CheckSyntaxOnly with ZRL0008")
                                  && Expect(!cmpRes.Succeeded() && HasDiagnostic(cmpRes, "ZRL0008"),
                                            "Negative: 4000-term '+ 0' flat chain rejected cleanly by Compile with ZRL0008");
    }

    // 19. Multidimensional storage-buffer bounds & full_write rejection + unsupported v1 transient texture formats
    {
        CompileOptions mdOpts = opts;

        ProgramContract mdUnguarded;
        mdUnguarded.name           = "MultiDimUnguardedBuf";
        mdUnguarded.stages         = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
        mdUnguarded.workgroupSize  = {8u, 8u, 1u};
        mdUnguarded.dispatchDomain = DispatchDomain::e2D;
        mdUnguarded.boundsChecked  = false;
        {
            ProgramBindingContract b;
            b.name            = "OutBuf";
            b.kind            = ProgramBindingKind::eStorageBuffer;
            b.readable        = false;
            b.writable        = true;
            b.elementByteSize = 4u;
            mdUnguarded.bindings.push_back(std::move(b));
        }
        mdOpts.host.programs.push_back(std::move(mdUnguarded));

        ProgramContract mdGuarded;
        mdGuarded.name           = "MultiDimGuardedBuf";
        mdGuarded.stages         = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
        mdGuarded.workgroupSize  = {8u, 8u, 1u};
        mdGuarded.dispatchDomain = DispatchDomain::e2D;
        mdGuarded.boundsChecked  = true;
        {
            ProgramBindingContract b;
            b.name            = "OutBuf";
            b.kind            = ProgramBindingKind::eStorageBuffer;
            b.readable        = false;
            b.writable        = true;
            b.elementByteSize = 4u;
            mdGuarded.bindings.push_back(std::move(b));
        }
        mdOpts.host.programs.push_back(std::move(mdGuarded));

        ProgramContract mdGuardedRead;
        mdGuardedRead.name           = "MultiDimGuardedReadBuf";
        mdGuardedRead.stages         = RHIFlags<RHIShaderStageFlagBits>(RHIShaderStageFlagBits::eCompute);
        mdGuardedRead.workgroupSize  = {8u, 8u, 1u};
        mdGuardedRead.dispatchDomain = DispatchDomain::e2D;
        mdGuardedRead.boundsChecked  = true;
        {
            ProgramBindingContract b1;
            b1.name            = "InBuf";
            b1.kind            = ProgramBindingKind::eStorageBuffer;
            b1.readable        = true;
            b1.writable        = false;
            b1.elementByteSize = 4u;
            mdGuardedRead.bindings.push_back(std::move(b1));

            ProgramBindingContract b2;
            b2.name               = "OutImage";
            b2.kind               = ProgramBindingKind::eStorageImage;
            b2.readable           = false;
            b2.writable           = true;
            b2.storageImageFormat = DataFormat::eR8G8B8A8UNORM;
            mdGuardedRead.bindings.push_back(std::move(b2));
        }
        mdOpts.host.programs.push_back(std::move(mdGuardedRead));

        const CompileResult rMdUnguarded = CompileSnippet(compiler, registry, mdOpts, "md_unguarded_buf.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "MultiDimUnguardedBuf";
                    bind storage_buffer("OutBuf") = tmpW full_write;
                    dispatch(2, 2, 1) workgroup(8, 8, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                               = ok
                                        && Expect(!rMdUnguarded.Succeeded() && HasDiagnostic(rMdUnguarded, "ZRL5036"),
                                                  "Negative: unguarded 2D storage-buffer compute shader rejected (ZRL5036)");

        const CompileResult rMdFullWrite = CompileSnippet(compiler, registry, mdOpts, "md_fullwrite_buf.zrl", R"(
            feature Bad {
                input readback: ReadbackBuffer;
                output data: buffer;
                transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                import dst = buffer(readback, contents: undefined);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "MultiDimGuardedBuf";
                    bind storage_buffer("OutBuf") = tmpW full_write;
                    dispatch(2, 2, 1) workgroup(8, 8, 1);
                }
                pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                output data = dstW;
            }
            pipeline P { input readback: ReadbackBuffer; step S: Bad { readback = readback; } result S.data; }
        )");
        ok                               = ok
                                        && Expect(!rMdFullWrite.Succeeded() && HasDiagnostic(rMdFullWrite, "ZRL5037"),
                                                  "Negative: guarded 2D storage-buffer full_write rejected without 1D coverage proof (ZRL5037)");

        const CompileResult rMdValidRead = CompileSnippet(compiler, registry, mdOpts, "md_valid_read_buf.zrl", R"(
            feature ValidMdRead {
                input target: image;
                output outTex: texture;
                transient buf: buffer { size: 1024; usage: [StorageBuffer]; };
                import dst = texture(target, contents: undefined);
                transient tmp: texture { format: R8G8B8A8UNORM; extent: (16, 16); usage: [Storage, TransferSrc]; };
                version bufW = next(buf);
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Gen: compute {
                    program: "WritePattern";
                    bind storage_buffer("Pattern") = bufW full_write;
                    dispatch(4, 1, 1) workgroup(64, 1, 1);
                }
                pass Fill: compute {
                    program: "MultiDimGuardedReadBuf";
                    bind storage_buffer("InBuf")   = bufW;
                    bind storage_image("OutImage") = tmpW full_write;
                    dispatch(2, 2, 1) workgroup(8, 8, 1);
                }
                pass Copy: transfer { copy_texture(tmpW -> dstW); }
                output outTex = dstW;
            }
            pipeline P { input target: image; step S: ValidMdRead { target = target; } result S.outTex; }
        )");
        ok                               = ok
                                        && Expect(rMdValidRead.Succeeded(),
                                                  "Positive: guarded 2D shader reading defined storage buffer (non-full_write) succeeds");

        const CompileResult rDepthTex    = CompileSnippet(compiler, registry, opts, "transient_depth_tex.zrl", R"(
            feature Bad {
                input target: image;
                output outTex: texture;
                import dst = texture(target, contents: undefined);
                transient tmp: texture { format: D32SFloat; extent: (16, 16); usage: [Storage, TransferSrc]; };
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Copy: transfer { copy_texture(tmpW -> dstW); }
                output outTex = dstW;
            }
            pipeline P { input target: image; step S: Bad { target = target; } result S.outTex; }
        )");
        const CompileResult rBcTex       = CompileSnippet(compiler, registry, opts, "transient_bc_tex.zrl", R"(
            feature Bad {
                input target: image;
                output outTex: texture;
                import dst = texture(target, contents: undefined);
                transient tmp: texture { format: BC7UNORMBlock; extent: (16, 16); usage: [TransferSrc]; };
                version tmpW = next(tmp);
                version dstW = next(dst);
                pass Copy: transfer { copy_texture(tmpW -> dstW); }
                output outTex = dstW;
            }
            pipeline P { input target: image; step S: Bad { target = target; } result S.outTex; }
        )");
        ok                               = ok
                                        && Expect(!rDepthTex.Succeeded() && HasDiagnostic(rDepthTex, "ZRL5014"),
                                                  "Negative: depth transient texture rejected in v1 (ZRL5014)")
                                        && Expect(!rBcTex.Succeeded() && HasDiagnostic(rBcTex, "ZRL5014"),
                                                  "Negative: compressed transient texture rejected in v1 (ZRL5014)");
    }

    return ok;
}

bool TestBinaryExportRejectionAndCliComputeProfile()
{
    RenderFeatureRegistry registry;
    const CompileOptions  opts = MakeComputeCompileOptions(registry, false);
    Compiler              compiler;

    const std::string   crPath = ZRL_SOURCE_DIR "/Examples/ComputeHost/ComputeReadback.zrl";
    const CompileResult cr     = compiler.CompileFile(crPath, registry, {}, opts);
    bool                ok     = Expect(cr.Succeeded(), "Compiled ComputeReadback.zrl for export rejection test");

    // Verify authored non-temporal feature leaves historyKey empty while still being detected as authored for export rejection
    const RenderFeatureType* authoredType = cr.candidate.registry.Find("PatternReadback");
    ok                                    = ok
                                         && Expect(authoredType != nullptr && authoredType->historyKey.IsNone(),
                                                   "Authored non-temporal feature defaults to empty historyKey");

    const std::string tmpDir              = std::string(ZRL_TEST_TMP_DIR) + "/m4_unit";
    std::error_code   ec;
    std::filesystem::create_directories(tmpDir, ec);
    const std::string outBin = tmpDir + "/should_not_exist.zenpipeline";
    std::filesystem::remove(outBin, ec);

    // Direct C++ API rejection
    Diagnostic saveErr;
    const bool saved = SavePipelineAtomic(cr.candidate, outBin, saveErr);
    ok               = ok
                    && Expect(!saved && saveErr.id == "ZRL7008",
                              "SavePipelineAtomic rejects pipeline with authored pass features with ZRL7008")
                    && Expect(!std::filesystem::exists(outBin), "Rejected SavePipelineAtomic does not create output file");

    // Synthetic SPIR-V OpExecutionMode LocalSize extraction test
    const uint32_t spirvWords[] = {
        0x07230203u, 0x00010300u, 0u, 10u, 0u, (6u << 16u) | 16u, 1u, 17u, 64u, 2u, 1u,
    };
    std::array<uint32_t, 3> localSize{0u, 0u, 0u};
    const bool              parsedSpirv = ExtractComputeWorkgroupSizeFromSpirv(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(spirvWords), sizeof(spirvWords)), localSize);
    ok = ok
      && Expect(parsedSpirv && localSize[0] == 64u && localSize[1] == 2u && localSize[2] == 1u,
                "ExtractComputeWorkgroupSizeFromSpirv extracts LocalSize(64, 2, 1)");

#if defined(_WIN32) && defined(ZRL_CLI_PATH)
    const std::string cli(ZRL_CLI_PATH);
    int               code = -1;
    std::string       output;

    ok = ok
      && Expect(RunProcessCapture("\"" + cli + "\" check --profile compute \"" + crPath + "\"", code, output) && code == 0
                    && output.find("full check passed") != std::string::npos
                    && output.find("1 authored features") != std::string::npos,
                "CLI: zrlc check --profile compute succeeds on ComputeReadback.zrl");

    // CLI check must reject WritePattern dispatch(2, 2, 1) via compute profile constraints
    const std::string badDimPath = tmpDir + "/bad_dim_cli.zrl";
    {
        std::ofstream out(badDimPath, std::ios::binary | std::ios::trunc);
        out << "feature BadDim {\n"
            << "    input readback: ReadbackBuffer;\n"
            << "    output data: buffer;\n"
            << "    transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };\n"
            << "    import dst = buffer(readback, contents: undefined);\n"
            << "    version tmpW = next(tmp);\n"
            << "    version dstW = next(dst);\n"
            << "    pass Gen: compute {\n"
            << "        program: \"WritePattern\";\n"
            << "        bind storage_buffer(\"Pattern\") = tmpW full_write;\n"
            << "        dispatch(2, 2, 1) workgroup(64, 1, 1);\n"
            << "    }\n"
            << "    pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }\n"
            << "    output data = dstW;\n"
            << "}\n"
            << "pipeline P { input readback: ReadbackBuffer; step S: BadDim { readback = readback; } result S.data; }\n";
    }
    ok = ok
      && Expect(RunProcessCapture("\"" + cli + "\" check --profile compute \"" + badDimPath + "\"", code, output) && code == 1
                    && output.find("ZRL5035") != std::string::npos,
                "CLI: zrlc check --profile compute rejects WritePattern dispatch(2, 2, 1) with ZRL5035");
    std::filesystem::remove(badDimPath, ec);

    ok = ok
      && Expect(RunProcessCapture("\"" + cli + "\" inspect --profile compute \"" + crPath + "\"", code, output) && code == 0
                    && output.find("Required programs (1):") != std::string::npos
                    && output.find("WritePattern") != std::string::npos
                    && output.find("Authored features (1):") != std::string::npos
                    && output.find("PatternReadback") != std::string::npos,
                "CLI: zrlc inspect --profile compute reports required programs and authored features");

    ok = ok
      && Expect(
             RunProcessCapture("\"" + cli + "\" build --profile compute \"" + crPath + "\" -o \"" + outBin + "\"", code, output)
                 && code == 1 && output.find("ZRL7008") != std::string::npos && !std::filesystem::exists(outBin),
             "CLI: zrlc build --profile compute rejects binary export for authored graph with ZRL7008");
#endif

    return ok;
}
} // namespace

int main()
{
    const bool passed = TestPositiveComputeReadbackAndGuarded() && TestFeatureLibraryCallableFromNativeGraph()
                     && TestTextureComputeAndCopyAndValidPartialCopy() && TestAllM4NegativeCases()
                     && TestBinaryExportRejectionAndCliComputeProfile();
    std::puts(passed ? "Authored compute/transfer unit tests passed" : "Authored compute/transfer unit tests FAILED");
    return passed ? 0 : 1;
}
