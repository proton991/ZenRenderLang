#pragma once

#include "DiagnosticSink.h"
#include "ModuleLoader.h"
#include "SyntaxChecker.h"
#include "ZenRenderLang/Compiler.h"
#include <span>
#include <string>

namespace zen::zrl::detail
{
bool LowerAndValidatePipeline(const LoadedProgram&             program,
                              const ProgramResolution&         resolution,
                              const rc::RenderFeatureRegistry& hostRegistry,
                              std::span<const NameID>          availableCapabilities,
                              const CompileOptions&            options,
                              DiagnosticSink&                  sink,
                              rc::RenderPipeline&              outPipeline,
                              std::string&                     outEntryPipelineName);
} // namespace zen::zrl::detail
