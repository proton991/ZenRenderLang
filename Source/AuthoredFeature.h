#pragma once

#include "Ast.h"
#include "DiagnosticSink.h"
#include "ZenRenderLang/Compiler.h"
#include "ZenRender/Renderer/Renderer.h"
#include <cstdint>
#include <memory>
#include <string>

namespace zen::zrl::detail
{
enum class OutputProvenanceKind : uint8_t
{
    eImported = 0,
    eTransient,
    eInputPin
};

struct AuthoredOutputProvenance
{
    std::string          portName;
    OutputProvenanceKind kind{OutputProvenanceKind::eTransient};
    std::string          resourceName;
    size_t               inputPortIndex{kInvalidAstIndex};
};

struct CompiledAuthoredFeature
{
    rc::RenderFeatureType                featureType;
    HeapVector<AuthoredOutputProvenance> outputProvenance;
    HeapVector<std::string>              requiredPrograms;
    HeapVector<std::string>              deferredChecks;
};

bool CompileAuthoredFeature(const AstFeatureDecl&            feature,
                            std::string_view                 registeredName,
                            const rc::RenderFeatureRegistry& hostRegistry,
                            const HostContract&              hostContract,
                            DiagnosticSink&                  sink,
                            CompiledAuthoredFeature&         outCompiled);

bool IsAuthoredFeatureType(const rc::RenderFeatureType& type);
} // namespace zen::zrl::detail
