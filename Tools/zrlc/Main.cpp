#include "Profiles/HostProfiles.h"
#include "ZenRenderLang/Compiler.h"
#include "ZenFoundation/Templates/HeapVector.h"
#include <cstdio>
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
constexpr int kExitSuccess      = 0;
constexpr int kExitCompileError = 1;
constexpr int kExitUsageError   = 2;

enum class CommandKind : uint8_t
{
    eCheck = 0,
    eBuild,
    eInspect
};

struct CommandArgs
{
    zen::zrl::CompileOptions     options;
    zen::HeapVector<zen::NameID> capabilities;
    std::string                  profileName;
    bool                         profileExplicit{false};
    bool                         syntaxOnly{false};
    bool                         binaryInput{false};
    std::string                  inputPath;
    std::string                  outputPath;
};

void PrintUsage()
{
    std::printf("zrlc %.*s - Zen Rendering Language compiler\n"
                "Usage:\n"
                "  zrlc --version\n"
                "  zrlc --help\n"
                "  zrlc check [--syntax-only | --binary] [--profile <minimal|two-views|compute|raster|stock>] [--entry "
                "<pipeline>]\n"
                "             [-I <dir> | --import-root <dir>]... [--capability <name>]... <file>\n"
                "  zrlc build [--profile <minimal|two-views|compute|raster|stock>] [--entry <pipeline>]\n"
                "             [-I <dir> | --import-root <dir>]... [--capability <name>]... <file.zrl> -o <out.zenpipeline>\n"
                "  zrlc inspect [--binary] [--profile <minimal|two-views|compute|raster|stock>] [--entry <pipeline>]\n"
                "               [-I <dir> | --import-root <dir>]... [--capability <name>]... <file>\n",
                static_cast<int>(zen::zrl::kVersionString.size()), zen::zrl::kVersionString.data());
}

void PrintDiagnostics(const zen::zrl::CompileResult& result)
{
    for (const zen::zrl::Diagnostic& diagnostic : result.diagnostics)
    {
        const std::string formatted = zen::zrl::FormatDiagnostic(diagnostic);
        std::fprintf(stderr, "%s\n", formatted.c_str());
    }
    if (!result.Succeeded() && result.diagnosticsTruncated && result.diagnostics.empty())
    {
        std::fprintf(stderr, "error[ZRL0006/input]: Diagnostics truncated; compilation failed closed\n");
    }
}

