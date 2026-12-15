#include "ZenRenderLang/Reload.h"
#include "DiagnosticSink.h"
#include "Lexer.h"
#include "Parser.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <utility>

namespace zen::zrl
{
namespace
{
std::atomic<uint64_t> gNextCoordinatorId{1u};

struct FnvHasher
{
    uint64_t state{14695981039346656037ull};

    void MixByte(uint8_t byte)
    {
        state ^= static_cast<uint64_t>(byte);
        state *= 1099511628211ull;
    }

    void MixBytes(const void* data, size_t size)
    {
        const uint8_t* ptr = static_cast<const uint8_t*>(data);
        for (size_t i = 0u; i < size; ++i)
        {
            MixByte(ptr[i]);
        }
    }

    void MixU64(uint64_t value)
    {
        MixBytes(&value, sizeof(value));
    }

    void MixU32(uint32_t value)
    {
        MixBytes(&value, sizeof(value));
    }

    void MixBool(bool value)
    {
        MixByte(value ? 1u : 0u);
    }

    void MixString(std::string_view value)
    {
        MixU64(static_cast<uint64_t>(value.size()));
        if (!value.empty())
        {
            MixBytes(value.data(), value.size());
        }
    }

    void MixName(NameID name)
    {
        MixString(name.IsNone() ? std::string_view{} : std::string_view(name.CStr()));
    }

    void MixDouble(double value)
    {
        uint64_t bits = 0u;
        std::memcpy(&bits, &value, sizeof(bits));
        MixU64(bits);
    }

    void MixVariant(const std::variant<bool, uint32_t, float, NameID>& value)
    {
        MixU32(static_cast<uint32_t>(value.index()));
        if (const bool* b = std::get_if<bool>(&value))
        {
            MixBool(*b);
        }
        else if (const uint32_t* u = std::get_if<uint32_t>(&value))
        {
            MixU32(*u);
        }
        else if (const float* f = std::get_if<float>(&value))
        {
            uint32_t bits = 0u;
            std::memcpy(&bits, f, sizeof(bits));
            MixU32(bits);
        }
        else if (const NameID* n = std::get_if<NameID>(&value))
        {
            MixName(*n);
        }
    }
};

struct SnapshotQueueItem
{
    size_t   fileIndex{0u};
    uint32_t depth{0u};
};

size_t FindCapturedFileIndex(const HeapVector<SourceSnapshot::CapturedFile>& files, std::string_view canonicalPath)
{
    size_t found = static_cast<size_t>(-1);
    for (size_t i = 0u; i < files.size(); ++i)
    {
        if (files[i].canonicalPath == canonicalPath)
        {
            found = i;
            break;
        }
    }
    return found;
}

bool ImportRootsMatch(std::span<const std::string> lhs, std::span<const std::string> rhs)
{
    bool equal = lhs.size() == rhs.size();
    for (size_t i = 0u; equal && i < lhs.size(); ++i)
    {
        if (lhs[i] != rhs[i])
        {
            equal = false;
        }
    }
    return equal;
}

uint64_t ComputeSnapshotSourceHash(std::string_view                                      rootCanonicalPath,
                                   SourceResolveStatus                                   rootStatus,
                                   SourceSnapshotErrorKind                               errorKind,
                                   std::string_view                                      errorFile,
                                   std::span<const std::string>                          importRoots,
                                   const HeapVector<SourceSnapshot::CapturedFile>&       files,
                                   const HeapVector<SourceSnapshot::CapturedImportEdge>& edges)
{
    FnvHasher hasher;
    hasher.MixString("zrl.snapshot.v2");
    hasher.MixString(rootCanonicalPath);
    hasher.MixU32(static_cast<uint32_t>(rootStatus));
    hasher.MixU32(static_cast<uint32_t>(errorKind));
    hasher.MixString(errorFile);

    hasher.MixU64(static_cast<uint64_t>(importRoots.size()));
    for (const std::string& root : importRoots)
    {
        hasher.MixString(root);
    }

    hasher.MixU64(static_cast<uint64_t>(files.size()));
    for (const SourceSnapshot::CapturedFile& file : files)
    {
        hasher.MixString(file.canonicalPath);
        hasher.MixU64(file.contentHash);
        hasher.MixU64(static_cast<uint64_t>(file.byteLength));
    }

    hasher.MixU64(static_cast<uint64_t>(edges.size()));
    for (const SourceSnapshot::CapturedImportEdge& edge : edges)
    {
        hasher.MixString(edge.declaringCanonical);
        hasher.MixString(edge.importPath);
        hasher.MixU32(static_cast<uint32_t>(edge.status));
        hasher.MixString(edge.resolvedCanonical);
    }

    return hasher.state;
}

HeapVector<std::string> ExtractImportPaths(std::string_view     canonicalPath,
                                           std::string_view     sourceText,
                                           const CompileLimits& limits)
{
    HeapVector<std::string>         importPaths;
    HeapVector<Diagnostic>          discardedDiags;
    detail::DiagnosticSink          sink(discardedDiags, limits.maxDiagnostics);
    const HeapVector<detail::Token> tokens = detail::LexSource(canonicalPath, sourceText, limits, sink);
    uint32_t                        slots  = 0u;
    const detail::AstModule         parsed =
        detail::ParseModule(canonicalPath, std::span<const detail::Token>(tokens.data(), tokens.size()), limits, slots, sink);

    for (const detail::AstImportDecl& decl : parsed.imports)
    {
        if (decl.path.valid && !decl.path.value.empty())
        {
            importPaths.push_back(decl.path.value);
        }
    }
    return importPaths;
}

void EmitSnapshotError(const SourceSnapshot& snapshot, detail::DiagnosticSink& sink)
{
    SourceSpan span;
    span.file              = snapshot.ErrorFilePath().empty() ? snapshot.RootInput().path : snapshot.ErrorFilePath();

    DiagnosticPhase  phase = DiagnosticPhase::eInput;
    std::string_view id    = "ZRL0010";
    std::string      msg   = snapshot.ErrorMessage();

    switch (snapshot.ErrorKind())
    {
        case SourceSnapshotErrorKind::eUnstableWrite:
            id  = "ZRL0015";
            msg = msg.empty()
                    ? "Detected concurrent or partial write while snapshotting source file; retry on next stable revision"
                    : msg;
            break;
        case SourceSnapshotErrorKind::eFileTooLarge:
            id  = "ZRL0002";
            msg = msg.empty() ? "Source file exceeds configured byte limit" : msg;
            break;
        case SourceSnapshotErrorKind::eTotalBytesExceeded:
            id  = "ZRL0003";
            msg = msg.empty() ? "Aggregate source size exceeds configured byte limit" : msg;
            break;
        case SourceSnapshotErrorKind::eImportedFilesExceeded:
            phase = DiagnosticPhase::eImport;
            id    = "ZRL0005";
            msg   = msg.empty() ? "Imported file count exceeds configured limit" : msg;
            break;
        case SourceSnapshotErrorKind::eNestingDepthExceeded:
            phase = DiagnosticPhase::eImport;
            id    = "ZRL0008";
            msg   = msg.empty() ? "Import nesting depth exceeds configured limit" : msg;
            break;
        case SourceSnapshotErrorKind::eConflictingCanonicalPath:
            id  = "ZRL0017";
            msg = msg.empty() ? "Conflicting snapshot contents supplied for canonical file path" : msg;
            break;
        case SourceSnapshotErrorKind::eRootReadFailed:
        case SourceSnapshotErrorKind::eNone:
            if (snapshot.RootReadStatus() == SourceResolveStatus::eTooLarge)
            {
                id = "ZRL0002";
            }
            else if (snapshot.RootReadStatus() == SourceResolveStatus::eNotFound)
            {
                id = "ZRL0013";
            }
            else if (snapshot.RootReadStatus() == SourceResolveStatus::eInvalidPath)
            {
                id = "ZRL0014";
            }
            if (msg.empty())
            {
                msg = snapshot.RootReadError().empty() ? "Failed to read root source snapshot" : snapshot.RootReadError();
            }
            break;
    }

    sink.EmitError(phase, id, span, msg);
}

void MixRenderPort(FnvHasher& hasher, const rc::RenderPort& port, const rc::RenderFeatureRegistry& registry)
{
    hasher.MixName(port.name);
    hasher.MixName(registry.HostName(port.type));
    hasher.MixU64(static_cast<uint64_t>(port.type.hash_code()));
    hasher.MixU32(static_cast<uint32_t>(port.format));
}

void MixRenderParameter(FnvHasher& hasher, const rc::RenderParameter& param)
{
    hasher.MixName(param.name);
    hasher.MixVariant(param.value);
    hasher.MixBool(param.minimum.has_value());
    if (param.minimum.has_value())
    {
        hasher.MixDouble(*param.minimum);
    }
    hasher.MixBool(param.maximum.has_value());
    if (param.maximum.has_value())
    {
        hasher.MixDouble(*param.maximum);
    }
    hasher.MixName(param.exposed);
}

// Lightweight read-only view resolver for CreateFromMemory so we never copy file texts twice.
class MemorySpanResolver final : public SourceResolver
{
public:
    struct Entry
    {
        std::string      canonicalPath;
        std::string_view text;
    };

