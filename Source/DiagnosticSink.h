#pragma once

#include "ZenRenderLang/Diagnostics.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace zen::zrl::detail
{
class DiagnosticSink
{
public:
    DiagnosticSink(HeapVector<Diagnostic>& target, uint32_t maxDiagnostics);

    void Emit(Diagnostic diagnostic);
    void EmitError(DiagnosticPhase   phase,
                   std::string_view  id,
                   const SourceSpan& location,
                   std::string_view  message,
                   std::string_view  featurePath = {},
                   std::string_view  pin         = {});

    bool HasErrors() const;
    bool IsTruncated() const;
    bool ShouldStop() const;

private:
    HeapVector<Diagnostic>& m_target;
    uint32_t                m_maxDiagnostics{256u};
    bool                    m_hasErrors{false};
    bool                    m_truncated{false};
};
} // namespace zen::zrl::detail
