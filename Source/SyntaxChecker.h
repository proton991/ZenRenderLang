#pragma once

#include "DiagnosticSink.h"
#include "ModuleLoader.h"
#include "ZenRenderLang/Compiler.h"

namespace zen::zrl::detail
{
void CheckProgramSyntaxAndNames(const LoadedProgram& program, const CompileOptions& options, DiagnosticSink& sink);
} // namespace zen::zrl::detail
