#pragma once

#include "DiagnosticSink.h"
#include "ModuleLoader.h"
#include "ZenRenderLang/Compiler.h"
#include <cstddef>
#include <string>

namespace zen::zrl::detail
{
struct FeatureRef
{
    size_t moduleIndex{static_cast<size_t>(-1)};
    size_t featureIndex{static_cast<size_t>(-1)};

    bool IsValid() const
    {
        return moduleIndex != static_cast<size_t>(-1) && featureIndex != static_cast<size_t>(-1);
    }

    bool operator==(const FeatureRef& other) const
    {
        return moduleIndex == other.moduleIndex && featureIndex == other.featureIndex;
    }
};

struct UnqualifiedFeatureEntry
{
    std::string            name;
    HeapVector<FeatureRef> targets;
};

struct ImportAliasEntry
{
    std::string alias;
    size_t      importIndex{0u};
    size_t      targetModuleIndex{static_cast<size_t>(-1)};
    SourceSpan  span;
};

struct ModuleScope
{
    HeapVector<UnqualifiedFeatureEntry> unqualifiedFeatures;
    HeapVector<ImportAliasEntry>        aliases;
};

struct ProgramResolution
{
    HeapVector<ModuleScope> scopes;

    FeatureRef ResolveFeature(const LoadedProgram& program, size_t moduleIndex, const AstQualifiedName& qname) const;
};

void CheckProgramSyntaxAndNames(const LoadedProgram&  program,
                                const CompileOptions& options,
                                DiagnosticSink&       sink,
                                ProgramResolution*    outResolution = nullptr);
} // namespace zen::zrl::detail
