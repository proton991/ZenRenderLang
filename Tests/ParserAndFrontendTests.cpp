#include <ZenRenderLang/Compiler.h>
#include <cstdio>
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
bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
}

bool HasDiagnostic(const zen::zrl::CompileResult& result, std::string_view id)
{
    bool found = false;
    for (const zen::zrl::Diagnostic& diag : result.diagnostics)
    {
        if (diag.id == id)
        {
            found = true;
            break;
        }
    }
    return found;
}

const zen::zrl::Diagnostic* FindDiagnostic(const zen::zrl::CompileResult& result, std::string_view id)
{
    const zen::zrl::Diagnostic* found = nullptr;
    for (const zen::zrl::Diagnostic& diag : result.diagnostics)
    {
        if (diag.id == id)
        {
            found = &diag;
            break;
        }
    }
    return found;
}

std::filesystem::path Utf8Path(std::string_view utf8)
{
    const std::u8string_view u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
    return std::filesystem::path(u8);
}

bool WriteTextFile(const std::filesystem::path& path, std::string_view content)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    bool          ok = !ec;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (ok && out.is_open())
    {
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        ok = out.good();
    }
    else
    {
        ok = false;
    }
    return ok;
}

#if defined(_WIN32) && defined(ZRL_CLI_PATH)
bool RunCliProcess(const std::string& argsUtf8, unsigned long& outExitCode, std::string& outOutput)
{
    bool launched = false;
    outExitCode   = 255u;
    outOutput.clear();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe   = nullptr;
    HANDLE writePipe  = nullptr;
    if (CreatePipe(&readPipe, &writePipe, &sa, 0u))
    {
        SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0u);
        const std::string cmdUtf8 = std::string("\"") + ZRL_CLI_PATH + "\" " + argsUtf8;
        const int         wlen    = MultiByteToWideChar(CP_UTF8, 0, cmdUtf8.c_str(), -1, nullptr, 0);
        std::wstring      cmdWide(static_cast<size_t>(wlen > 0 ? wlen : 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, cmdUtf8.c_str(), -1, cmdWide.data(), wlen);

        STARTUPINFOW si{};
        si.cb         = sizeof(STARTUPINFOW);
        si.dwFlags    = STARTF_USESTDHANDLES;
        si.hStdOutput = writePipe;
        si.hStdError  = writePipe;
        si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmdWide.data(), nullptr, nullptr, TRUE, 0u, nullptr, nullptr, &si, &pi))
        {
            CloseHandle(writePipe);
            writePipe = nullptr;

            char  buf[512];
            DWORD readBytes = 0u;
            while (ReadFile(readPipe, buf, sizeof(buf), &readBytes, nullptr) && readBytes > 0u)
            {
                outOutput.append(buf, static_cast<size_t>(readBytes));
            }

            WaitForSingleObject(pi.hProcess, 10000u);
            GetExitCodeProcess(pi.hProcess, &outExitCode);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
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

bool TestSpecExamples()
{
    zen::zrl::Compiler compiler;
    const std::string  specDir        = ZRL_SOURCE_DIR "/Examples/Spec";

    const zen::zrl::CompileResult ex1 = compiler.CheckSyntaxOnlyFile(specDir + "/01_gate_with_bypass.zrl");
    const zen::zrl::CompileResult ex2 = compiler.CheckSyntaxOnlyFile(specDir + "/02_reused_subgraph.zrl");
    const zen::zrl::CompileResult ex3 = compiler.CheckSyntaxOnlyFile(specDir + "/03_typed_gi_bundle.zrl");
    const zen::zrl::CompileResult ex4 = compiler.CheckSyntaxOnlyFile(specDir + "/04_two_pass_effect.zrl");

    bool ok = Expect(ex1.Succeeded() && ex1.syntaxOnly && ex1.diagnostics.empty(), "Spec example 01 passes syntax-only check")
           && Expect(ex2.Succeeded() && ex2.syntaxOnly && ex2.diagnostics.empty(), "Spec example 02 passes syntax-only check")
           && Expect(ex3.Succeeded() && ex3.syntaxOnly && ex3.diagnostics.empty(), "Spec example 03 library passes check")
           && Expect(!ex4.Succeeded() && HasDiagnostic(ex4, "ZRL5001"),
                     "Spec example 04 pass bodies are explicitly rejected in M1 with ZRL5001");

    if (ok)
    {
        uint32_t passBodyErrors = 0u;
        for (const zen::zrl::Diagnostic& diag : ex4.diagnostics)
        {
            if (diag.id == "ZRL5001")
            {
                ++passBodyErrors;
            }
        }
        ok = Expect(passBodyErrors == 2u && ex4.diagnostics.size() == 2u,
                    "Spec example 04 emits exactly 2 ZRL5001 diagnostics and recovers cleanly for TwoPassDemo");
    }

    return ok;
}

bool TestCommentsCrlfUtf8AndBomCoordinates()
{
    zen::zrl::Compiler compiler;

    // Leading UTF-8 BOM + CRLF + UTF-8 comments + UTF-8 string + intentional error at known line/column
    std::string src;
    src.append("\xEF\xBB\xBF");              // byte 0..2 (BOM skipped; col 1 starts at byte 3)
    src.append("// 中文注释 line 1\r\n");    // line 1
    src.append("/* block\r\n");              // line 2
    src.append("   日本語 comment */\r\n");  // line 3
    src.append("pipeline Main\r\n");         // line 4
    src.append("{\r\n");                     // line 5
    src.append("    input flag: bool;\r\n"); // line 6
    src.append("    /* 中 */ @\r\n");        // line 7: 4 spaces + "/* " (3) + "中" (3 UTF-8 bytes) + " */ " (4) => col 15
    src.append("}\r\n");

    zen::zrl::SourceInput input;
    input.path                         = "coords_crlf.zrl";
    input.text                         = src;

    const zen::zrl::CompileResult res  = compiler.CheckSyntaxOnly(input);
    const zen::zrl::Diagnostic*   diag = FindDiagnostic(res, "ZRL1006");
    bool ok = Expect(!res.Succeeded() && diag != nullptr, "Unexpected character '@' diagnosed with ZRL1006")
           && Expect(diag != nullptr && diag->location.line == 7u && diag->location.column == 15u,
                     "UTF-8 byte column and CRLF line coordinate are exact (line 7, col 15)");

    // Mid-file BOM rejected
    zen::zrl::SourceInput midBom;
    midBom.path                             = "mid_bom.zrl";
    midBom.text                             = "pipeline A {\n \xEF\xBB\xBF }\n";
    const zen::zrl::CompileResult midBomRes = compiler.CheckSyntaxOnly(midBom);
    const zen::zrl::Diagnostic*   bomDiag   = FindDiagnostic(midBomRes, "ZRL1001");
    ok                                      = ok
                                           && Expect(!midBomRes.Succeeded() && bomDiag != nullptr && bomDiag->location.line == 2u && bomDiag->location.column == 2u,
                                                     "Mid-file UTF-8 BOM fails with ZRL1001 at line 2 col 2");

    // Invalid UTF-8 sequences (overlong, surrogate, lone continuation)
    zen::zrl::SourceInput badUtf8;
    badUtf8.path                             = "bad_utf8.zrl";
    badUtf8.text                             = std::string("// \xC0\xAF \xED\xA0\x80 \x80\npipeline A {}\n");
    const zen::zrl::CompileResult badUtf8Res = compiler.CheckSyntaxOnly(badUtf8);
    ok                                       = ok
                                            && Expect(!badUtf8Res.Succeeded() && HasDiagnostic(badUtf8Res, "ZRL1002"),
                                                      "Invalid UTF-8 sequences inside comments fail with ZRL1002");

    // Embedded NUL byte
    zen::zrl::SourceInput nulSrc;
    nulSrc.path                          = "nul.zrl";
    nulSrc.text                          = std::string("pipeline A {") + std::string(1u, '\0') + "}";
    const zen::zrl::CompileResult nulRes = compiler.CheckSyntaxOnly(nulSrc);
    ok = ok && Expect(!nulRes.Succeeded() && HasDiagnostic(nulRes, "ZRL1003"), "Embedded NUL byte fails with ZRL1003");

    // Bare CR rejected
    zen::zrl::SourceInput crSrc;
    crSrc.path                          = "bare_cr.zrl";
    crSrc.text                          = "pipeline A {\r}\n";
    const zen::zrl::CompileResult crRes = compiler.CheckSyntaxOnly(crSrc);
    ok = ok && Expect(!crRes.Succeeded() && HasDiagnostic(crRes, "ZRL1004"), "Bare CR fails with ZRL1004");

    // Unterminated block comment
    zen::zrl::SourceInput commentSrc;
    commentSrc.path                           = "unterminated_comment.zrl";
    commentSrc.text                           = "pipeline A {}\n/* never closed\n";
    const zen::zrl::CompileResult commentRes  = compiler.CheckSyntaxOnly(commentSrc);
    const zen::zrl::Diagnostic*   commentDiag = FindDiagnostic(commentRes, "ZRL1005");
    ok                                        = ok
                                             && Expect(!commentRes.Succeeded() && commentDiag != nullptr && commentDiag->location.line == 2u
                                                           && commentDiag->location.column == 1u,
                                                       "Unterminated block comment fails with ZRL1005 at opening span");

    return ok;
}

bool TestLiteralsAndSettings()
{
    zen::zrl::Compiler    compiler;
    zen::zrl::SourceInput validInput;
    validInput.path                        = "valid_settings.zrl";
    validInput.text                        = R"(
feature Params
{
    input  src: texture;
    output dst: texture;
    setting flag:   bool   = true;
    setting count:  uint32 = 0x10 range 1..64;
    setting bias:   float  = -0.5 range -2.0..2.0;
    setting label:  name   = "hello\t\"world\"\n";
    result dst = src;
}
)";
    const zen::zrl::CompileResult validRes = compiler.CheckSyntaxOnly(validInput);
    bool ok = Expect(validRes.Succeeded() && validRes.diagnostics.empty(),
                     "Valid bool/hex uint32/negative float/compact range/escaped string settings pass");

    zen::zrl::SourceInput badLiterals;
    badLiterals.path                     = "bad_literals.zrl";
    badLiterals.text                     = R"(
feature Bad
{
    input  src: texture;
    output dst: texture;
    setting a: uint32 = 4294967296;
    setting b: uint32 = 0x100000000;
    setting c: uint32 = 0x12G;
    setting d: float  = 1e39;
    setting e: float  = 1e-50;
    setting f: float  = 1.0f;
    setting g: name   = "bad\xescape";
    setting h: uint32 = -1;
    setting i: uint32 = 10 range 1..5;
    setting j: float  = 1.0 range 5.0..1.0;
    setting k: bool   = true range 0..1;
    result dst = src;
}
)";
    const zen::zrl::CompileResult badRes = compiler.CheckSyntaxOnly(badLiterals);
    ok = ok && Expect(!badRes.Succeeded(), "Malformed literals and invalid setting ranges fail")
      && Expect(HasDiagnostic(badRes, "ZRL1009"), "uint32 decimal/hex overflow emits ZRL1009")
      && Expect(HasDiagnostic(badRes, "ZRL1007"), "Malformed hex literal emits ZRL1007")
      && Expect(HasDiagnostic(badRes, "ZRL1010"), "Float overflow/underflow emits ZRL1010")
      && Expect(HasDiagnostic(badRes, "ZRL1008"), "Malformed float suffix emits ZRL1008")
      && Expect(HasDiagnostic(badRes, "ZRL1011"), "Invalid string escape emits ZRL1011")
      && Expect(HasDiagnostic(badRes, "ZRL4002"), "Negative uint32 emits ZRL4002")
      && Expect(HasDiagnostic(badRes, "ZRL4005"), "Default out of range emits ZRL4005")
      && Expect(HasDiagnostic(badRes, "ZRL4004"), "Inverted range emits ZRL4004")
      && Expect(HasDiagnostic(badRes, "ZRL4003"), "Range on bool emits ZRL4003");
    return ok;
}

