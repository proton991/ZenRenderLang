#include "ZenRenderLang/HistoryStorage.h"
#include <utility>

namespace zen::zrl
{
PersistentHistoryStore::PersistentHistoryStore(RHICommandListExecutor& executor, rc::RDGContext& context) :
    m_executor(executor), m_context(context)
{}

PersistentHistoryStore::~PersistentHistoryStore()
{
    DiscardHostBuild();
    if (!m_pendingHostBatches.empty())
    {
        PollHostSubmissions(true);
    }
    ReclaimRetired();
    for (DeferredTexture& entry : m_deferredReleases)
    {
        if (entry.texture)
        {
            if (m_context.IsValid())
            {
                entry.texture->AddReference();
                m_context.DeferReleaseResource(entry.texture.Get());
            }
            entry.texture.Reset();
            ++m_totalReclaimed;
        }
    }
    m_deferredReleases.clear();
}

HistoryStoragePolicy PersistentHistoryStore::MakePolicy(uint64_t                                     policyRevision,
                                                        std::function<void(const HistoryEventInfo&)> eventObserver)
{
    HistoryStoragePolicy policy;
    policy.policyRevision  = policyRevision;
    policy.allocateTexture = [this](const HistoryTextureRequest& request) {
        return AllocateTextureImpl(request);
    };
    policy.captureRetirement = [this]() {
        return CaptureRetirementImpl();
    };
    policy.isRetired = [this](const rc::ResourceRetirement& requirement) {
        return IsRetiredImpl(requirement);
    };
    policy.retireTexture = [this](RHIResourcePtr<RHITexture> texture, const rc::ResourceRetirement& requirement) {
        RetireTextureImpl(std::move(texture), requirement);
    };
    policy.registerHostManagedUpdate = [this](uint64_t viewId, NameID instancePath, uint64_t frame,
                                              HistoryStoragePolicy::HostSubmissionCallback callback) {
        return RegisterHostUpdateImpl(viewId, instancePath, frame, std::move(callback));
    };
    policy.onHistoryEvent = std::move(eventObserver);
    return policy;
}

RHIResourcePtr<RHITexture> PersistentHistoryStore::AllocateTextureImpl(const HistoryTextureRequest& request)
{
    RHIResourcePtr<RHITexture> texture;
    ReclaimRetired();

    if (request.width > 0u && request.height > 0u && request.format != DataFormat::eUndefined)
    {
        RHITextureCreateInfo info{};
        info.type        = RHITextureType::e2D;
        info.format      = request.format;
        info.width       = request.width;
        info.height      = request.height;
        info.depth       = 1u;
        info.mipmaps     = 1u;
        info.arrayLayers = 1u;
        info.samples     = SampleCount::e1;
        info.usageFlags  = request.usageFlags;
        texture          = RHIResourcePtr<RHITexture>::Adopt(m_executor.CreateTexture(info));
        if (texture)
        {
            ++m_totalAllocated;
        }
    }
    return texture;
}

rc::ResourceRetirement PersistentHistoryStore::CaptureRetirementImpl() const
{
    return m_context.CaptureResourceRetirement();
}

bool PersistentHistoryStore::IsRetiredImpl(const rc::ResourceRetirement& requirement) const
{
    bool retired = m_context.IsResourceRetired(requirement);
    if (!retired)
    {
        m_executor.PollGPUProgress();
        retired = m_context.IsResourceRetired(requirement);
    }
    return retired;
}

void PersistentHistoryStore::RetireTextureImpl(RHIResourcePtr<RHITexture> texture, const rc::ResourceRetirement& requirement)
{
    ReclaimRetired();
    if (texture)
    {
        rc::ResourceRetirement copy = requirement;
        copy.Resolve();
        if (IsRetiredImpl(copy))
        {
            texture.Reset();
            ++m_totalReclaimed;
        }
        else
        {
            DeferredTexture entry;
            entry.texture    = std::move(texture);
            entry.retirement = std::move(copy);
            m_deferredReleases.push_back(std::move(entry));
        }
    }
}

bool PersistentHistoryStore::RegisterHostUpdateImpl(uint64_t                                     viewId,
                                                    NameID                                       instancePath,
                                                    uint64_t                                     frame,
                                                    HistoryStoragePolicy::HostSubmissionCallback callback)
{
    bool ok = false;
    if (callback)
    {
        StagedHostUpdate update;
        update.viewId       = viewId;
        update.instancePath = instancePath;
        update.frame        = frame;
        update.callback     = std::move(callback);
        m_stagedHostUpdates.push_back(std::move(update));
        ok = true;
    }
    return ok;
}

void PersistentHistoryStore::DiscardHostBuild()
{
    HeapVector<StagedHostUpdate> staged = std::move(m_stagedHostUpdates);
    m_stagedHostUpdates.clear();
    for (StagedHostUpdate& update : staged)
    {
        if (update.callback)
        {
            update.callback(rc::RenderEvent::eDiscarded, nullptr);
        }
    }
    ReclaimRetired();
}

void PersistentHistoryStore::OnHostSubmitted(const rc::RDGSubmission& submission)
{
    HeapVector<StagedHostUpdate> staged = std::move(m_stagedHostUpdates);
    m_stagedHostUpdates.clear();

    if (!staged.empty())
    {
        if (submission.IsQueued())
        {
            const rc::ResourceRetirement retirement = submission.Retirement();
            for (StagedHostUpdate& update : staged)
            {
                if (update.callback)
                {
                    update.callback(rc::RenderEvent::eQueued, &retirement);
                }
            }
            PendingHostBatch batch;
            batch.ticket  = submission.Ticket();
            batch.blocked = !submission.IsSubmitted();
            batch.updates = std::move(staged);
            m_pendingHostBatches.push_back(std::move(batch));
        }
        else
        {
            if (!m_pendingHostBatches.empty())
            {
                PollHostSubmissions(false);
            }
            if (!m_pendingHostBatches.empty())
            {
                PollHostSubmissions(true);
            }
            const rc::RDGSubmissionStatus status = submission.GetStatus();
            if (status == rc::RDGSubmissionStatus::eInvalid)
            {
                for (StagedHostUpdate& update : staged)
                {
                    if (update.callback)
                    {
                        update.callback(rc::RenderEvent::eDiscarded, nullptr);
                    }
                }
            }
            else if (submission.IsSubmitted() && !m_hostRejected)
            {
                const rc::ResourceRetirement retirement = submission.Retirement();
                for (StagedHostUpdate& update : staged)
                {
                    if (update.callback)
                    {
                        update.callback(rc::RenderEvent::eAccepted, &retirement);
                    }
                }
            }
            else
            {
                if (status == rc::RDGSubmissionStatus::eBlocked)
                {
                    m_hostRejected = true;
                }
                for (StagedHostUpdate& update : staged)
                {
                    if (update.callback)
                    {
                        update.callback(rc::RenderEvent::eRejected, nullptr);
                    }
                }
            }
        }
    }
    ReclaimRetired();
}

bool PersistentHistoryStore::PollHostSubmissions(bool wait)
{
    size_t readyCount = 0u;
    while (readyCount < m_pendingHostBatches.size() && (wait || m_pendingHostBatches[readyCount].ticket.IsReady()))
    {
        ++readyCount;
    }

    const bool healthy = m_context.Poll(wait);
    for (size_t i = 0u; i < readyCount; ++i)
    {
        PendingHostBatch& batch      = m_pendingHostBatches[i];
        m_hostRejected              |= batch.blocked || (batch.ticket.Wait().submission != RHISubmissionResult::eSuccess);
        const rc::RenderEvent event  = m_hostRejected ? rc::RenderEvent::eRejected : rc::RenderEvent::eAccepted;
        for (StagedHostUpdate& update : batch.updates)
        {
            if (update.callback)
            {
                update.callback(event, nullptr);
            }
        }
    }
    if (readyCount > 0u)
    {
        m_pendingHostBatches.erase(m_pendingHostBatches.begin(),
                                   m_pendingHostBatches.begin() + static_cast<std::ptrdiff_t>(readyCount));
    }

    ReclaimRetired();
    return healthy;
}

size_t PersistentHistoryStore::ReclaimRetired()
{
    size_t reclaimed = 0u;
    if (!m_deferredReleases.empty())
    {
        m_executor.PollGPUProgress();
    }
    size_t idx = 0u;
    while (idx < m_deferredReleases.size())
    {
        DeferredTexture& entry = m_deferredReleases[idx];
        entry.retirement.Resolve();
        if (IsRetiredImpl(entry.retirement))
        {
            entry.texture.Reset();
            m_deferredReleases.erase(m_deferredReleases.begin() + static_cast<std::ptrdiff_t>(idx));
            ++reclaimed;
            ++m_totalReclaimed;
        }
        else
        {
            ++idx;
        }
    }
    return reclaimed;
}

void PersistentHistoryStore::ClearAfterDeviceIdle()
{
    ReclaimRetired();
    for (DeferredTexture& entry : m_deferredReleases)
    {
        entry.texture.Reset();
        ++m_totalReclaimed;
    }
    m_deferredReleases.clear();
}
} // namespace zen::zrl