    bool AddOrVerify(std::string_view path, std::string_view text, std::string& outConflictPath)
    {
        bool              ok    = true;
        const std::string canon = m_pathHelper.CanonicalizePath(path);
        if (!canon.empty())
        {
            bool found = false;
            for (const Entry& existing : m_entries)
            {
                if (existing.canonicalPath == canon)
                {
                    found = true;
                    if (existing.text != text)
                    {
                        outConflictPath = canon;
                        ok              = false;
                    }
                    break;
                }
            }
            if (!found)
            {
                Entry entry;
                entry.canonicalPath = canon;
                entry.text          = text;
                m_entries.push_back(std::move(entry));
                m_pathHelper.AddFile(canon, std::string());
            }
        }
        return ok;
    }

    std::string CanonicalizePath(std::string_view path) const override
    {
        return m_pathHelper.CanonicalizePath(path);
    }

    SourceResolveResult ReadFile(std::string_view path, size_t maxBytes) const override
    {
        SourceResolveResult result;
        const std::string   canon = m_pathHelper.CanonicalizePath(path);
        result.canonicalPath      = canon;
        bool found                = false;
        for (const Entry& entry : m_entries)
        {
            if (entry.canonicalPath == canon)
            {
                found = true;
                if (entry.text.size() > maxBytes)
                {
                    result.status       = SourceResolveStatus::eTooLarge;
                    result.errorMessage = "Source file exceeds configured byte limit";
                }
                else
                {
                    result.status = SourceResolveStatus::eOk;
                    result.text.assign(entry.text.data(), entry.text.size());
                }
                break;
            }
        }
        if (!found)
        {
            result.status       = SourceResolveStatus::eNotFound;
            result.errorMessage = "File not found in memory snapshot inputs";
        }
        return result;
    }