bool ParseCommandArgs(const zen::HeapVector<std::string>& args, CommandKind kind, CommandArgs& out)
{
    bool valid = true;
    out        = CommandArgs{};

    for (size_t i = 2u; valid && i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--syntax-only")
        {
            if (kind != CommandKind::eCheck)
            {
                std::fprintf(stderr, "zrlc: '--syntax-only' is only valid with 'check'\n");
                valid = false;
            }
            else
            {
                out.syntaxOnly = true;
            }
        }
        else if (arg == "--binary")
        {
            if (kind == CommandKind::eBuild)
            {
                std::fprintf(stderr, "zrlc: '--binary' is not valid with 'build'\n");
                valid = false;
            }
            else
            {
                out.binaryInput = true;
            }
        }
        else if (arg == "--profile")
        {
            if (i + 1u >= args.size())
            {
                std::fprintf(stderr, "zrlc: option '--profile' requires a profile name argument\n");
                valid = false;
            }
            else
            {
                ++i;
                out.profileName     = args[i];
                out.profileExplicit = true;
            }
        }
        else if (arg == "-I" || arg == "--import-root")
        {
            if (i + 1u >= args.size())
            {
                std::fprintf(stderr, "zrlc: option '%.*s' requires a directory argument\n", static_cast<int>(arg.size()),
                             arg.data());
                valid = false;
            }
            else
            {
                ++i;
                out.options.importRoots.push_back(args[i]);
            }
        }
        else if (arg == "--entry")
        {
            if (i + 1u >= args.size())
            {
                std::fprintf(stderr, "zrlc: option '--entry' requires a pipeline name argument\n");
                valid = false;
            }
            else
            {
                ++i;
                out.options.entryPipeline = args[i];
            }
        }
        else if (arg == "--capability")
        {
            if (i + 1u >= args.size())
            {
                std::fprintf(stderr, "zrlc: option '--capability' requires a capability name argument\n");
                valid = false;
            }
            else
            {
                ++i;
                out.capabilities.push_back(zen::NameID(args[i]));
            }
        }
        else if (arg == "-o" || arg == "--output")
        {
            if (kind != CommandKind::eBuild)
            {
                std::fprintf(stderr, "zrlc: option '%.*s' is only valid with 'build'\n", static_cast<int>(arg.size()),
                             arg.data());
                valid = false;
            }
            else if (i + 1u >= args.size())
            {
                std::fprintf(stderr, "zrlc: option '%.*s' requires an output file path\n", static_cast<int>(arg.size()),
                             arg.data());
                valid = false;
            }
            else
            {
                ++i;
                out.outputPath = args[i];
            }
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            std::fprintf(stderr, "zrlc: unknown option '%.*s'\n", static_cast<int>(arg.size()), arg.data());
            valid = false;
        }
        else if (!out.inputPath.empty())
        {
            std::fprintf(stderr, "zrlc: multiple input files specified ('%s' and '%.*s')\n", out.inputPath.c_str(),
                         static_cast<int>(arg.size()), arg.data());
            valid = false;
        }
        else
        {
            out.inputPath = args[i];
        }
    }

    if (valid && out.syntaxOnly && (out.profileExplicit || out.binaryInput))
    {
        std::fprintf(stderr, "zrlc: '--syntax-only' cannot be combined with '--profile' or '--binary'\n");
        valid = false;
    }
    if (valid && out.inputPath.empty())
    {
        std::fprintf(stderr, "zrlc: command requires an input file path\n");
        valid = false;
    }
    if (valid && kind == CommandKind::eBuild && out.outputPath.empty())
    {
        std::fprintf(stderr, "zrlc: 'build' requires '-o <out.zenpipeline>'\n");
        valid = false;
    }

    out.options.syntaxOnly = out.syntaxOnly;
    return valid;
}

int RunBinaryCheckOrInspect(const CommandArgs& parsed, bool inspect)
{
    int                            exitCode = kExitCompileError;
    zen::rc::RenderFeatureRegistry registry;
    std::string                    canonicalProfile;
    std::string                    profileError;
    const std::string_view         requestedProfile =
        parsed.profileExplicit ? std::string_view(parsed.profileName) : std::string_view("minimal");

    if (!zen::zrl::profiles::BuildHostProfileRegistry(requestedProfile, registry, canonicalProfile, profileError))
    {
        std::fprintf(stderr, "error[ZRL7007/emit]: %s\n", profileError.c_str());
    }
    else
    {
        zen::rc::RenderPipeline loaded;
        zen::zrl::Diagnostic    loadDiag;
        if (!zen::zrl::LoadPipelineBinary(parsed.inputPath, registry, loaded, loadDiag))
        {
            const std::string formatted = zen::zrl::FormatDiagnostic(loadDiag);
            std::fprintf(stderr, "%s\n", formatted.c_str());
        }
        else
        {
            zen::rc::RenderDiagnostic          validateDiag;
            const std::span<const zen::NameID> caps(parsed.capabilities.data(), parsed.capabilities.size());
            if (!loaded.Validate(validateDiag, caps))
            {
                std::fprintf(stderr, "%s: error[ZRL6001/validate]: %s\n", parsed.inputPath.c_str(),
                             validateDiag.message.c_str());
            }
            else
            {
                if (inspect)
                {
                    const std::string text = zen::zrl::FormatPipelineInspection(loaded, "<binary>", canonicalProfile, {}, true);
                    std::fwrite(text.data(), 1u, text.size(), stdout);
                }
                else
                {
                    std::printf("zrlc: binary check passed with profile '%s' (%zu inputs, %zu steps, %zu results); "
                                "loaded and validated via RenderPipeline::Load\n",
                                canonicalProfile.c_str(), loaded.inputs.size(), loaded.steps.size(), loaded.results.size());
                }
                exitCode = kExitSuccess;
            }
        }
    }
    return exitCode;
}

