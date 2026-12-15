#include "DiagnosticSink.h"
#include <utility>

namespace zen::zrl::detail
{
DiagnosticSink::DiagnosticSink(HeapVector<Diagnostic>& target, uint32_t maxDiagnostics) :
    m_target(target), m_maxDiagnostics(maxDiagnostics)
{}

void DiagnosticSink::Emit(Diagnostic diagnostic)
{
    if (diagnostic.severity == DiagnosticSeverity::eError)
    {
        m_hasErrors = true;
    }

    if (!m_truncated)
    {
        if (m_maxDiagnostics == 0u)
        {
            m_truncated = true;
            m_hasErrors = true;
        }
        else if (m_target.size() < m_maxDiagnostics)
        {
            m_target.push_back(std::move(diagnostic));
        }
        else
        {
            m_truncated = true;
            m_hasErrors = true;

            Diagnostic truncation;
            truncation.phase    = DiagnosticPhase::eInput;
            truncation.severity = DiagnosticSeverity::eError;
            truncation.id       = "ZRL0006";
            truncation.location = diagnostic.location;
            truncation.message  = "Diagnostic limit reached; additional diagnostics truncated";
            m_target.back()     = std::move(truncation);
        }
    }
}

void DiagnosticSink::EmitError(DiagnosticPhase   phase,
                               std::string_view  id,
                               const SourceSpan& location,
                               std::string_view  message,
                               std::string_view  featurePath,
                               std::string_view  pin)
{
    Diagnostic diagnostic;
    diagnostic.phase       = phase;
    diagnostic.severity    = DiagnosticSeverity::eError;
    diagnostic.id          = std::string(id);
    diagnostic.location    = location;
    diagnostic.featurePath = std::string(featurePath);
    diagnostic.pin         = std::string(pin);
    diagnostic.message     = std::string(message);
    Emit(std::move(diagnostic));
}

bool DiagnosticSink::HasErrors() const
{
    return m_hasErrors || m_truncated;
}

bool DiagnosticSink::IsTruncated() const
{
    return m_truncated;
}

bool DiagnosticSink::ShouldStop() const
{
    return m_truncated;
}
} // namespace zen::zrl::detail
