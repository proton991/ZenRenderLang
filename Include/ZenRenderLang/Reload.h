#pragma once

#include "ZenRenderLang/Compiler.h"
#include "ZenRender/Renderer/Renderer.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

namespace zen::zrl
{
// Combined fingerprint over source snapshots, entry/import/limits options, host/shader contracts,
// host feature/host-type registry, and available device capabilities.
// Note: registryHash is process-local (hashes std::type_index::hash_code() and registered feature
// signatures). Host-type-only registrations and runtime callback swaps cannot be introspected by value;
// callers MUST bump HostContract::contractRevision (and ProgramContract::revision / policyRevision)
// when changing host-only types or runtime callbacks.
struct ReloadFingerprint
{
    uint64_t sourceHash{0u};
    uint64_t limitsHash{0u};
    uint64_t hostContractHash{0u};
    uint64_t registryHash{0u};
    uint64_t capabilitiesHash{0u};
    uint64_t combinedHash{0u};

    bool operator==(const ReloadFingerprint& other) const
    {
        return sourceHash == other.sourceHash && limitsHash == other.limitsHash && hostContractHash == other.hostContractHash
            && registryHash == other.registryHash && capabilitiesHash == other.capabilitiesHash
            && combinedHash == other.combinedHash;
    }

    bool operator!=(const ReloadFingerprint& other) const
    {
        return !(*this == other);
    }
};

enum class SourceSnapshotErrorKind : uint8_t
{
    eNone = 0,
    eRootReadFailed,
    eUnstableWrite,
    eFileTooLarge,
    eTotalBytesExceeded,
    eImportedFilesExceeded,
    eNestingDepthExceeded,
    eConflictingCanonicalPath
};

// Owned, immutable snapshot of a root source and all reachable imported files captured at a point in time.
// Each captured file's bytes are stored once. Safe to move onto background worker threads without reading
// live files or mutable host buffers. File watching belongs in host tooling.
class SourceSnapshot final : public SourceResolver
{
public:
    struct CapturedFile
    {
        std::string canonicalPath;
        uint64_t    contentHash{0u};
        size_t      byteLength{0u};
        std::string text;
    };

    struct CapturedImportEdge
    {
        std::string         declaringCanonical;
        std::string         importPath;
        SourceResolveStatus status{SourceResolveStatus::eNotFound};
        std::string         resolvedCanonical;
        std::string         errorMessage;
    };

    // Captures root and transitive imports via options.resolver (or FileSystemSourceResolver if null).
    // When verifyStableRead is true, each file is read twice to detect concurrent partial/torn writes.
    // Enforces maxFileBytes, maxTotalBytes, maxImportedFiles, and maxNestingDepth before copying/lexing.
    static SourceSnapshot CaptureFromFile(std::string_view      rootFilePath,
                                          const CompileOptions& options          = {},
                                          bool                  verifyStableRead = true);

    static SourceSnapshot CaptureFromInput(const SourceInput&    rootInput,
                                           const CompileOptions& options          = {},
                                           bool                  verifyStableRead = true);

    static SourceSnapshot CreateFromMemory(const SourceInput&           rootInput,
                                           std::span<const SourceInput> importedFiles,
                                           std::span<const std::string> importRoots = {},
                                           const CompileLimits&         limits      = Compiler::DefaultLimits());

    bool                               IsValid() const;
    bool                               HasUnstableWrite() const;
    SourceSnapshotErrorKind            ErrorKind() const;
    const std::string&                 ErrorFilePath() const;
    const std::string&                 ErrorMessage() const;
    const std::string&                 UnstableFilePath() const;
    SourceResolveStatus                RootReadStatus() const;
    const std::string&                 RootReadError() const;
    SourceInput                        RootInput() const;
    std::span<const std::string>       ImportRoots() const;
    std::span<const CapturedFile>      Files() const;
    HeapVector<SourceDependencyDigest> DependencyDigests() const;
    uint64_t                           SourceHash() const;

    std::string         CanonicalizePath(std::string_view path) const override;
    SourceResolveResult ReadFile(std::string_view path, size_t maxBytes) const override;
    SourceResolveResult ResolveImport(std::string_view             declaringFile,
                                      std::string_view             importPath,
                                      std::span<const std::string> importRoots,
                                      size_t                       maxBytes) const override;

private:
    const CapturedFile* FindCapturedFile(std::string_view canonicalPath) const;