int RunCommand(const zen::HeapVector<std::string>& args, CommandKind kind)
{
    int         exitCode = kExitUsageError;
    CommandArgs parsed;
    if (!ParseCommandArgs(args, kind, parsed))
    {
        PrintUsage();
    }
    else if (parsed.binaryInput)
    {
        exitCode = RunBinaryCheckOrInspect(parsed, kind == CommandKind::eInspect);
    }
    else if (parsed.syntaxOnly)
    {
        zen::zrl::Compiler            compiler;
        const zen::zrl::CompileResult result = compiler.CheckSyntaxOnlyFile(parsed.inputPath, parsed.options);
        PrintDiagnostics(result);
        if (result.Succeeded())
        {
            const size_t fileCount = result.dependencies.empty() ? 1u : result.dependencies.size();
            std::printf(
                "zrlc: syntax-only check passed (%zu %s); host registry, type lowering and device checks not performed\n",
                fileCount, fileCount == 1u ? "file" : "files");
            exitCode = kExitSuccess;
        }
        else
        {
            exitCode = kExitCompileError;
        }
    }
    else
    {
        zen::rc::RenderFeatureRegistry registry;
        zen::zrl::HostContract         hostContract;
        std::string                    canonicalProfile;
        std::string                    profileError;
        const std::string_view         requestedProfile =
            parsed.profileExplicit ? std::string_view(parsed.profileName) : std::string_view("minimal");

        if (!zen::zrl::profiles::BuildHostProfileRegistry(requestedProfile, registry, canonicalProfile, profileError,
                                                          &hostContract))
        {
            std::fprintf(stderr, "error[ZRL7007/emit]: %s\n", profileError.c_str());
            exitCode = kExitCompileError;
        }
        else
        {
            zen::zrl::Compiler       compiler;
            zen::zrl::CompileOptions compileOptions = parsed.options;
            compileOptions.host                     = std::move(hostContract);
            const std::span<const zen::NameID> caps(parsed.capabilities.data(), parsed.capabilities.size());
            const zen::zrl::CompileResult      result = compiler.CompileFile(parsed.inputPath, registry, caps, compileOptions);
            PrintDiagnostics(result);

            if (!result.Succeeded())
            {
                exitCode = kExitCompileError;
            }
            else if (kind == CommandKind::eCheck)
            {
                const size_t fileCount = result.dependencies.empty() ? 1u : result.dependencies.size();
                std::printf("zrlc: full check passed for pipeline '%s' with profile '%s' (%zu %s, %zu inputs, %zu steps, "
                            "%zu results, %zu authored features, %zu programs); offline graph validation complete (device "
                            "binding deferred to host)\n",
                            result.entryPipelineName.c_str(), canonicalProfile.c_str(), fileCount,
                            fileCount == 1u ? "file" : "files", result.candidate.inputs.size(), result.candidate.steps.size(),
                            result.candidate.results.size(), result.authoredFeatures.size(), result.requiredPrograms.size());
                for (const std::string& deferred : result.deferredChecks)
                {
                    std::printf("  deferred: %s\n", deferred.c_str());
                }
                exitCode = kExitSuccess;
            }
            else if (kind == CommandKind::eInspect)
            {
                const std::span<const std::string> deps(result.dependencies.data(), result.dependencies.size());
                const std::span<const std::string> progs(result.requiredPrograms.data(), result.requiredPrograms.size());
                const std::span<const std::string> authored(result.authoredFeatures.data(), result.authoredFeatures.size());
                const std::span<const std::string> deferred(result.deferredChecks.data(), result.deferredChecks.size());
                const std::string                  text = zen::zrl::FormatPipelineInspection(
                    result.candidate, result.entryPipelineName, canonicalProfile, deps, false, progs, authored, deferred);
                std::fwrite(text.data(), 1u, text.size(), stdout);
                exitCode = kExitSuccess;
            }
            else
            {
                zen::zrl::Diagnostic saveError;
                if (zen::zrl::SavePipelineAtomic(result.candidate, parsed.outputPath, saveError))
                {
                    std::printf("zrlc: built pipeline '%s' with profile '%s' -> %s (%zu steps, %zu results)\n",
                                result.entryPipelineName.c_str(), canonicalProfile.c_str(), parsed.outputPath.c_str(),
                                result.candidate.steps.size(), result.candidate.results.size());
                    exitCode = kExitSuccess;
                }
                else
                {
                    const std::string formatted = zen::zrl::FormatDiagnostic(saveError);
                    std::fprintf(stderr, "%s\n", formatted.c_str());
                    exitCode = kExitCompileError;
                }
            }
        }
    }
    return exitCode;
}