bool TestMemoryImportsAliasesCyclesAndTraversal()
{
    zen::zrl::Compiler compiler;

    // 1. Valid multi-file memory graph with Windows UTF-8 paths, diamond import, and alias qualification.
    zen::zrl::MemorySourceResolver mem;
    mem.AddFile("C:\\工作区\\proj\\common\\base.zrl", R"(
feature BaseStage
{
    input  img: image;
    output out: texture;
    step Load: TextureInput { image = img; }
    result out = Load.color;
}
)");
    mem.AddFile("C:/工作区/proj/left.zrl", R"(
import "common/base.zrl";
feature LeftStage
{
    input  img: image;
    output out: texture;
    step B: BaseStage { img = img; }
    result out = B.out;
}
)");
    mem.AddFile("C:/工作区/proj/right.zrl", R"(
import "common/base.zrl" as Common;
feature RightStage
{
    input  img: image;
    output out: texture;
    step B: Common::BaseStage { img = img; }
    result out = B.out;
}
)");

    zen::zrl::SourceInput root;
    root.path = "c:\\工作区\\proj\\main.zrl";
    root.text = R"(
import "left.zrl";
import "right.zrl" as R;
pipeline Diamond
{
    input src: image;
    step L: LeftStage { img = src; }
    step G: R::RightStage { img = src; }
    result G.out;
}
)";
    zen::zrl::CompileOptions opts;
    opts.resolver                            = &mem;
    const zen::zrl::CompileResult diamondRes = compiler.CheckSyntaxOnly(root, opts);
    bool                          ok =
        Expect(diamondRes.Succeeded() && diamondRes.diagnostics.empty(),
               "Memory resolver handles Windows UTF-8 paths, aliases, and diamond imports")
        && Expect(diamondRes.dependencies.size() == 4u, "Diamond import deduplicates common/base.zrl (4 unique dependencies)");

    // 2. No transitive re-export via alias
    zen::zrl::SourceInput noTransitive;
    noTransitive.path                        = "C:/工作区/proj/no_transitive.zrl";
    noTransitive.text                        = R"(
