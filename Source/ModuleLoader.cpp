#include "ModuleLoader.h"
#include "Lexer.h"
#include "Parser.h"
#include <utility>

namespace zen::zrl::detail
{
namespace
{
struct ActiveImportFrame
{
    size_t      moduleIndex{0u};
    std::string canonicalPath;
    SourceSpan  importSpan;
};

class LoaderState
{
public:
    LoaderState(const CompileOptions& options, const SourceResolver& resolver, DiagnosticSink& sink) :
        m_options(options), m_resolver(resolver), m_sink(sink)
    {}

    LoadedProgram Run(const SourceInput& rootInput)
    {
        LoadedProgram        program;
        const CompileLimits& limits = m_options.limits;

        if (rootInput.text.size() > limits.maxFileBytes)
        {
            SourceSpan span;
            span.file = rootInput.path;
            m_sink.EmitError(DiagnosticPhase::eInput, "ZRL0002", span, "Source input exceeds configured byte limit");
        }
        else if (rootInput.text.size() > limits.maxTotalBytes)
        {
            SourceSpan span;
            span.file = rootInput.path;
            m_sink.EmitError(DiagnosticPhase::eInput, "ZRL0003", span, "Aggregate source size exceeds configured byte limit");
        }
        else
        {
            std::string rootCanonical = rootInput.path;
            if (!rootInput.path.empty())
            {
                const std::string resolved = m_resolver.CanonicalizePath(rootInput.path);
                if (!resolved.empty())
                {
                    rootCanonical = resolved;
                }
            }

            m_totalBytes = rootInput.text.size();
            if (!rootCanonical.empty())
            {
                program.dependencies.push_back(rootCanonical);
                SourceDependencyDigest digest;
                digest.canonicalPath = rootCanonical;
                digest.contentHash   = HashSourceBytes(rootInput.text);
                digest.byteLength    = rootInput.text.size();
                program.dependencyDigests.push_back(std::move(digest));
            }

            const HeapVector<Token> rootTokens = LexSource(rootCanonical, rootInput.text, limits, m_sink);
            AstModule rootModule = ParseModule(rootCanonical, std::span<const Token>(rootTokens.data(), rootTokens.size()),
                                               limits, m_totalSlots, m_sink);
            program.modules.push_back(std::move(rootModule));

            ActiveImportFrame rootFrame;
            rootFrame.moduleIndex   = 0u;
            rootFrame.canonicalPath = rootCanonical;
            m_activeStack.push_back(std::move(rootFrame));
            LoadImportsRecursive(0u, program);
            m_activeStack.pop_back();
        }

        return program;
    }

private:
    size_t FindLoadedModule(const LoadedProgram& program, std::string_view canonicalPath) const
    {
        size_t found = static_cast<size_t>(-1);
        for (size_t i = 0u; i < program.modules.size(); ++i)
        {
            if (program.modules[i].filePath == canonicalPath)
            {
                found = i;
                break;
            }
        }
        return found;
    }

    size_t FindActiveFrame(std::string_view canonicalPath) const
    {
        size_t found = static_cast<size_t>(-1);
        for (size_t i = 0u; i < m_activeStack.size(); ++i)
        {
            if (m_activeStack[i].canonicalPath == canonicalPath)
            {
                found = i;
                break;
            }
        }
        return found;
    }

