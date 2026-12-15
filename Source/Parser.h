#pragma once

#include "Ast.h"
#include "DiagnosticSink.h"
#include "Lexer.h"
#include "ZenRenderLang/Diagnostics.h"
#include <cstdint>
#include <span>
#include <string_view>

namespace zen::zrl::detail
{
AstModule ParseModule(std::string_view       filePath,
                      std::span<const Token> tokens,
                      const CompileLimits&   limits,
                      uint32_t&              totalSlotCount,
                      DiagnosticSink&        sink);
} // namespace zen::zrl::detail