import "left.zrl" as L;
pipeline Main
{
    input src: image;
    step Bad: L::BaseStage { img = src; }
    result Bad.out;
}
)";
    const zen::zrl::CompileResult noTransRes = compiler.CheckSyntaxOnly(noTransitive, opts);
    ok                                       = ok
                                            && Expect(!noTransRes.Succeeded() && HasDiagnostic(noTransRes, "ZRL3010"),
                                                      "Aliased import does not transitively re-export BaseStage (ZRL3010)");

    // 3. Ambiguous unqualified imports + duplicate alias
    mem.AddFile("C:/ambig/a.zrl", "feature Dup { input x: image; output y: image; result y = x; }");
    mem.AddFile("C:/ambig/b.zrl", "feature Dup { input x: image; output y: image; result y = x; }");
    zen::zrl::SourceInput ambigRoot;
    ambigRoot.path                         = "C:/ambig/main.zrl";
    ambigRoot.text                         = R"(
import "a.zrl";
import "b.zrl";
import "a.zrl" as Alias;
import "b.zrl" as Alias;
pipeline P
{
    input x: image;
    step S: Dup { x = x; }
    result S.y;
}
)";
    const zen::zrl::CompileResult ambigRes = compiler.CheckSyntaxOnly(ambigRoot, opts);
    ok                                     = ok
                                          && Expect(!ambigRes.Succeeded() && HasDiagnostic(ambigRes, "ZRL3008") && HasDiagnostic(ambigRes, "ZRL3003"),
                                                    "Ambiguous unqualified imports emit ZRL3008 and duplicate aliases emit ZRL3003");

    // 4. Import cycle (a -> b -> c -> a)
    mem.AddFile("C:/cycle/a.zrl", "import \"b.zrl\";\nfeature A {}");
    mem.AddFile("C:/cycle/b.zrl", "import \"c.zrl\";\nfeature B {}");
    mem.AddFile("C:/cycle/c.zrl", "import \"a.zrl\";\nfeature C {}");
    const zen::zrl::CompileResult cycleRes  = compiler.CheckSyntaxOnlyFile("C:/cycle/a.zrl", opts);
    const zen::zrl::Diagnostic*   cycleDiag = FindDiagnostic(cycleRes, "ZRL3001");
    ok                                      = ok
                                           && Expect(!cycleRes.Succeeded() && cycleDiag != nullptr && !cycleDiag->notes.empty(),
                                                     "3-file import cycle fails with ZRL3001 and chain notes");

    // 5. Missing file, traversal escape, and invalid import paths (backslash, drive prefix, absolute)
    mem.AddFile("C:/sandbox/secret.zrl", "feature Secret {}");
    zen::zrl::SourceInput badImports;
    badImports.path                         = "C:/sandbox/root/main.zrl";
    badImports.text                         = R"(
