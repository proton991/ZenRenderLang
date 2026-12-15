#pragma once

#include "Ast.h"
#include "DiagnosticSink.h"
#include "ZenRenderLang/Compiler.h"
#include "ZenRenderLang/SourceResolver.h"
#include "ZenFoundation/Templates/HeapVector.h"
#include <string>

namespace zen::zrl::detail
{
struct LoadedProgram
{
    HeapVector<AstModule>              modules;
    HeapVector<std::string>            dependencies;
    HeapVector<SourceDependencyDigest> dependencyDigests;
};

LoadedProgram LoadProgram(const SourceInput&    rootInput,
                          const CompileOptions& options,
                          const SourceResolver& resolver,
                          DiagnosticSink&       sink);
} // namespace zen::zrl::detail
