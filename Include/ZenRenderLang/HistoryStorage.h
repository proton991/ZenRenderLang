#pragma once

#include "ZenRenderLang/HostContracts.h"
#include "ZenRender/RDG/RDGContext.h"
#include <cstdint>
#include <functional>

namespace zen::zrl
{
// Reusable render-owner persistent history storage and embedded host-managed submission coordinator.
// Lifetime contract:
// - Constructed on the render owner; executor and context must outlive this store.
// - Destroy any Renderer using policies from this store BEFORE destroying this store, then reclaim/drain
//   before destroying the RDGContext and RHICommandListExecutor.
class PersistentHistoryStore
{
public:
    PersistentHistoryStore(RHICommandListExecutor& executor, rc::RDGContext& context);
    ~PersistentHistoryStore();

    PersistentHistoryStore(const PersistentHistoryStore&)            = delete;
    PersistentHistoryStore& operator=(const PersistentHistoryStore&) = delete;

    // Builds a HistoryStoragePolicy bound to this store. Changing policyRevision changes historyKey
    // when allowHistoryReuse is enabled.
    HistoryStoragePolicy MakePolicy(uint64_t                                     policyRevision = 1u,
                                    std::function<void(const HistoryEventInfo&)> eventObserver  = {});

    // Host-managed embedded Renderer::Build helpers (used with HistoryExecutionMode::eHostManaged).
    void DiscardHostBuild();
    void OnHostSubmitted(const rc::RDGSubmission& submission);
    bool PollHostSubmissions(bool wait = false);

    // Reclaims any deferred textures whose read and write ResourceRetirement requirements have completed.
    size_t ReclaimRetired();

    // Releases remaining deferred textures after the host has drained the device (WaitDeviceIdle + Poll(true)).
    void ClearAfterDeviceIdle();

    uint64_t TotalAllocatedTextures() const
    {
        return m_totalAllocated;
    }

    uint64_t TotalReclaimedTextures() const
    {
        return m_totalReclaimed;
    }

    size_t LiveDeferredRetirementCount() const
    {
        return m_deferredReleases.size();
    }

    size_t StagedHostUpdateCount() const
    {
        return m_stagedHostUpdates.size();
    }

    size_t PendingHostSubmissionCount() const
    {
        return m_pendingHostBatches.size();
    }

    bool IsHostSubmissionRejected() const
    {
        return m_hostRejected;
    }

private:
    struct DeferredTexture
    {
        RHIResourcePtr<RHITexture> texture;
        rc::ResourceRetirement     retirement;
    };

    struct StagedHostUpdate
    {
        uint64_t                                     viewId{0u};
        NameID                                       instancePath;
        uint64_t                                     frame{0u};
        HistoryStoragePolicy::HostSubmissionCallback callback;
    };

    struct PendingHostBatch
    {
        RHISubmissionTicket          ticket;
        bool                         blocked{false};
        HeapVector<StagedHostUpdate> updates;
    };

    RHIResourcePtr<RHITexture> AllocateTextureImpl(const HistoryTextureRequest& request);
    rc::ResourceRetirement     CaptureRetirementImpl() const;
    bool                       IsRetiredImpl(const rc::ResourceRetirement& requirement) const;
    void                       RetireTextureImpl(RHIResourcePtr<RHITexture> texture, const rc::ResourceRetirement& requirement);
    bool                       RegisterHostUpdateImpl(uint64_t                                     viewId,
                                                      NameID                                       instancePath,
                                                      uint64_t                                     frame,
                                                      HistoryStoragePolicy::HostSubmissionCallback callback);

    RHICommandListExecutor&      m_executor;
    rc::RDGContext&              m_context;
    HeapVector<DeferredTexture>  m_deferredReleases;
    HeapVector<StagedHostUpdate> m_stagedHostUpdates;
    HeapVector<PendingHostBatch> m_pendingHostBatches;
    uint64_t                     m_totalAllocated{0u};
    uint64_t                     m_totalReclaimed{0u};
    bool                         m_hostRejected{false};
};
} // namespace zen::zrl