import "../secret.zrl";
import "C:/sandbox/secret.zrl";
import "/etc/passwd";
import "sub\\win.zrl";
import "missing.zrl";
pipeline P {}
)";
    const zen::zrl::CompileResult badImpRes = compiler.CheckSyntaxOnly(badImports, opts);
    ok                                      = ok && Expect(!badImpRes.Succeeded(), "Malicious and missing imports fail")
                                           && Expect(HasDiagnostic(badImpRes, "ZRL3006"), "Escaping '..' traversal emits ZRL3006")
                                           && Expect(HasDiagnostic(badImpRes, "ZRL3005"), "Drive/absolute/backslash import emits ZRL3005")
                                           && Expect(HasDiagnostic(badImpRes, "ZRL3007"), "Missing import emits ZRL3007");

    return ok;
}

bool TestDuplicatesNamesGatesRecursionAndRecovery()
{
    zen::zrl::Compiler compiler;

    // Duplicate symbols, non-bool gate, bypass without gate, pipeline texture input, self-connection, expose in pipeline, reserved keyword
    zen::zrl::SourceInput multiErr;
    multiErr.path                     = "multi_errors.zrl";
    multiErr.text                     = R"(
feature Sub
{
    input  a: texture;
    input  a: texture;
    output o: texture;
    output missingOut: texture;
    step S: Native {}
    step S: Native {}
    result o = S.x;
}

pipeline Main
{
    input texIn: texture;
    input count: uint32;
    input img:   image;

    step First: Sub when count
    {
        a = img;
        a = img;
        setting x = expose something;
    }

    step Second: Native
    {
        src = Second.out;
        bypass { out = img; }
    }

    step Third: UnknownAlias::Foo
    {
        pin = MissingInput;
        other = MissingStep.pin;
    }

    result NoSuchStep.color;
}
)";
    const zen::zrl::CompileResult res = compiler.CheckSyntaxOnly(multiErr);
    bool                          ok  = Expect(!res.Succeeded(), "Multi-error source fails")
                                     && Expect(res.diagnostics.size() >= 10u, "Recovery produces multiple useful diagnostics")
                                     && Expect(HasDiagnostic(res, "ZRL3013"), "Duplicate feature input emits ZRL3013")
                                     && Expect(HasDiagnostic(res, "ZRL3014"), "Duplicate step emits ZRL3014")
                                     && Expect(HasDiagnostic(res, "ZRL3019"), "Unbound feature output emits ZRL3019")
                                     && Expect(HasDiagnostic(res, "ZRL4001"), "Pipeline texture input emits ZRL4001")
                                     && Expect(HasDiagnostic(res, "ZRL4006"), "Non-bool gate input emits ZRL4006")
                                     && Expect(HasDiagnostic(res, "ZRL3022"), "Duplicate pin binding emits ZRL3022")
                                     && Expect(HasDiagnostic(res, "ZRL3024"), "expose inside pipeline emits ZRL3024")
                                     && Expect(HasDiagnostic(res, "ZRL3031"), "Gated ZRL feature missing bypass emits ZRL3031")
                                     && Expect(HasDiagnostic(res, "ZRL3028"), "Self-connection emits ZRL3028")
                                     && Expect(HasDiagnostic(res, "ZRL3021"), "Bypass on ungated step emits ZRL3021")
                                     && Expect(HasDiagnostic(res, "ZRL3009"), "Unknown import alias emits ZRL3009")
                                     && Expect(HasDiagnostic(res, "ZRL3026"), "Undeclared boundary input emits ZRL3026")
                                     && Expect(HasDiagnostic(res, "ZRL3027"), "Undeclared step emits ZRL3027")
                                     && Expect(HasDiagnostic(res, "ZRL3015"), "Undeclared result step emits ZRL3015");

    // Forward reference to later step is valid
    zen::zrl::SourceInput forwardRef;
    forwardRef.path                      = "forward_ref.zrl";
    forwardRef.text                      = R"(