int RunDriver(const zen::HeapVector<std::string>& args)
{
    int exitCode = kExitUsageError;
    if (args.size() < 2u)
    {
        PrintUsage();
    }
    else
    {
        const std::string_view command = args[1];
        if (command == "--version" || command == "-v")
        {
            std::printf("zrlc %.*s (ZenRender %.*s)\n", static_cast<int>(zen::zrl::kVersionString.size()),
                        zen::zrl::kVersionString.data(), static_cast<int>(zen::zrl::kReleaseSeries.size()),
                        zen::zrl::kReleaseSeries.data());
            exitCode = kExitSuccess;
        }
        else if (command == "--help" || command == "-h")
        {
            PrintUsage();
            exitCode = kExitSuccess;
        }
        else if (command == "check")
        {
            exitCode = RunCommand(args, CommandKind::eCheck);
        }
        else if (command == "build")
        {
            exitCode = RunCommand(args, CommandKind::eBuild);
        }
        else if (command == "inspect")
        {
            exitCode = RunCommand(args, CommandKind::eInspect);
        }
        else
        {
            std::fprintf(stderr, "zrlc: unknown command '%.*s'\n", static_cast<int>(command.size()), command.data());
            PrintUsage();
            exitCode = kExitUsageError;
        }
    }
    return exitCode;
}

#ifdef _WIN32
std::string WideToUtf8(const wchar_t* wideStr)
{
    std::string result;
    if (wideStr != nullptr && wideStr[0] != L'\0')
    {
        const int needed = WideCharToMultiByte(CP_UTF8, 0, wideStr, -1, nullptr, 0, nullptr, nullptr);
        if (needed > 1)
        {
            result.resize(static_cast<size_t>(needed - 1));
            WideCharToMultiByte(CP_UTF8, 0, wideStr, -1, result.data(), needed, nullptr, nullptr);
        }
    }
    return result;
}
#endif
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
{
    zen::HeapVector<std::string> args;
    args.reserve(static_cast<size_t>(argc > 0 ? argc : 0));
    for (int i = 0; i < argc; ++i)
    {
        args.push_back(WideToUtf8(argv[i]));
    }
    return RunDriver(args);
}
#else
int main(int argc, char** argv)
{
    zen::HeapVector<std::string> args;
    args.reserve(static_cast<size_t>(argc > 0 ? argc : 0));
    for (int i = 0; i < argc; ++i)
    {
        args.push_back(argv[i] != nullptr ? std::string(argv[i]) : std::string());
    }
    return RunDriver(args);
}
#endif