    SourceResolveResult ResolveImport(std::string_view             declaringFile,
                                      std::string_view             importPath,
                                      std::span<const std::string> importRoots,
                                      size_t                       maxBytes) const override
    {
        // Use MemorySourceResolver only for path normalization/root-containment lookup (empty payload stored there).
        SourceResolveResult resolved = m_pathHelper.ResolveImport(declaringFile, importPath, importRoots, 0u);
        if (resolved.status == SourceResolveStatus::eOk)
        {
            resolved = ReadFile(resolved.canonicalPath, maxBytes);
        }
        return resolved;
    }

private:
    HeapVector<Entry>    m_entries;
    MemorySourceResolver m_pathHelper;
};
} // namespace

SourceSnapshot SourceSnapshot::CaptureFromFile(std::string_view      rootFilePath,
                                               const CompileOptions& options,
                                               bool                  verifyStableRead)
{
    SourceSnapshot           snapshot;
    FileSystemSourceResolver defaultResolver;
    const SourceResolver&    activeResolver = options.resolver != nullptr ? *options.resolver : defaultResolver;
    const CompileLimits&     limits         = options.limits;

    snapshot.m_importRoots                  = options.importRoots;

    const size_t              rootReadLimit = std::min(limits.maxFileBytes, limits.maxTotalBytes);
    const SourceResolveResult firstRead     = activeResolver.ReadFile(rootFilePath, rootReadLimit);
    snapshot.m_rootStatus                   = firstRead.status;
    snapshot.m_rootError                    = firstRead.errorMessage;
    snapshot.m_rootCanonicalPath = firstRead.canonicalPath.empty() ? std::string(rootFilePath) : firstRead.canonicalPath;

    if (firstRead.status != SourceResolveStatus::eOk)
    {
        if (firstRead.status == SourceResolveStatus::eTooLarge)
        {
            snapshot.m_errorKind    = limits.maxTotalBytes < limits.maxFileBytes ? SourceSnapshotErrorKind::eTotalBytesExceeded
                                                                                 : SourceSnapshotErrorKind::eFileTooLarge;
            snapshot.m_errorMessage = limits.maxTotalBytes < limits.maxFileBytes
                                        ? "Aggregate source size exceeds configured byte limit"
                                        : "Source file exceeds configured byte limit";
        }
        else
        {
            snapshot.m_errorKind    = SourceSnapshotErrorKind::eRootReadFailed;
            snapshot.m_errorMessage = firstRead.errorMessage;
        }
        snapshot.m_errorFile = snapshot.m_rootCanonicalPath;
    }
    else if (firstRead.text.size() > limits.maxTotalBytes)
    {
        snapshot.m_errorKind    = SourceSnapshotErrorKind::eTotalBytesExceeded;
        snapshot.m_errorFile    = snapshot.m_rootCanonicalPath;
        snapshot.m_errorMessage = "Aggregate source size exceeds configured byte limit";
    }
    else
    {
        bool stable = true;
        if (verifyStableRead)
        {
            const SourceResolveResult secondRead = activeResolver.ReadFile(rootFilePath, limits.maxFileBytes);
            if (secondRead.status != firstRead.status || secondRead.canonicalPath != firstRead.canonicalPath
                || secondRead.text != firstRead.text)
            {
                stable                  = false;
                snapshot.m_errorKind    = SourceSnapshotErrorKind::eUnstableWrite;
                snapshot.m_errorFile    = snapshot.m_rootCanonicalPath;
                snapshot.m_errorMessage = "Detected concurrent or partial write while reading root source file";
            }
        }

        if (stable)
        {
            SourceInput rootInput;
            rootInput.path = snapshot.m_rootCanonicalPath;
            rootInput.text = firstRead.text;
            snapshot       = CaptureFromInput(rootInput, options, verifyStableRead);
        }
    }

    if (snapshot.m_sourceHash == 0u)
    {
        snapshot.m_sourceHash = ComputeSnapshotSourceHash(
            snapshot.m_rootCanonicalPath, snapshot.m_rootStatus, snapshot.m_errorKind, snapshot.m_errorFile,
            std::span<const std::string>(snapshot.m_importRoots.data(), snapshot.m_importRoots.size()), snapshot.m_files,
            snapshot.m_importEdges);
    }

    return snapshot;
}

SourceSnapshot SourceSnapshot::CaptureFromInput(const SourceInput&    rootInput,
                                                const CompileOptions& options,
                                                bool                  verifyStableRead)
{
    SourceSnapshot           snapshot;
    FileSystemSourceResolver defaultResolver;
    const SourceResolver&    activeResolver = options.resolver != nullptr ? *options.resolver : defaultResolver;
    const CompileLimits&     limits         = options.limits;

    snapshot.m_importRoots                  = options.importRoots;

    std::string rootCanonical               = rootInput.path;
    if (!rootInput.path.empty())
    {
        const std::string resolved = activeResolver.CanonicalizePath(rootInput.path);
        if (!resolved.empty())
        {
            rootCanonical = resolved;
        }
    }

    snapshot.m_rootCanonicalPath = rootCanonical;
    snapshot.m_rootStatus        = SourceResolveStatus::eOk;

    if (rootInput.text.size() > limits.maxFileBytes)
    {
        snapshot.m_rootStatus   = SourceResolveStatus::eTooLarge;
        snapshot.m_rootError    = "Source file exceeds configured byte limit";
        snapshot.m_errorKind    = SourceSnapshotErrorKind::eFileTooLarge;
        snapshot.m_errorFile    = rootCanonical;
        snapshot.m_errorMessage = snapshot.m_rootError;
    }
    else if (rootInput.text.size() > limits.maxTotalBytes)
    {
        snapshot.m_errorKind    = SourceSnapshotErrorKind::eTotalBytesExceeded;
        snapshot.m_errorFile    = rootCanonical;
        snapshot.m_errorMessage = "Aggregate source size exceeds configured byte limit";
    }
    else
    {
        CapturedFile rootFile;
        rootFile.canonicalPath = rootCanonical;
        rootFile.contentHash   = HashSourceBytes(rootInput.text);
        rootFile.byteLength    = rootInput.text.size();
        rootFile.text          = rootInput.text;
        snapshot.m_files.push_back(std::move(rootFile));

        HeapVector<SnapshotQueueItem> queue;
        queue.push_back(SnapshotQueueItem{0u, 0u});

        size_t                             totalBytes    = snapshot.m_files[0].byteLength;
        uint32_t                           importedCount = 0u;
        const std::span<const std::string> roots(options.importRoots.data(), options.importRoots.size());

        for (size_t qIdx = 0u; qIdx < queue.size() && snapshot.m_errorKind == SourceSnapshotErrorKind::eNone; ++qIdx)
        {
            const size_t                  fileIndex      = queue[qIdx].fileIndex;
            const uint32_t                declaringDepth = queue[qIdx].depth;
            const std::string             declaringPath  = snapshot.m_files[fileIndex].canonicalPath;
            const HeapVector<std::string> imports = ExtractImportPaths(declaringPath, snapshot.m_files[fileIndex].text, limits);

            for (const std::string& importPath : imports)
            {
                if (declaringDepth >= limits.maxNestingDepth)
                {
                    snapshot.m_errorKind    = SourceSnapshotErrorKind::eNestingDepthExceeded;
                    snapshot.m_errorFile    = declaringPath;
                    snapshot.m_errorMessage = "Import nesting depth exceeds configured limit";
                    break;
                }

                const size_t remainingTotal  = totalBytes <= limits.maxTotalBytes ? (limits.maxTotalBytes - totalBytes) : 0u;
                const size_t importReadLimit = std::min(limits.maxFileBytes, remainingTotal);
                const SourceResolveResult firstRead =
                    activeResolver.ResolveImport(declaringPath, importPath, roots, importReadLimit);

                if (firstRead.status == SourceResolveStatus::eOk && verifyStableRead)
                {
                    const SourceResolveResult secondRead =
                        activeResolver.ResolveImport(declaringPath, importPath, roots, importReadLimit);
                    if (secondRead.status != firstRead.status || secondRead.canonicalPath != firstRead.canonicalPath
                        || secondRead.text != firstRead.text)
                    {
                        snapshot.m_errorKind    = SourceSnapshotErrorKind::eUnstableWrite;
                        snapshot.m_errorFile    = firstRead.canonicalPath.empty() ? importPath : firstRead.canonicalPath;
                        snapshot.m_errorMessage = "Detected concurrent or partial write while snapshotting imported file";
                        break;
                    }
                }

                if (firstRead.status == SourceResolveStatus::eTooLarge)
                {
                    // Allow diamond re-import of an already captured file even when remainingTotal is small.
                    const size_t existingIndex = FindCapturedFileIndex(snapshot.m_files, firstRead.canonicalPath);
                    if (existingIndex != static_cast<size_t>(-1))
                    {
                        CapturedImportEdge edge;
                        edge.declaringCanonical = declaringPath;
                        edge.importPath         = importPath;
                        edge.status             = SourceResolveStatus::eOk;
                        edge.resolvedCanonical  = firstRead.canonicalPath;
                        snapshot.m_importEdges.push_back(std::move(edge));
                        continue;
                    }
                    const bool totalBound = remainingTotal < limits.maxFileBytes;
                    snapshot.m_errorKind =
                        totalBound ? SourceSnapshotErrorKind::eTotalBytesExceeded : SourceSnapshotErrorKind::eFileTooLarge;
                    snapshot.m_errorFile    = firstRead.canonicalPath.empty() ? importPath : firstRead.canonicalPath;
                    snapshot.m_errorMessage = totalBound
                                                ? "Aggregate source size exceeds configured byte limit"
                                                : (firstRead.errorMessage.empty() ? "Source file exceeds configured byte limit"
                                                                                  : firstRead.errorMessage);
                    break;
                }

                if (firstRead.status == SourceResolveStatus::eOk)
                {
                    const size_t existingIndex = FindCapturedFileIndex(snapshot.m_files, firstRead.canonicalPath);
                    if (existingIndex != static_cast<size_t>(-1))
                    {
                        if (snapshot.m_files[existingIndex].text != firstRead.text)
                        {
                            snapshot.m_errorKind    = SourceSnapshotErrorKind::eConflictingCanonicalPath;
                            snapshot.m_errorFile    = firstRead.canonicalPath;
                            snapshot.m_errorMessage = "Conflicting contents observed for canonical file path during snapshot";
                            break;
                        }
                    }
                    else
                    {
                        if (importedCount >= limits.maxImportedFiles)
                        {
                            snapshot.m_errorKind    = SourceSnapshotErrorKind::eImportedFilesExceeded;
                            snapshot.m_errorFile    = firstRead.canonicalPath;
                            snapshot.m_errorMessage = "Imported file count exceeds configured limit";
                            break;
                        }
                        if (totalBytes > limits.maxTotalBytes || firstRead.text.size() > limits.maxTotalBytes - totalBytes)
                        {
                            snapshot.m_errorKind    = SourceSnapshotErrorKind::eTotalBytesExceeded;
                            snapshot.m_errorFile    = firstRead.canonicalPath;
                            snapshot.m_errorMessage = "Aggregate source size exceeds configured byte limit";
                            break;
                        }

                        ++importedCount;
                        totalBytes                += firstRead.text.size();

                        const size_t newFileIndex  = snapshot.m_files.size();
                        CapturedFile file;
                        file.canonicalPath = firstRead.canonicalPath;
                        file.contentHash   = HashSourceBytes(firstRead.text);
                        file.byteLength    = firstRead.text.size();
                        file.text          = firstRead.text;
                        snapshot.m_files.push_back(std::move(file));
                        queue.push_back(SnapshotQueueItem{newFileIndex, declaringDepth + 1u});
                    }
                }

                CapturedImportEdge edge;
                edge.declaringCanonical = declaringPath;
                edge.importPath         = importPath;
                edge.status             = firstRead.status;
                edge.resolvedCanonical  = firstRead.canonicalPath;
                edge.errorMessage       = firstRead.errorMessage;
                snapshot.m_importEdges.push_back(std::move(edge));
            }
        }
    }

    snapshot.m_sourceHash = ComputeSnapshotSourceHash(
        snapshot.m_rootCanonicalPath, snapshot.m_rootStatus, snapshot.m_errorKind, snapshot.m_errorFile,
        std::span<const std::string>(snapshot.m_importRoots.data(), snapshot.m_importRoots.size()), snapshot.m_files,
        snapshot.m_importEdges);
    return snapshot;
}

SourceSnapshot SourceSnapshot::CreateFromMemory(const SourceInput&           rootInput,
                                                std::span<const SourceInput> importedFiles,
                                                std::span<const std::string> importRoots,
                                                const CompileLimits&         limits)
{
    SourceSnapshot     snapshot;
    MemorySpanResolver memResolver;
    std::string        conflictPath;
    bool               noConflicts = true;

    if (!rootInput.path.empty())
    {
        noConflicts = memResolver.AddOrVerify(rootInput.path, rootInput.text, conflictPath);
    }
    for (size_t i = 0u; noConflicts && i < importedFiles.size(); ++i)
    {
        if (!importedFiles[i].path.empty())
        {
            noConflicts = memResolver.AddOrVerify(importedFiles[i].path, importedFiles[i].text, conflictPath);
        }
    }

    if (!noConflicts)
    {
        snapshot.m_rootCanonicalPath = memResolver.CanonicalizePath(rootInput.path);
        snapshot.m_rootStatus        = SourceResolveStatus::eOk;
        snapshot.m_errorKind         = SourceSnapshotErrorKind::eConflictingCanonicalPath;
        snapshot.m_errorFile         = conflictPath;
        snapshot.m_errorMessage      = "Conflicting contents supplied for canonical path '" + conflictPath + "'";
        for (const std::string& root : importRoots)
        {
            snapshot.m_importRoots.push_back(root);
        }
        snapshot.m_sourceHash = ComputeSnapshotSourceHash(
            snapshot.m_rootCanonicalPath, snapshot.m_rootStatus, snapshot.m_errorKind, snapshot.m_errorFile,
            std::span<const std::string>(snapshot.m_importRoots.data(), snapshot.m_importRoots.size()), snapshot.m_files,
            snapshot.m_importEdges);
    }
    else
    {
        CompileOptions opts;
        opts.resolver = &memResolver;
        opts.limits   = limits;
        for (const std::string& root : importRoots)
        {
            opts.importRoots.push_back(root);
        }
        snapshot = CaptureFromInput(rootInput, opts, false);
    }

    return snapshot;
}

bool SourceSnapshot::IsValid() const
{
    return m_rootStatus == SourceResolveStatus::eOk && m_errorKind == SourceSnapshotErrorKind::eNone;
}

bool SourceSnapshot::HasUnstableWrite() const
{
    return m_errorKind == SourceSnapshotErrorKind::eUnstableWrite;
}

SourceSnapshotErrorKind SourceSnapshot::ErrorKind() const
{
    return m_errorKind;
}

const std::string& SourceSnapshot::ErrorFilePath() const
{
    return m_errorFile;
}

const std::string& SourceSnapshot::ErrorMessage() const
{
    return m_errorMessage;
}

const std::string& SourceSnapshot::UnstableFilePath() const
{
    static const std::string kEmpty;
    return m_errorKind == SourceSnapshotErrorKind::eUnstableWrite ? m_errorFile : kEmpty;
}

SourceResolveStatus SourceSnapshot::RootReadStatus() const
{
    return m_rootStatus;
}

const std::string& SourceSnapshot::RootReadError() const
{
    return m_rootError;
}

SourceInput SourceSnapshot::RootInput() const
{
    SourceInput input;
    input.path = m_rootCanonicalPath;
    if (!m_files.empty() && m_files[0].canonicalPath == m_rootCanonicalPath)
    {
        input.text = m_files[0].text;
    }
    return input;
}

std::span<const std::string> SourceSnapshot::ImportRoots() const
{
    return std::span<const std::string>(m_importRoots.data(), m_importRoots.size());
}

std::span<const SourceSnapshot::CapturedFile> SourceSnapshot::Files() const
{
    return std::span<const CapturedFile>(m_files.data(), m_files.size());
}

HeapVector<SourceDependencyDigest> SourceSnapshot::DependencyDigests() const
{
    HeapVector<SourceDependencyDigest> digests;
    digests.reserve(m_files.size());
    for (const CapturedFile& file : m_files)
    {
        SourceDependencyDigest digest;
        digest.canonicalPath = file.canonicalPath;
        digest.contentHash   = file.contentHash;
        digest.byteLength    = file.byteLength;
        digests.push_back(std::move(digest));
    }
    return digests;
}

uint64_t SourceSnapshot::SourceHash() const
{
    return m_sourceHash;
}

const SourceSnapshot::CapturedFile* SourceSnapshot::FindCapturedFile(std::string_view canonicalPath) const
{
    const CapturedFile* found = nullptr;
    for (const CapturedFile& file : m_files)
    {
        if (file.canonicalPath == canonicalPath)
        {
            found = &file;
            break;
        }
    }
    return found;
}

std::string SourceSnapshot::CanonicalizePath(std::string_view path) const
{
    std::string result;
    if (FindCapturedFile(path) != nullptr)
    {
        result = std::string(path);
    }
    else
    {
        MemorySourceResolver pathNormalizer;
        result = pathNormalizer.CanonicalizePath(path);
    }
    return result;
}

SourceResolveResult SourceSnapshot::ReadFile(std::string_view path, size_t maxBytes) const
{
    SourceResolveResult result;
    const CapturedFile* captured = FindCapturedFile(path);
    if (captured == nullptr)
    {
        MemorySourceResolver pathNormalizer;
        const std::string    canon = pathNormalizer.CanonicalizePath(path);
        captured                   = FindCapturedFile(canon);
        result.canonicalPath       = canon;
    }
    if (captured != nullptr)
    {
        result.canonicalPath = captured->canonicalPath;
        if (captured->text.size() > maxBytes)
        {
            result.status       = SourceResolveStatus::eTooLarge;
            result.errorMessage = "Source file exceeds configured byte limit";
        }
        else
        {
            result.status = SourceResolveStatus::eOk;
            result.text   = captured->text;
        }
    }
    else
    {
        result.status       = SourceResolveStatus::eNotFound;
        result.errorMessage = "File not present in source snapshot";
    }
    return result;
}

SourceResolveResult SourceSnapshot::ResolveImport(std::string_view             declaringFile,
                                                  std::string_view             importPath,
                                                  std::span<const std::string> importRoots,
                                                  size_t                       maxBytes) const
{
    SourceResolveResult result;
    bool                matchedEdge = false;

    for (const CapturedImportEdge& edge : m_importEdges)
    {
        if (edge.declaringCanonical == declaringFile && edge.importPath == importPath)
        {
            matchedEdge          = true;
            result.status        = edge.status;
            result.canonicalPath = edge.resolvedCanonical;
            result.errorMessage  = edge.errorMessage;
            if (edge.status == SourceResolveStatus::eOk)
            {
                const CapturedFile* captured = FindCapturedFile(edge.resolvedCanonical);
                if (captured == nullptr)
                {
                    result.status       = SourceResolveStatus::eNotFound;
                    result.errorMessage = "Captured import content unavailable in snapshot";
                }
                else if (captured->text.size() > maxBytes)
                {
                    result.status       = SourceResolveStatus::eTooLarge;
                    result.errorMessage = "Source file exceeds configured byte limit";
                }
                else
                {
                    result.text = captured->text;
                }
            }
            break;
        }
    }

    if (!matchedEdge)
    {
        (void)importRoots;
        result.status       = SourceResolveStatus::eNotFound;
        result.errorMessage = "Import path was not captured in source snapshot";
    }

    return result;
}

uint64_t ComputeCompileLimitsHash(const CompileLimits& limits)
{
    FnvHasher hasher;
    hasher.MixString("zrl.compile.limits.v1");
    hasher.MixU64(static_cast<uint64_t>(limits.maxFileBytes));
    hasher.MixU64(static_cast<uint64_t>(limits.maxTotalBytes));
    hasher.MixU32(limits.maxImportedFiles);
    hasher.MixU32(limits.maxTokensPerFile);
    hasher.MixU64(static_cast<uint64_t>(limits.maxIdentifierBytes));
    hasher.MixU32(limits.maxNestingDepth);
    hasher.MixU32(limits.maxSubgraphDepth);
    hasher.MixU32(limits.maxExpandedSteps);
    hasher.MixU32(limits.maxSlots);
    hasher.MixU32(limits.maxResourcesPerFeature);
    hasher.MixU32(limits.maxDiagnostics);
    return hasher.state;
}

uint64_t ComputeHostContractHash(const HostContract& host)
{
    FnvHasher hasher;
    hasher.MixString("zrl.host.contract.v1");
    hasher.MixU64(host.contractRevision);
    hasher.MixBool(host.requireProgramContracts);
    hasher.MixBool(host.allowHistoryReuse);
    hasher.MixString(host.serviceIdentity);
    hasher.MixU32(static_cast<uint32_t>(host.historyMode));
    hasher.MixU64(host.historyPolicy.policyRevision);
    hasher.MixBool(static_cast<bool>(host.historyPolicy.allocateTexture));
    hasher.MixBool(static_cast<bool>(host.historyPolicy.captureRetirement));
    hasher.MixBool(static_cast<bool>(host.historyPolicy.isRetired));
    hasher.MixBool(static_cast<bool>(host.historyPolicy.retireTexture));
    hasher.MixBool(static_cast<bool>(host.historyPolicy.registerHostManagedUpdate));
    hasher.MixBool(static_cast<bool>(host.resolveShader));
    hasher.MixBool(static_cast<bool>(host.resolveSampler));
    hasher.MixBool(static_cast<bool>(host.queryGpuInfo));

    hasher.MixBool(host.deviceLimits.has_value());
    if (host.deviceLimits.has_value())
    {
        const DeviceLimits& lim = *host.deviceLimits;
        hasher.MixU32(lim.maxComputeWorkGroupSize[0]);
        hasher.MixU32(lim.maxComputeWorkGroupSize[1]);
        hasher.MixU32(lim.maxComputeWorkGroupSize[2]);
        hasher.MixU32(lim.maxComputeWorkGroupInvocations);
        hasher.MixU32(lim.maxComputeWorkGroupCount[0]);
        hasher.MixU32(lim.maxComputeWorkGroupCount[1]);
        hasher.MixU32(lim.maxComputeWorkGroupCount[2]);
        hasher.MixU32(lim.maxStorageBufferRange);
        hasher.MixU32(lim.maxColorAttachments);
        hasher.MixU32(lim.maxBoundDescriptorSets);
        hasher.MixU32(lim.maxTextureDimension2D);
    }

    HeapVector<std::string> sortedSamplers = host.samplers;
    std::sort(sortedSamplers.begin(), sortedSamplers.end());
    hasher.MixU64(static_cast<uint64_t>(sortedSamplers.size()));
    for (const std::string& sampler : sortedSamplers)
    {
        hasher.MixString(sampler);
    }

    HeapVector<size_t> programOrder;
    programOrder.reserve(host.programs.size());
    for (size_t i = 0u; i < host.programs.size(); ++i)
    {
        programOrder.push_back(i);
    }
    std::sort(programOrder.begin(), programOrder.end(),
              [&host](size_t lhs, size_t rhs) { return host.programs[lhs].name < host.programs[rhs].name; });

    hasher.MixU64(static_cast<uint64_t>(programOrder.size()));
    for (const size_t idx : programOrder)
    {
        const ProgramContract& prog = host.programs[idx];
        hasher.MixString(prog.name);
        hasher.MixU64(static_cast<uint64_t>(int64_t(prog.stages)));
        hasher.MixU32(static_cast<uint32_t>(prog.dispatchDomain));
        hasher.MixU32(prog.workgroupSize[0]);
        hasher.MixU32(prog.workgroupSize[1]);
        hasher.MixU32(prog.workgroupSize[2]);
        hasher.MixBool(prog.boundsChecked);
        hasher.MixBool(prog.guaranteesFullRasterCoverage);
        hasher.MixString(prog.elementCountBinding);
        hasher.MixBool(prog.hasVertexInputs);
        hasher.MixBool(prog.hasColorOutputInfo);
        hasher.MixU64(prog.revision);

        hasher.MixU64(static_cast<uint64_t>(prog.colorOutputs.size()));
        for (const ProgramColorOutputContract& out : prog.colorOutputs)
        {
            hasher.MixU32(out.location);
            hasher.MixU32(static_cast<uint32_t>(out.type));
        }

        HeapVector<size_t> bindingOrder;
        bindingOrder.reserve(prog.bindings.size());
        for (size_t b = 0u; b < prog.bindings.size(); ++b)
        {
            bindingOrder.push_back(b);
        }
        std::sort(bindingOrder.begin(), bindingOrder.end(),
                  [&prog](size_t lhs, size_t rhs) { return prog.bindings[lhs].name < prog.bindings[rhs].name; });

        hasher.MixU64(static_cast<uint64_t>(bindingOrder.size()));
        for (const size_t bIdx : bindingOrder)
        {
            const ProgramBindingContract& bind = prog.bindings[bIdx];
            hasher.MixString(bind.name);
            hasher.MixU32(static_cast<uint32_t>(bind.kind));
            hasher.MixBool(bind.readable);
            hasher.MixBool(bind.writable);
            hasher.MixBool(bind.combinedSampler);
            hasher.MixU32(bind.valueByteSize);
            hasher.MixU32(static_cast<uint32_t>(bind.valueScalarKind));
            hasher.MixU32(bind.elementByteSize);
            hasher.MixU32(static_cast<uint32_t>(bind.storageImageFormat));
            hasher.MixU32(bind.arraySize);
        }
    }

    return hasher.state;
}

uint64_t ComputeRegistryHash(const rc::RenderFeatureRegistry& registry)
{
    FnvHasher                                    hasher;
    const std::span<const rc::RenderFeatureType> types = registry.Types();
    hasher.MixString("zrl.registry.v1");
    hasher.MixU64(static_cast<uint64_t>(types.size()));

    HeapVector<size_t> typeOrder;
    typeOrder.reserve(types.size());
    for (size_t i = 0u; i < types.size(); ++i)
    {
        typeOrder.push_back(i);
    }
    std::sort(typeOrder.begin(), typeOrder.end(), [&types](size_t lhs, size_t rhs) {
        return std::string_view(types[lhs].name) < std::string_view(types[rhs].name);
    });

    for (const size_t idx : typeOrder)
    {
        const rc::RenderFeatureType& type = types[idx];
        hasher.MixName(type.name);
        hasher.MixBool(type.allowCulling);
        hasher.MixName(type.historyKey);

        hasher.MixU64(static_cast<uint64_t>(type.inputs.size()));
        for (const rc::RenderPort& port : type.inputs)
        {
            MixRenderPort(hasher, port, registry);
        }

        hasher.MixU64(static_cast<uint64_t>(type.outputs.size()));
        for (const rc::RenderPort& port : type.outputs)
        {
            MixRenderPort(hasher, port, registry);
        }

        hasher.MixU64(static_cast<uint64_t>(type.defaults.size()));
        for (const rc::RenderParameter& param : type.defaults)
        {
            MixRenderParameter(hasher, param);
        }

        hasher.MixU64(static_cast<uint64_t>(type.capabilities.size()));
        for (const NameID cap : type.capabilities)
        {
            hasher.MixName(cap);
        }
    }

    return hasher.state;
}

uint64_t ComputeCapabilitiesHash(std::span<const NameID> availableCapabilities)
{
    HeapVector<std::string_view> names;
    names.reserve(availableCapabilities.size());
    for (const NameID cap : availableCapabilities)
    {
        if (!cap.IsNone())
        {
            names.push_back(std::string_view(cap.CStr()));
        }
    }
    std::sort(names.begin(), names.end());

    FnvHasher hasher;
    hasher.MixString("zrl.capabilities.v1");
    hasher.MixU64(static_cast<uint64_t>(names.size()));
    for (const std::string_view name : names)
    {
        hasher.MixString(name);
    }
    return hasher.state;
}

ReloadFingerprint ComputeReloadFingerprint(const SourceSnapshot&            snapshot,
                                           const rc::RenderFeatureRegistry& hostRegistry,
                                           std::span<const NameID>          availableCapabilities,
                                           const CompileOptions&            options)
{
    FnvHasher srcHasher;
    srcHasher.MixU64(snapshot.SourceHash());
    srcHasher.MixString(options.entryPipeline);
    srcHasher.MixBool(options.syntaxOnly);
    srcHasher.MixU64(static_cast<uint64_t>(options.importRoots.size()));
    for (const std::string& root : options.importRoots)
    {
        srcHasher.MixString(root);
    }

    ReloadFingerprint fp;
    fp.sourceHash       = srcHasher.state;
    fp.limitsHash       = ComputeCompileLimitsHash(options.limits);
    fp.hostContractHash = ComputeHostContractHash(options.host);
    fp.registryHash     = ComputeRegistryHash(hostRegistry);
    fp.capabilitiesHash = ComputeCapabilitiesHash(availableCapabilities);

    FnvHasher combined;
    combined.MixU64(fp.sourceHash);
    combined.MixU64(fp.limitsHash);
    combined.MixU64(fp.hostContractHash);
    combined.MixU64(fp.registryHash);
    combined.MixU64(fp.capabilitiesHash);
    fp.combinedHash = combined.state;
    return fp;
}

ReloadCandidate BuildReloadCandidate(const ReloadBuildRequest& request)
{
    ReloadCandidate out;
    out.coordinatorId         = request.coordinatorId;
    out.revision              = request.revision;
    out.fingerprint           = request.fingerprint;
    out.availableCapabilities = request.availableCapabilities;

    const std::span<const std::string> optRoots(request.options.importRoots.data(), request.options.importRoots.size());

    if (request.options.syntaxOnly)
    {
        detail::DiagnosticSink sink(out.compileResult.diagnostics, request.options.limits.maxDiagnostics);
        SourceSpan             span;
        span.file = request.snapshot.RootInput().path;
        sink.EmitError(DiagnosticPhase::eInput, "ZRL0016", span,
                       "Reload candidate builds require full compilation; syntaxOnly is not supported for reload");
        out.compileResult.syntaxOnly           = true;
        out.compileResult.diagnosticsTruncated = sink.IsTruncated();
        out.compileResult.status               = CompileStatus::eFailed;
    }
    else if (!request.snapshot.IsValid())
    {
        detail::DiagnosticSink sink(out.compileResult.diagnostics, request.options.limits.maxDiagnostics);
        EmitSnapshotError(request.snapshot, sink);
        out.compileResult.diagnosticsTruncated = sink.IsTruncated();
        out.compileResult.status               = CompileStatus::eFailed;
        out.compileResult.dependencyDigests    = request.snapshot.DependencyDigests();
    }
    else if (!ImportRootsMatch(request.snapshot.ImportRoots(), optRoots))
    {
        detail::DiagnosticSink sink(out.compileResult.diagnostics, request.options.limits.maxDiagnostics);
        SourceSpan             span;
        span.file = request.snapshot.RootInput().path;
        sink.EmitError(DiagnosticPhase::eInput, "ZRL0018", span,
                       "CompileOptions::importRoots does not match the import roots captured by SourceSnapshot");
        out.compileResult.diagnosticsTruncated = sink.IsTruncated();
        out.compileResult.status               = CompileStatus::eFailed;
        out.compileResult.dependencyDigests    = request.snapshot.DependencyDigests();
    }
    else
    {
        CompileOptions effectiveOptions = request.options;
        effectiveOptions.resolver       = &request.snapshot;

        Compiler compiler;
        out.compileResult = compiler.Compile(
            request.snapshot.RootInput(), request.hostRegistry,
            std::span<const NameID>(request.availableCapabilities.data(), request.availableCapabilities.size()),
            effectiveOptions);
    }

    return out;
}

ReloadCoordinator::ReloadCoordinator() : m_coordinatorId(gNextCoordinatorId.fetch_add(1u)) {}

ReloadBuildRequest ReloadCoordinator::BeginRequest(SourceSnapshot                   snapshot,
                                                   const rc::RenderFeatureRegistry& hostRegistry,
                                                   std::span<const NameID>          availableCapabilities,
                                                   const CompileOptions&            options)
{
    ReloadBuildRequest request;
    ReloadCandidate    retiredPending;

    const ReloadFingerprint fp = ComputeReloadFingerprint(snapshot, hostRegistry, availableCapabilities, options);

    bool allowed               = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_installing)
        {
            allowed = true;
            ++m_latestRequestedRevision;
            request.coordinatorId        = m_coordinatorId;
            request.revision             = m_latestRequestedRevision;
            m_latestRevisionSettled      = false;
            m_latestRequestedFingerprint = fp;
            m_hasRequestedFingerprint    = true;
            m_expectedHostContractHash   = fp.hostContractHash;
            m_hasExpectedHostContract    = true;
            if (m_hasPendingCandidate)
            {
                retiredPending        = std::move(m_pendingCandidate);
                m_hasPendingCandidate = false;
            }
        }
    }
    // Any superseded pending candidate (and its factory closures) is destroyed outside m_mutex.

    if (allowed)
    {
        request.snapshot     = std::move(snapshot);
        request.hostRegistry = hostRegistry;
        request.availableCapabilities.reserve(availableCapabilities.size());
        for (const NameID cap : availableCapabilities)
        {
            request.availableCapabilities.push_back(cap);
        }
        request.options          = options;
        request.options.resolver = nullptr; // BuildReloadCandidate always binds request.snapshot.
        request.fingerprint      = fp;
    }

    return request;
}

