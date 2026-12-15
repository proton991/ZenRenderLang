#include "ZenRenderLang/Compiler.h"
#include <cstdio>
#include <string_view>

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
                "  zrlc check <file.zrl>\n"
                "  zrlc build <file.zrl> -o <out.zenpipeline>\n"
                "  zrlc inspect <file.zrl>\n",
                static_cast<int>(zen::zrl::kVersionString.size()), zen::zrl::kVersionString.data());
}
} // namespace

int main(int argc, char** argv)
{
    int exitCode = kExitUsageError;
    if (argc < 2)
    {
        PrintUsage();
    }
    else
    {
        const std::string_view command = argv[1];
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
        else if (command == "check" || command == "build" || command == "inspect")
        {
            zen::zrl::Compiler    compiler;
            zen::zrl::SourceInput input;
            input.path                           = argc >= 3 ? argv[2] : "";
            const zen::zrl::CompileResult result = compiler.CheckSyntaxOnly(input);
            for (const zen::zrl::Diagnostic& diagnostic : result.diagnostics)
            {
                const std::string formatted = zen::zrl::FormatDiagnostic(diagnostic);
                std::fprintf(stderr, "%s\n", formatted.c_str());
            }
            exitCode = result.status == zen::zrl::CompileStatus::eNotImplemented ? kExitNotImplemented : kExitCompileError;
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
