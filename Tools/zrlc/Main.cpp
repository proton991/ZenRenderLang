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
constexpr int kExitSuccess        = 0;
constexpr int kExitCompileError   = 1;
constexpr int kExitUsageError     = 2;
constexpr int kExitNotImplemented = 3;

void PrintUsage()
{
    std::printf("zrlc %.*s - Zen Rendering Language compiler\n"
                "Usage:\n"
                "  zrlc --version\n"
                "  zrlc --help\n"
                "  zrlc check [--syntax-only] [--entry <pipeline>] [-I <dir> | --import-root <dir>]... <file.zrl>\n"
                "  zrlc build <file.zrl> -o <out.zenpipeline>\n"
                "  zrlc inspect <file.zrl>\n",
                static_cast<int>(zen::zrl::kVersionString.size()), zen::zrl::kVersionString.data());
}

int RunCheckCommand(const zen::HeapVector<std::string>& args)
{
    int                      exitCode = kExitUsageError;
    zen::zrl::CompileOptions options;
    options.syntaxOnly = true;

    std::string filePath;
    bool        usageValid = true;

    for (size_t i = 2u; usageValid && i < args.size(); ++i)
    {
        const std::string_view arg = args[i];
        if (arg == "--syntax-only")
        {
            options.syntaxOnly = true;
        }
        else if (arg == "-I" || arg == "--import-root")
        {
            if (i + 1u >= args.size())
            {
                std::fprintf(stderr, "zrlc: option '%.*s' requires a directory argument\n", static_cast<int>(arg.size()),
                             arg.data());
                usageValid = false;
            }
            else
            {
                ++i;
                options.importRoots.push_back(args[i]);
            }
        }
        else if (arg == "--entry")
        {
            if (i + 1u >= args.size())
            {
                std::fprintf(stderr, "zrlc: option '--entry' requires a pipeline name argument\n");
                usageValid = false;
            }
            else
            {
                ++i;
                options.entryPipeline = args[i];
            }
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            std::fprintf(stderr, "zrlc: unknown check option '%.*s'\n", static_cast<int>(arg.size()), arg.data());
            usageValid = false;
        }
        else if (!filePath.empty())
        {
            std::fprintf(stderr, "zrlc: multiple input files specified ('%s' and '%.*s')\n", filePath.c_str(),
                         static_cast<int>(arg.size()), arg.data());
            usageValid = false;
        }
        else
        {
            filePath = args[i];
        }
    }

    if (usageValid && filePath.empty())
    {
        std::fprintf(stderr, "zrlc: 'check' requires a source file path\n");
        usageValid = false;
    }

    if (!usageValid)
    {
        PrintUsage();
        exitCode = kExitUsageError;
    }
    else
    {
        zen::zrl::Compiler            compiler;
        const zen::zrl::CompileResult result = compiler.CheckSyntaxOnlyFile(filePath, options);
        for (const zen::zrl::Diagnostic& diagnostic : result.diagnostics)
        {
            const std::string formatted = zen::zrl::FormatDiagnostic(diagnostic);
            std::fprintf(stderr, "%s\n", formatted.c_str());
        }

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
            if (result.diagnosticsTruncated && result.diagnostics.empty())
            {
                std::fprintf(stderr, "error[ZRL0006/input]: Diagnostics truncated; compilation failed closed\n");
            }
            exitCode = kExitCompileError;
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
            exitCode = RunCheckCommand(args);
        }
        else if (command == "build" || command == "inspect")
        {
            std::fprintf(stderr, "error[ZRL0001/emit]: zrlc '%.*s' is not implemented in M1 (planned for M2)\n",
                         static_cast<int>(command.size()), command.data());
            exitCode = kExitNotImplemented;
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