bool ReloadCoordinator::NotifyHostContractChanged(const HostContract& host)
{
    const uint64_t  newHash = ComputeHostContractHash(host);
    ReloadCandidate retiredPending;
    bool            applied = false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_installing)
        {
            applied                    = true;
            m_expectedHostContractHash = newHash;
            m_hasExpectedHostContract  = true;
            if (m_hasPendingCandidate && m_pendingCandidate.fingerprint.hostContractHash != m_expectedHostContractHash)
            {
                retiredPending        = std::move(m_pendingCandidate);
                m_hasPendingCandidate = false;
            }
        }
    }
    // Retired candidate destroyed outside m_mutex.
    return applied;
}

bool ReloadCoordinator::HasInputsChanged(const SourceSnapshot&            snapshot,
                                         const rc::RenderFeatureRegistry& hostRegistry,
                                         std::span<const NameID>          availableCapabilities,
                                         const CompileOptions&            options) const
{
    const ReloadFingerprint     fp = ComputeReloadFingerprint(snapshot, hostRegistry, availableCapabilities, options);
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_hasRequestedFingerprint || (fp != m_latestRequestedFingerprint);
}

ReloadSubmitResult ReloadCoordinator::SubmitCandidate(ReloadCandidate&& candidate)
{
    ReloadSubmitResult result;
    result.revision = candidate.revision;

    // Move incoming candidate into a local owned outside m_mutex so discarded/replaced factories
    // are never destroyed while holding m_mutex.
    ReloadCandidate incoming = std::move(candidate);
    ReloadCandidate retiredPending;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        result.activeRevision          = m_activeRevision;
        result.latestRequestedRevision = m_latestRequestedRevision;

        const bool validOwnerAndRange  = incoming.coordinatorId == m_coordinatorId && m_latestRequestedRevision != 0u
                                      && incoming.revision != 0u && incoming.revision <= m_latestRequestedRevision;

        if (!validOwnerAndRange)
        {
            result.status = ReloadSubmitStatus::eRejectedInvalidRequest;
        }
        else if (incoming.revision < m_latestRequestedRevision)
        {
            result.status = ReloadSubmitStatus::eDiscardedStale;
        }
        else if (incoming.fingerprint != m_latestRequestedFingerprint)
        {
            result.status = ReloadSubmitStatus::eRejectedInvalidRequest;
        }
        else if (m_latestRevisionSettled || m_installing || incoming.revision <= m_activeRevision)
        {
            result.status = ReloadSubmitStatus::eRejectedDuplicate;
        }
        else if (m_hasExpectedHostContract && incoming.fingerprint.hostContractHash != m_expectedHostContractHash)
        {
            m_latestRevisionSettled = true;
            if (incoming.revision > m_latestCompletedRevision)
            {
                m_latestCompletedRevision = incoming.revision;
            }
            result.status = ReloadSubmitStatus::eDiscardedContractMismatch;
        }
        else if (incoming.compileResult.syntaxOnly || !incoming.compileResult.Succeeded())
        {
            m_latestRevisionSettled = true;
            if (incoming.revision > m_latestCompletedRevision)
            {
                m_latestCompletedRevision = incoming.revision;
            }
            m_lastFailedRevision = incoming.revision;
            if (incoming.compileResult.syntaxOnly && incoming.compileResult.diagnostics.empty())
            {
                Diagnostic diag;
                diag.phase    = DiagnosticPhase::eInput;
                diag.severity = DiagnosticSeverity::eError;
                diag.id       = "ZRL0016";
                diag.message  = "Syntax-only compile result cannot be installed by ReloadCoordinator";
                result.diagnostics.push_back(diag);
                m_lastFailureDiagnostics.clear();
                m_lastFailureDiagnostics.push_back(std::move(diag));
            }
            else
            {
                result.diagnostics       = incoming.compileResult.diagnostics;
                m_lastFailureDiagnostics = std::move(incoming.compileResult.diagnostics);
            }
            if (m_hasPendingCandidate)
            {
                retiredPending        = std::move(m_pendingCandidate);
                m_hasPendingCandidate = false;
            }
            result.status = ReloadSubmitStatus::eCompileFailed;
        }
        else
        {
            m_latestRevisionSettled = true;
            if (incoming.revision > m_latestCompletedRevision)
            {
                m_latestCompletedRevision = incoming.revision;
            }
            if (m_hasPendingCandidate)
            {
                retiredPending = std::move(m_pendingCandidate);
            }
            m_pendingCandidate    = std::move(incoming);
            m_hasPendingCandidate = true;
            result.status         = ReloadSubmitStatus::eQueuedForInstall;
        }
    }

    return result;
}