pipeline Forward
{
    input img: image;
    step Consumer: Native { src = Producer.out; }
    step Producer: Native { src = img; }
    result Consumer.out;
}
)";
    const zen::zrl::CompileResult fwdRes = compiler.CheckSyntaxOnly(forwardRef);
    ok                                   = ok && Expect(fwdRes.Succeeded(), "Forward reference between steps is valid");

    // Recursive features A -> B -> A
    zen::zrl::SourceInput recInput;
    recInput.path                        = "recursion.zrl";
    recInput.text                        = R"(
feature A
{
    input x: image;
    output y: image;
    step S: B { x = x; }
    result y = S.y;
}
feature B
{
    input x: image;
    output y: image;
    step S: A { x = x; }
    result y = S.y;
}
)";
    const zen::zrl::CompileResult recRes = compiler.CheckSyntaxOnly(recInput);
    ok = ok && Expect(!recRes.Succeeded() && HasDiagnostic(recRes, "ZRL3033"), "Mutual feature recursion fails with ZRL3033");

    // Entry pipeline selection (ambiguous vs explicit vs missing)
    zen::zrl::SourceInput twoPipes;
    twoPipes.path                           = "two_pipes.zrl";
    twoPipes.text                           = "pipeline First {}\npipeline Second {}\n";
    const zen::zrl::CompileResult ambigPipe = compiler.CheckSyntaxOnly(twoPipes);
    zen::zrl::CompileOptions      selectFirst;
    selectFirst.entryPipeline              = "First";
    const zen::zrl::CompileResult chosenOk = compiler.CheckSyntaxOnly(twoPipes, selectFirst);
    zen::zrl::CompileOptions      selectBad;
    selectBad.entryPipeline                 = "Missing";
    const zen::zrl::CompileResult chosenBad = compiler.CheckSyntaxOnly(twoPipes, selectBad);
    ok                                      = ok
                                           && Expect(!ambigPipe.Succeeded() && HasDiagnostic(ambigPipe, "ZRL3012"),
                                                     "Multiple root pipelines without entryPipeline fails with ZRL3012")
                                           && Expect(chosenOk.Succeeded(), "Explicit entryPipeline selects valid pipeline")
                                           && Expect(!chosenBad.Succeeded() && HasDiagnostic(chosenBad, "ZRL3011"), "Unknown entryPipeline fails with ZRL3011");

    return ok;
}