    void LoadImportsRecursive(size_t moduleIndex, LoadedProgram& program)
    {
        const CompileLimits& limits      = m_options.limits;
        const size_t         importCount = program.modules[moduleIndex].imports.size();

        for (size_t impIdx = 0u; impIdx < importCount && !m_sink.ShouldStop(); ++impIdx)
        {
            const AstImportDecl& importDecl = program.modules[moduleIndex].imports[impIdx];
            if (!importDecl.path.valid)
            {
                continue;
            }

            const std::string                  declaringFile = program.modules[moduleIndex].filePath;
            const std::string                  importPath    = importDecl.path.value;
            const SourceSpan                   importSpan    = importDecl.span;
            const std::span<const std::string> roots(m_options.importRoots.data(), m_options.importRoots.size());

            SourceResolveResult resolved = m_resolver.ResolveImport(declaringFile, importPath, roots, limits.maxFileBytes);
            if (resolved.status != SourceResolveStatus::eOk)
            {
                DiagnosticPhase phase = DiagnosticPhase::eImport;
                std::string     id    = "ZRL3007";
                if (resolved.status == SourceResolveStatus::eInvalidPath)
                {
                    id = "ZRL3005";
                }
                else if (resolved.status == SourceResolveStatus::eOutsideRoots)
                {
                    id = "ZRL3006";
                }
                else if (resolved.status == SourceResolveStatus::eTooLarge)
                {
                    phase = DiagnosticPhase::eInput;
                    id    = "ZRL0002";
                }
                else if (resolved.status == SourceResolveStatus::eIoError)
                {
                    phase = DiagnosticPhase::eInput;
                    id    = "ZRL0010";
                }

                std::string message = resolved.errorMessage.empty() ? "Failed to resolve import" : resolved.errorMessage;
                message.append(": '");
                message.append(importPath);
                message.push_back('\'');
                m_sink.EmitError(phase, id, importSpan, message);
                continue;
            }

            const size_t cycleIndex = FindActiveFrame(resolved.canonicalPath);
            if (cycleIndex != static_cast<size_t>(-1))
            {
                Diagnostic diag;
                diag.phase    = DiagnosticPhase::eImport;
                diag.severity = DiagnosticSeverity::eError;
                diag.id       = "ZRL3001";
                diag.location = importSpan;
                diag.message  = "Import cycle detected involving '" + resolved.canonicalPath + "'";
                for (size_t f = cycleIndex; f < m_activeStack.size(); ++f)
                {
                    DiagnosticNote note;
                    note.location = m_activeStack[f].importSpan;
                    if (note.location.file.empty())
                    {
                        note.location.file = m_activeStack[f].canonicalPath;
                    }
                    note.message = "Imported via '" + m_activeStack[f].canonicalPath + "'";
                    diag.notes.push_back(std::move(note));
                }
                m_sink.Emit(std::move(diag));
                continue;
            }

            const size_t existingIndex = FindLoadedModule(program, resolved.canonicalPath);
            if (existingIndex != static_cast<size_t>(-1))
            {
                program.modules[moduleIndex].imports[impIdx].resolvedModuleIndex = existingIndex;
                continue;
            }

            if (m_importedFileCount >= limits.maxImportedFiles)
            {
                m_sink.EmitError(DiagnosticPhase::eImport, "ZRL0005", importSpan,
                                 "Imported file count exceeds configured limit");
                break;
            }

            if (resolved.text.size() > limits.maxTotalBytes - m_totalBytes)
            {
                m_sink.EmitError(DiagnosticPhase::eInput, "ZRL0003", importSpan,
                                 "Aggregate source size exceeds configured byte limit");
                break;
            }

            if (m_activeStack.size() >= limits.maxNestingDepth)
            {
                m_sink.EmitError(DiagnosticPhase::eImport, "ZRL0008", importSpan,
                                 "Import nesting depth exceeds configured limit");
                continue;
            }

            ++m_importedFileCount;
            m_totalBytes += resolved.text.size();
            program.dependencies.push_back(resolved.canonicalPath);
            {
                SourceDependencyDigest digest;
                digest.canonicalPath = resolved.canonicalPath;
                digest.contentHash   = HashSourceBytes(resolved.text);
                digest.byteLength    = resolved.text.size();
                program.dependencyDigests.push_back(std::move(digest));
            }

            const std::string canonicalPath = resolved.canonicalPath;
            const size_t      newIndex      = program.modules.size();
            {
                const HeapVector<Token> tokens = LexSource(canonicalPath, resolved.text, limits, m_sink);
                AstModule parsed = ParseModule(canonicalPath, std::span<const Token>(tokens.data(), tokens.size()), limits,
                                               m_totalSlots, m_sink);
                program.modules.push_back(std::move(parsed));
            }
            // Source buffer in `resolved.text` is released when loop iteration finishes / before recursing.
            resolved.text.clear();
            resolved.text.shrink_to_fit();

            program.modules[moduleIndex].imports[impIdx].resolvedModuleIndex = newIndex;

            ActiveImportFrame frame;
            frame.moduleIndex   = newIndex;
            frame.canonicalPath = canonicalPath;
            frame.importSpan    = importSpan;
            m_activeStack.push_back(std::move(frame));
            LoadImportsRecursive(newIndex, program);
            m_activeStack.pop_back();
        }
    }

    const CompileOptions&         m_options;
    const SourceResolver&         m_resolver;
    DiagnosticSink&               m_sink;
    HeapVector<ActiveImportFrame> m_activeStack;
    size_t                        m_totalBytes{0u};
    uint32_t                      m_importedFileCount{0u};
    uint32_t                      m_totalSlots{0u};
};
} // namespace

LoadedProgram LoadProgram(const SourceInput&    rootInput,
                          const CompileOptions& options,
                          const SourceResolver& resolver,
                          DiagnosticSink&       sink)
{
    LoaderState loader(options, resolver, sink);
    return loader.Run(rootInput);
}
} // namespace zen::zrl::detail