ReloadInstallResult ReloadCoordinator::InstallAtFrameBoundary(rc::Renderer& renderer)
{
    const ApplyCallback applier = [&renderer](const rc::RenderPipeline& pipeline, std::span<const NameID> capabilities,
                                              std::string& outError, rc::RenderDiagnostic& outDiagnostic) -> bool {
        const bool ok = renderer.Configure(pipeline, capabilities);
        if (!ok)
        {
            outError      = renderer.GetError();
            outDiagnostic = renderer.GetDiagnostic();
        }
        return ok;
    };
    return InstallWithCustomApplier(applier);
}

ReloadInstallResult ReloadCoordinator::InstallWithCustomApplier(const ApplyCallback& applier)
{
    ReloadInstallResult result;
    ReloadCandidate     candidate;
    ReloadCandidate     discardedPending;
    rc::RenderPipeline  retiredActivePipeline;
    bool                hasCandidate = false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        result.activeRevision = m_activeRevision;
        if (m_installing)
        {
            result.status = ReloadInstallStatus::eReentrantCallRejected;
        }
        else if (!m_hasPendingCandidate)
        {
            result.status = ReloadInstallStatus::eNoPendingCandidate;
        }
        else if (m_pendingCandidate.revision < m_latestRequestedRevision || m_pendingCandidate.revision <= m_activeRevision)
        {
            result.status         = ReloadInstallStatus::eDiscardedStale;
            discardedPending      = std::move(m_pendingCandidate);
            m_hasPendingCandidate = false;
        }
        else if (m_hasExpectedHostContract && m_pendingCandidate.fingerprint.hostContractHash != m_expectedHostContractHash)
        {
            result.status         = ReloadInstallStatus::eDiscardedContractMismatch;
            discardedPending      = std::move(m_pendingCandidate);
            m_hasPendingCandidate = false;
        }
        else
        {
            candidate             = std::move(m_pendingCandidate);
            m_hasPendingCandidate = false;
            m_installing          = true;
            hasCandidate          = true;
        }
    }

    if (hasCandidate)
    {
        std::string          applyError;
        rc::RenderDiagnostic applyDiag;
        const bool           installed =
            applier
            && applier(candidate.compileResult.candidate,
                       std::span<const NameID>(candidate.availableCapabilities.data(), candidate.availableCapabilities.size()),
                       applyError, applyDiag);

        if (installed)
        {
            // Owner-thread-only active pipeline swap runs OUTSIDE m_mutex so old factories/deleters never run locked.
            retiredActivePipeline = std::move(m_activePipeline);
            m_activePipeline      = std::move(candidate.compileResult.candidate);
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_installing = false;
            if (installed)
            {
                m_activeRevision         = candidate.revision;
                m_activeFingerprint      = candidate.fingerprint;
                m_activeDependencies     = std::move(candidate.compileResult.dependencies);
                m_activeRequiredPrograms = std::move(candidate.compileResult.requiredPrograms);
                m_hasActive              = true;

                result.status            = ReloadInstallStatus::eInstalled;
                result.installedRevision = m_activeRevision;
                result.activeRevision    = m_activeRevision;
            }
            else
            {
                m_lastFailedRevision      = candidate.revision;
                result.status             = ReloadInstallStatus::eConfigureFailed;
                result.activeRevision     = m_activeRevision;
                result.errorMessage       = std::move(applyError);
                result.rendererDiagnostic = std::move(applyDiag);
            }
        }
    }

    return result;
}

uint64_t ReloadCoordinator::CoordinatorId() const
{
    return m_coordinatorId;
}

bool ReloadCoordinator::HasActivePipeline() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_hasActive;
}

bool ReloadCoordinator::HasPendingCandidate() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_hasPendingCandidate;
}

uint64_t ReloadCoordinator::ActiveRevision() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeRevision;
}

uint64_t ReloadCoordinator::LatestRequestedRevision() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_latestRequestedRevision;
}

uint64_t ReloadCoordinator::LatestCompletedRevision() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_latestCompletedRevision;
}

uint64_t ReloadCoordinator::LastFailedRevision() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastFailedRevision;
}

ReloadFingerprint ReloadCoordinator::ActiveFingerprint() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeFingerprint;
}

rc::RenderPipeline ReloadCoordinator::CopyActivePipeline() const
{
    return m_activePipeline;
}

HeapVector<std::string> ReloadCoordinator::ActiveDependencies() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeDependencies;
}

HeapVector<std::string> ReloadCoordinator::ActiveRequiredPrograms() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeRequiredPrograms;
}

HeapVector<Diagnostic> ReloadCoordinator::LastFailureDiagnostics() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastFailureDiagnostics;
}
} // namespace zen::zrl