bool TestBoundsMaliciousInputsAndFailClosedTruncation()
{
    zen::zrl::Compiler compiler;
    bool               ok = true;

    // 1. Deeply nested malicious braces (no stack overflow, bounded by maxNestingDepth)
    {
        std::string deep = "feature Deep { pass P: compute ";
        deep.append(2000u, '{');
        deep.append(2000u, '}');
        deep.append(" }");
        zen::zrl::SourceInput         input{"deep_braces.zrl", std::move(deep)};
        const zen::zrl::CompileResult res = compiler.CheckSyntaxOnly(input);
        ok                                = ok
                                         && Expect(!res.Succeeded() && HasDiagnostic(res, "ZRL0008"),
                                                   "Malicious 2000-deep braces hit nesting limit ZRL0008 without stack overflow");
    }

    // 2. Token limit
    {
        zen::zrl::SourceInput    input{"many_tokens.zrl", "pipeline P { input a: bool; input b: bool; input c: bool; }"};
        zen::zrl::CompileOptions opts;
        opts.limits.maxTokensPerFile      = 8u;
        const zen::zrl::CompileResult res = compiler.CheckSyntaxOnly(input, opts);
        ok = ok && Expect(!res.Succeeded() && HasDiagnostic(res, "ZRL0004"), "Token budget emits ZRL0004");
    }

    // 3. Identifier length limit
    {
        std::string              longIdent(128u, 'a');
        zen::zrl::SourceInput    input{"long_ident.zrl", "pipeline " + longIdent + " {}"};
        zen::zrl::CompileOptions opts;
        opts.limits.maxIdentifierBytes    = 32u;
        const zen::zrl::CompileResult res = compiler.CheckSyntaxOnly(input, opts);
        ok = ok && Expect(!res.Succeeded() && HasDiagnostic(res, "ZRL0007"), "Identifier length budget emits ZRL0007");
    }

    // 4. Imported file count & aggregate total bytes limit
    {
        zen::zrl::MemorySourceResolver mem;
        mem.AddFile("a.zrl", "feature A {}");
        mem.AddFile("b.zrl", "feature B {}");
        zen::zrl::SourceInput    root{"root.zrl", "import \"a.zrl\";\nimport \"b.zrl\";\npipeline P {}"};
        zen::zrl::CompileOptions opts;
        opts.resolver                             = &mem;
        opts.limits.maxImportedFiles              = 1u;
        const zen::zrl::CompileResult maxFilesRes = compiler.CheckSyntaxOnly(root, opts);
        ok                                        = ok
                                                 && Expect(!maxFilesRes.Succeeded() && HasDiagnostic(maxFilesRes, "ZRL0005"),
                                                           "Imported file count budget emits ZRL0005");

        opts.limits.maxImportedFiles              = 16u;
        opts.limits.maxTotalBytes                 = root.text.size() + 5u;
        const zen::zrl::CompileResult maxTotalRes = compiler.CheckSyntaxOnly(root, opts);
        ok                                        = ok
                                                 && Expect(!maxTotalRes.Succeeded() && HasDiagnostic(maxTotalRes, "ZRL0003"), "Aggregate byte budget emits ZRL0003");
    }

    // 5. Slot budget
    {
        zen::zrl::SourceInput    input{"slots.zrl", "pipeline P { input a: bool; input b: bool; input c: bool; }"};
        zen::zrl::CompileOptions opts;
        opts.limits.maxSlots              = 2u;
        const zen::zrl::CompileResult res = compiler.CheckSyntaxOnly(input, opts);
        ok = ok && Expect(!res.Succeeded() && HasDiagnostic(res, "ZRL0009"), "Slot budget emits ZRL0009");
    }

    // 6. Subgraph nesting depth and expanded step budgets
    {
        zen::zrl::SourceInput    chain{"chain.zrl", R"(
feature F3 { input x: image; output y: image; step S1: N { x = x; } step S2: N { x = x; } result y = S2.y; }
feature F2 { input x: image; output y: image; step A: F3 { x = x; } step B: F3 { x = x; } result y = B.y; }
feature F1 { input x: image; output y: image; step A: F2 { x = x; } step B: F2 { x = x; } result y = B.y; }
pipeline P { input x: image; step Top: F1 { x = x; } result Top.y; }
)"};
        zen::zrl::CompileOptions depthOpt;
        depthOpt.limits.maxSubgraphDepth       = 2u;
        const zen::zrl::CompileResult depthRes = compiler.CheckSyntaxOnly(chain, depthOpt);
        ok = ok && Expect(!depthRes.Succeeded() && HasDiagnostic(depthRes, "ZRL0011"), "Subgraph depth budget emits ZRL0011");

        zen::zrl::CompileOptions stepOpt;
        stepOpt.limits.maxExpandedSteps       = 4u;
        const zen::zrl::CompileResult stepRes = compiler.CheckSyntaxOnly(chain, stepOpt);
        ok = ok && Expect(!stepRes.Succeeded() && HasDiagnostic(stepRes, "ZRL0012"), "Expanded step budget emits ZRL0012");
    }

    // 7. Diagnostic truncation fail-closed (maxDiagnostics = 3, 1, and 0)
    {
        zen::zrl::SourceInput manyErrors{"trunc.zrl", "pipeline P { @ # $ % ^ & * }"};

        zen::zrl::CompileOptions cap3;
        cap3.limits.maxDiagnostics       = 3u;
        const zen::zrl::CompileResult r3 = compiler.CheckSyntaxOnly(manyErrors, cap3);
        ok                               = ok
                                        && Expect(!r3.Succeeded() && r3.diagnosticsTruncated && r3.diagnostics.size() == 3u
                                                      && r3.diagnostics[2].id == "ZRL0006",
                                                  "Diagnostic truncation at 3 caps size at 3, ends with ZRL0006, and fails closed");

        zen::zrl::CompileOptions cap1;
        cap1.limits.maxDiagnostics       = 1u;
        const zen::zrl::CompileResult r1 = compiler.CheckSyntaxOnly(manyErrors, cap1);
        ok                               = ok
                                        && Expect(!r1.Succeeded() && r1.diagnosticsTruncated && r1.diagnostics.size() == 1u
                                                      && r1.diagnostics[0].id == "ZRL0006",
                                                  "Diagnostic truncation at 1 emits ZRL0006 and fails closed");

        zen::zrl::CompileOptions cap0;
        cap0.limits.maxDiagnostics       = 0u;
        const zen::zrl::CompileResult r0 = compiler.CheckSyntaxOnly(manyErrors, cap0);
        ok                               = ok
                                        && Expect(!r0.Succeeded() && r0.diagnosticsTruncated && r0.diagnostics.empty(),
                                                  "Diagnostic truncation at 0 stores 0 diagnostics and STILL fails closed");

        zen::zrl::SourceInput         clean{"clean.zrl", "pipeline OK {}"};
        const zen::zrl::CompileResult r0Ok = compiler.CheckSyntaxOnly(clean, cap0);
        ok                                 = ok
                                          && Expect(r0Ok.Succeeded() && !r0Ok.diagnosticsTruncated && r0Ok.diagnostics.empty(),
                                                    "Valid input with maxDiagnostics=0 succeeds without truncation");
    }

    return ok;
}

