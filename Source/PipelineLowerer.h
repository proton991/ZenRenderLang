#pragma once

#include "DiagnosticSink.h"
#include "ModuleLoader.h"
#include "SyntaxChecker.h"
#include "ZenRenderLang/Compiler.h"
#include <span>
#include <string>

namespace zen::zrl::detail
{
struct LoweredArtifacts
{
    rc::RenderPipeline      pipeline;
    std::string             entryPipelineName;
    bool                    hasAuthoredFeatures{false};
    HeapVector<std::string> authoredFeatures;
    HeapVector<std::string> requiredPrograms;
    HeapVector<std::string> deferredChecks;
};

bool LowerAndValidatePipeline(const LoadedProgram&             program,
                              const ProgramResolution&         resolution,
                              const rc::RenderFeatureRegistry& hostRegistry,
                              std::span<const NameID>          availableCapabilities,
                              const CompileOptions&            options,
                              DiagnosticSink&                  sink,
                              LoweredArtifacts&                outArtifacts);

bool LowerFeatureLibrary(const LoadedProgram&             program,
                         const ProgramResolution&         resolution,
                         const rc::RenderFeatureRegistry& hostRegistry,
                         const CompileOptions&            options,
                         DiagnosticSink&                  sink,
                         LoweredArtifacts&                outArtifacts);
} // namespace zen::zrl::detail