    std::string                    m_rootCanonicalPath;
    SourceResolveStatus            m_rootStatus{SourceResolveStatus::eNotFound};
    std::string                    m_rootError;
    SourceSnapshotErrorKind        m_errorKind{SourceSnapshotErrorKind::eNone};
    std::string                    m_errorFile;
    std::string                    m_errorMessage;
    HeapVector<std::string>        m_importRoots;
    HeapVector<CapturedFile>       m_files;
    HeapVector<CapturedImportEdge> m_importEdges;
    uint64_t                       m_sourceHash{0u};
};

// Computes deterministic hashes over limits, host/shader contracts, registries, capabilities, and reload inputs.
// ComputeRegistryHash is process-local (hashes std::type_index::hash_code() and feature signatures).
uint64_t          ComputeCompileLimitsHash(const CompileLimits& limits);
uint64_t          ComputeHostContractHash(const HostContract& host);
uint64_t          ComputeRegistryHash(const rc::RenderFeatureRegistry& registry);
uint64_t          ComputeCapabilitiesHash(std::span<const NameID> availableCapabilities);
ReloadFingerprint ComputeReloadFingerprint(const SourceSnapshot&            snapshot,
                                           const rc::RenderFeatureRegistry& hostRegistry,
                                           std::span<const NameID>          availableCapabilities,
                                           const CompileOptions&            options);

// Self-contained request for an independent candidate build (safe to execute on any worker thread).
struct ReloadBuildRequest
{
    uint64_t                  coordinatorId{0u};
    uint64_t                  revision{0u};
    SourceSnapshot            snapshot;
    rc::RenderFeatureRegistry hostRegistry;
    HeapVector<NameID>        availableCapabilities;
    CompileOptions            options;
    ReloadFingerprint         fingerprint;

    bool IsValid() const
    {
        return coordinatorId != 0u && revision != 0u;
    }
};

// Self-contained output of an independent candidate build.
struct ReloadCandidate
{
    uint64_t           coordinatorId{0u};
    uint64_t           revision{0u};
    ReloadFingerprint  fingerprint;
    HeapVector<NameID> availableCapabilities;
    CompileResult      compileResult;
};

// Compiles a ReloadBuildRequest independently of any active Renderer, graph, or registry.
// Pure CPU, thread-safe, and reads strictly from request.snapshot (never live disk or external resolvers).
// Rejects syntaxOnly=true, snapshot budget/conflict/unstable-write errors, and mismatched importRoots.
ReloadCandidate BuildReloadCandidate(const ReloadBuildRequest& request);

enum class ReloadSubmitStatus : uint8_t
{
    eQueuedForInstall = 0,      // Newest issued revision succeeded; ready for owner-thread install at frame boundary.
    eCompileFailed,             // Newest issued revision failed compilation; active graph and registry retained.
    eDiscardedStale,            // Older revision issued by this coordinator completed late; discarded.
    eDiscardedContractMismatch, // Host or shader contract changed after this candidate started; discarded.
    eRejectedInvalidRequest,    // Foreign coordinator, unrequested/future revision, mismatched fingerprint, or invalid state.
    eRejectedDuplicate          // Duplicate delivery of an already-settled (queued, failed, or installed) revision.
};

struct ReloadSubmitResult
{
    ReloadSubmitStatus     status{ReloadSubmitStatus::eRejectedInvalidRequest};
    uint64_t               revision{0u};
    uint64_t               activeRevision{0u};
    uint64_t               latestRequestedRevision{0u};
    HeapVector<Diagnostic> diagnostics;
};

enum class ReloadInstallStatus : uint8_t
{
    eNoPendingCandidate = 0,
    eInstalled,
    eConfigureFailed,
    eDiscardedStale,
    eDiscardedContractMismatch,
    eReentrantCallRejected
};

struct ReloadInstallResult
{
    ReloadInstallStatus  status{ReloadInstallStatus::eNoPendingCandidate};
    uint64_t             installedRevision{0u};
    uint64_t             activeRevision{0u};
    std::string          errorMessage;
    rc::RenderDiagnostic rendererDiagnostic;
};

// Coordinates independent candidate builds, exact request matching, staleness rejection, contract
// invalidation, and safe render-owner frame-boundary installation.
//
// Concurrency and lifetime contract:
// - Render-owner-only methods (MUST NOT run concurrently with one another and MUST NOT be called reentrantly
//   from inside an InstallWithCustomApplier callback):
//     BeginRequest, NotifyHostContractChanged, InstallAtFrameBoundary, InstallWithCustomApplier, CopyActivePipeline.
// - Worker-safe methods:
//     BuildReloadCandidate (parallel on any thread over owned ReloadBuildRequest snapshots),
//     SubmitCandidate (thread-safe; workers may submit directly or transfer candidates to the owner),
//     HasInputsChanged and scalar/metadata query accessors.
// - No external callbacks, RenderPipeline/RenderFeatureRegistry copies, or factory deleters run while holding
//   internal locks. Superseded candidates and replaced active pipelines are always destroyed outside locks.
// - A stale successful candidate is ALWAYS discarded even if a newer revision failed compilation or configure.
// - Foreign-coordinator, unrequested, mismatched-fingerprint, duplicate, and syntax-only candidates are rejected
//   without mutating or poisoning coordinator state.
// - Compilation or Renderer::Configure failure retains the previously active graph, registry, and live views.
class ReloadCoordinator
{
public:
    using ApplyCallback = std::function<bool(const rc::RenderPipeline& pipeline,
                                             std::span<const NameID>   capabilities,
                                             std::string&              outError,
                                             rc::RenderDiagnostic&     outDiagnostic)>;