bool TestDiskWindowsUtf8AndRecoveryGate()
{
    zen::zrl::Compiler compiler;

    const std::string           baseUtf8 = std::string(ZRL_TEST_TMP_DIR) + "/utf8_测试_m1";
    const std::filesystem::path baseDir  = Utf8Path(baseUtf8);
    std::error_code             ec;
    std::filesystem::remove_all(baseDir, ec);

    const std::string           rootUtf8 = baseUtf8 + "/主目录/entry.zrl";
    const std::string           libUtf8  = baseUtf8 + "/主目录/子目录/lib_特性.zrl";
    const std::filesystem::path rootPath = Utf8Path(rootUtf8);
    const std::filesystem::path libPath  = Utf8Path(libUtf8);

    const std::string rootSrc            = "import \"子目录/lib_特性.zrl\" as Lib;\n"
                                           "pipeline Entry\n"
                                           "{\n"
                                           "    input img: image;\n"
                                           "    step S: Lib::Stage { img = img; }\n"
                                           "    result S.out;\n"
                                           "}\n";

    // First write malformed imported file with error at exact line 4, column 13
    const std::string brokenLibSrc = "feature Stage\r\n"
                                     "{\r\n"
                                     "    input img: image;\r\n"
                                     "    output  @bad: texture;\r\n"
                                     "}\r\n";

    bool ok                        = Expect(WriteTextFile(rootPath, rootSrc) && WriteTextFile(libPath, brokenLibSrc),
                                            "Created UTF-8 Windows test files inside build temp directory");

    if (ok)
    {
        // Pass Windows backslash path to CheckSyntaxOnlyFile
        std::string winPath = rootUtf8;
        for (char& ch : winPath)
        {
            if (ch == '/')
            {
                ch = '\\';
            }
        }

        const zen::zrl::CompileResult failRes1 = compiler.CheckSyntaxOnlyFile(winPath);
        const zen::zrl::CompileResult failRes2 = compiler.CheckSyntaxOnlyFile(winPath);
        const zen::zrl::Diagnostic*   lexDiag  = FindDiagnostic(failRes1, "ZRL1006");

        ok = Expect(!failRes1.Succeeded() && !failRes2.Succeeded(), "Malformed imported file fails deterministically")
          && Expect(lexDiag != nullptr && lexDiag->location.line == 4u && lexDiag->location.column == 13u,
                    "Malformed imported file reports exact line 4, column 13")
          && Expect(lexDiag != nullptr && lexDiag->location.file.find("lib_特性.zrl") != std::string::npos,
                    "Diagnostic location points to the UTF-8 imported file")
          && Expect(failRes1.diagnostics.size() == failRes2.diagnostics.size(),
                    "Repeated invocation produces deterministic diagnostic count");

        // Fix imported file and verify clean recovery on next invocation
        const std::string fixedLibSrc       = "feature Stage\r\n"
                                              "{\r\n"
                                              "    input  img: image;\r\n"
                                              "    output out: texture;\r\n"
                                              "    step Load: TextureInput { image = img; }\r\n"
                                              "    result out = Load.color;\r\n"
                                              "}\r\n";
        ok                                  = ok && Expect(WriteTextFile(libPath, fixedLibSrc), "Fixed imported UTF-8 file");
        const zen::zrl::CompileResult okRes = compiler.CheckSyntaxOnlyFile(winPath);
        ok                                  = ok
                                           && Expect(okRes.Succeeded() && okRes.diagnostics.empty() && okRes.dependencies.size() == 2u,
                                                     "Clean recovery after fixing malformed imported UTF-8 file");

#if defined(_WIN32) && defined(ZRL_CLI_PATH)
        ok = ok && Expect(WriteTextFile(libPath, brokenLibSrc), "Re-wrote broken imported UTF-8 file for CLI gate");
        unsigned long cliExit = 255u;
        std::string   cliOut;
        ok = ok
          && Expect(RunCliProcess("check --syntax-only \"" + winPath + "\"", cliExit, cliOut),
                    "Launched zrlc check --syntax-only on malformed UTF-8 file")
          && Expect(cliExit == 1u, "zrlc check returns exit code 1 on malformed imported file")
          && Expect(cliOut.find(":4:13:") != std::string::npos && cliOut.find("ZRL1006") != std::string::npos,
                    "zrlc check stderr includes exact :4:13: location and ZRL1006");

        ok = ok && Expect(WriteTextFile(libPath, fixedLibSrc), "Restored valid imported UTF-8 file for CLI recovery");
        ok = ok
          && Expect(RunCliProcess("check --syntax-only \"" + winPath + "\"", cliExit, cliOut),
                    "Launched zrlc check --syntax-only after recovery")
          && Expect(cliExit == 0u, "zrlc check returns exit code 0 after fixing imported file")
          && Expect(cliOut.find("syntax-only check passed") != std::string::npos,
                    "zrlc check explicitly identifies syntax-only validation on stdout");

        ok = ok && Expect(RunCliProcess("check", cliExit, cliOut) && cliExit == 2u, "zrlc check with no file exits with code 2")
          && Expect(RunCliProcess("build dummy.zrl", cliExit, cliOut) && cliExit == 2u,
                    "zrlc build without -o exits with code 2")
          && Expect(RunCliProcess("inspect dummy_missing.zrl", cliExit, cliOut) && cliExit == 1u,
                    "zrlc inspect on missing file exits with code 1");
#endif
    }

    std::filesystem::remove_all(baseDir, ec);
    return ok;
}

