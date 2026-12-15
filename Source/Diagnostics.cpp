#include "ZenRenderLang/Diagnostics.h"

namespace zen::zrl
{
std::string_view ToString(DiagnosticPhase phase)
{
    std::string_view label = "unknown";
    switch (phase)
    {
        case DiagnosticPhase::eInput: label = "input"; break;
        case DiagnosticPhase::eLex: label = "lex"; break;
        case DiagnosticPhase::eParse: label = "parse"; break;
        case DiagnosticPhase::eImport: label = "import"; break;
        case DiagnosticPhase::eResolve: label = "resolve"; break;
        case DiagnosticPhase::eLower: label = "lower"; break;
        case DiagnosticPhase::eValidate: label = "validate"; break;
        case DiagnosticPhase::eEmit: label = "emit"; break;
    }
    return label;
}

std::string_view ToString(DiagnosticSeverity severity)
{
    std::string_view label = "error";
    switch (severity)
    {
        case DiagnosticSeverity::eError: label = "error"; break;
        case DiagnosticSeverity::eWarning: label = "warning"; break;
        case DiagnosticSeverity::eNote: label = "note"; break;
    }
    return label;
}

std::string FormatDiagnostic(const Diagnostic& diagnostic)
{
    std::string output;
    if (!diagnostic.location.file.empty())
    {
        output.append(diagnostic.location.file);
        if (diagnostic.location.line > 0u)
        {
            output.push_back(':');
            output.append(std::to_string(diagnostic.location.line));
            if (diagnostic.location.column > 0u)
            {
                output.push_back(':');
                output.append(std::to_string(diagnostic.location.column));
            }
        }
        output.append(": ");
    }

    output.append(ToString(diagnostic.severity));
    output.push_back('[');
    output.append(diagnostic.id.empty() ? "ZRL0000" : diagnostic.id);
    output.push_back('/');
    output.append(ToString(diagnostic.phase));
    output.append("]: ");

    if (!diagnostic.featurePath.empty())
    {
        output.append(diagnostic.featurePath);
        if (!diagnostic.pin.empty())
        {
            output.push_back('.');
            output.append(diagnostic.pin);
        }
        output.append(": ");
    }

    output.append(diagnostic.message);
    for (const DiagnosticNote& note : diagnostic.notes)
    {
        output.push_back('\n');
        output.append("  note: ");
        if (!note.location.file.empty())
        {
            output.append(note.location.file);
            if (note.location.line > 0u)
            {
                output.push_back(':');
                output.append(std::to_string(note.location.line));
                if (note.location.column > 0u)
                {
                    output.push_back(':');
                    output.append(std::to_string(note.location.column));
                }
            }
            output.append(": ");
        }
        output.append(note.message);
    }
    return output;
}
} // namespace zen::zrl