    ReloadCoordinator();

    // Render-owner thread ONLY (not reentrant during Install*).
    // Mints a monotonically increasing revision, clears any older pending candidate, updates the expected
    // host contract hash, and returns an owned request bound to this coordinator's identity.
    // Returns an invalid request (revision == 0) if called reentrantly during an active Install*.
    ReloadBuildRequest BeginRequest(SourceSnapshot                   snapshot,
                                    const rc::RenderFeatureRegistry& hostRegistry,
                                    std::span<const NameID>          availableCapabilities = {},
                                    const CompileOptions&            options               = {});

    // Render-owner thread ONLY (not reentrant during Install*).
    // Updates the expected host/shader contract hash immediately and discards any pending candidate built
    // against an incompatible contract. Returns false if called reentrantly during an active Install*.
    bool NotifyHostContractChanged(const HostContract& host);

    // Returns true if the supplied inputs differ from the latest requested fingerprint (or no request exists).
    bool HasInputsChanged(const SourceSnapshot&            snapshot,
                          const rc::RenderFeatureRegistry& hostRegistry,
                          std::span<const NameID>          availableCapabilities = {},
                          const CompileOptions&            options               = {}) const;

    // Thread-safe. Submits a completed candidate from any worker thread or the render-owner thread.
    ReloadSubmitResult SubmitCandidate(ReloadCandidate&& candidate);

    // Render-owner thread ONLY, at a safe frame boundary (not reentrant).
    ReloadInstallResult InstallAtFrameBoundary(rc::Renderer& renderer);

    // Render-owner thread ONLY, at a safe frame boundary (not reentrant), using a custom install callback
    // (such as RendererServer::ConfigureScenePipeline or a CPU verification harness).
    ReloadInstallResult InstallWithCustomApplier(const ApplyCallback& applier);

    uint64_t          CoordinatorId() const;
    bool              HasActivePipeline() const;
    bool              HasPendingCandidate() const;
    uint64_t          ActiveRevision() const;
    uint64_t          LatestRequestedRevision() const;
    uint64_t          LatestCompletedRevision() const;
    uint64_t          LastFailedRevision() const;
    ReloadFingerprint ActiveFingerprint() const;
    // Render-owner thread ONLY (never copies RenderFeatureRegistry factories under internal mutex).
    rc::RenderPipeline      CopyActivePipeline() const;
    HeapVector<std::string> ActiveDependencies() const;
    HeapVector<std::string> ActiveRequiredPrograms() const;
    HeapVector<Diagnostic>  LastFailureDiagnostics() const;

private:
    uint64_t                m_coordinatorId{0u};
    mutable std::mutex      m_mutex;
    bool                    m_installing{false};
    uint64_t                m_latestRequestedRevision{0u};
    bool                    m_latestRevisionSettled{false};
    uint64_t                m_latestCompletedRevision{0u};
    uint64_t                m_lastFailedRevision{0u};
    uint64_t                m_activeRevision{0u};
    bool                    m_hasRequestedFingerprint{false};
    ReloadFingerprint       m_latestRequestedFingerprint;
    bool                    m_hasExpectedHostContract{false};
    uint64_t                m_expectedHostContractHash{0u};
    bool                    m_hasPendingCandidate{false};
    ReloadCandidate         m_pendingCandidate;
    bool                    m_hasActive{false};
    ReloadFingerprint       m_activeFingerprint;
    rc::RenderPipeline      m_activePipeline; // Render-owner thread ONLY; never copied/destroyed under m_mutex.
    HeapVector<std::string> m_activeDependencies;
    HeapVector<std::string> m_activeRequiredPrograms;
    HeapVector<Diagnostic>  m_lastFailureDiagnostics;
};
} // namespace zen::zrl