bool TestTruncatedPrefixesImportRootsAndZrlTargetOverrides()
{
    zen::zrl::Compiler compiler;
    bool               ok = true;

    const std::string richSample =
        "import \"lib.zrl\" as Lib;\n"
        "feature Stage\n"
        "{\n"
        "    input src: texture<R8G8B8A8UNORM>;\n"
        "    output dst: texture;\n"
        "    setting gain: float = 1.0 range 0.0..4.0;\n"
        "    step Work: Native when flag { src = src; setting g = expose gain; bypass { dst = src; } }\n"
        "    result dst = Work.dst;\n"
        "}\n"
        "feature PassStub { pass P: compute { program: \"foo\"; dispatch(1, 1, 1); } }\n"
        "pipeline Main { input img: image; step S: Stage { src = img; } result S.dst; }\n";
    for (size_t prefixLen = 0u; prefixLen <= richSample.size(); ++prefixLen)
    {
        zen::zrl::SourceInput         partial{"partial.zrl", richSample.substr(0u, prefixLen)};
        const zen::zrl::CompileResult res = compiler.CheckSyntaxOnly(partial);
        if (prefixLen > 24u && prefixLen < richSample.size() && res.Succeeded())
        {
            const char last = richSample[prefixLen - 1u];
            if (last != '}' && last != '\n' && last != ';')
            {
                ok = Expect(false, "Mid-construct truncated prefix unexpectedly succeeded");
                break;
            }
        }
    }

    zen::zrl::MemorySourceResolver mem;
    mem.AddFile("root1/shared.zrl", R"(
feature Shared
{
    input  img: image;
    output out: texture;
    setting gain: float = 1.0 range 0.25..4.0;
    step Load: TextureInput { image = img; }
    result out = Load.color;
}
)");
    mem.AddFile("root2/shared.zrl", "feature WrongShared {}");

    zen::zrl::SourceInput appRoot;
    appRoot.path = "app/main.zrl";
    appRoot.text = R"(
import "shared.zrl";
pipeline App
{
    input img: image;
    step S: Shared
    {
        img = img;
        unknownPin = img;
        setting gain = 9.0;
        setting missingSetting = 1;
    }
    result S.missingOut;
}
)";
    zen::zrl::CompileOptions opts;
    opts.resolver = &mem;
    opts.importRoots.push_back("root1");
    opts.importRoots.push_back("root2");

    const zen::zrl::CompileResult rootRes = compiler.CheckSyntaxOnly(appRoot, opts);
    ok = ok && Expect(!rootRes.Succeeded(), "Invalid pin/setting/output overrides against imported ZRL feature fail")
      && Expect(HasDiagnostic(rootRes, "ZRL3029"), "Unknown input pin on imported ZRL feature emits ZRL3029")
      && Expect(HasDiagnostic(rootRes, "ZRL4005"), "Out-of-range setting override emits ZRL4005")
      && Expect(HasDiagnostic(rootRes, "ZRL3032"), "Unknown setting name on imported ZRL feature emits ZRL3032")
      && Expect(HasDiagnostic(rootRes, "ZRL3016"), "Unknown output pin in result emits ZRL3016");

    return ok;
}
} // namespace

int main()
{
    const bool passed = TestSpecExamples() && TestCommentsCrlfUtf8AndBomCoordinates() && TestLiteralsAndSettings()
                     && TestMemoryImportsAliasesCyclesAndTraversal() && TestDuplicatesNamesGatesRecursionAndRecovery()
                     && TestBoundsMaliciousInputsAndFailClosedTruncation() && TestDiskWindowsUtf8AndRecoveryGate()
                     && TestTruncatedPrefixesImportRootsAndZrlTargetOverrides();
    return passed ? 0 : 1;
}
