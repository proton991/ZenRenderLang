#include "Profiles/HostProfiles.h"
#include "ZenRenderLang/Compiler.h"
#include "ZenRender/RDG/RDGDebugSnapshot.h"
#include "ZenRender/Renderer/Renderer.h"
#include "ZenRHI/DynamicRHI.h"
#include "ZenRHI/RHICommandListExecutor.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <future>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace
{
using namespace zen;
using namespace zen::rc;
using namespace zen::zrl;
using Image = RHIResourcePtr<RHITexture>;

bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
}

bool HasDiagnostic(const CompileResult& result, std::string_view id)
{
    bool found = false;
    for (const Diagnostic& diag : result.diagnostics)
    {
        if (diag.id == id)
        {
            found = true;
            break;
        }
    }
    return found;
}

const char* RenderEventName(RenderEvent ev)
{
    const char* name = "Unknown";
    switch (ev)
    {
        case RenderEvent::eDiscarded: name = "eDiscarded"; break;
        case RenderEvent::eQueued: name = "eQueued"; break;
        case RenderEvent::eAccepted: name = "eAccepted"; break;
        case RenderEvent::eRejected: name = "eRejected"; break;
    }
    return name;
}

// --- Zero-gtest Controlled RHI Test Double for unsafe-on-hardware rejection & retirement proofs ---

class ControlledDestructionLog
{
public:
    void Record(uint64_t id)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_ids.insert(id);
    }

    bool Contains(uint64_t id) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_ids.contains(id);
    }

private:
    mutable std::mutex           m_mutex;
    std::unordered_set<uint64_t> m_ids;
};

class ControlledSubmissionGate
{
public:
    ControlledSubmissionGate() : m_release(m_open.get_future().share())
    {
        entered = m_entered.get_future();
    }

    ~ControlledSubmissionGate()
    {
        Open();
    }

    void OnSubmission()
    {
        if (!m_used)
        {
            m_used = true;
            m_entered.set_value();
            releasedInTime = (m_release.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        }
    }

    void Open()
    {
        if (!m_opened.exchange(true))
        {
            m_open.set_value();
        }
    }

    std::future<void> entered;
    std::atomic<bool> releasedInTime{false};

private:
    std::promise<void>       m_entered;
    std::promise<void>       m_open;
    std::shared_future<void> m_release;
    std::atomic<bool>        m_opened{false};
    bool                     m_used{false};
};

class ControlledBuffer final : public RHIBuffer
{
public:
    ControlledBuffer(ControlledDestructionLog& log, const RHIBufferCreateInfo& info) :
        RHIBuffer(info), m_bytes(static_cast<size_t>(info.size), 0u), m_log(log)
    {}

    uint64_t GetAllocationSize() const override
    {
        return static_cast<uint64_t>(m_bytes.size());
    }

    bool IsAsyncComputeAccessible() const override
    {
        return true;
    }

    uint8_t* Map() override
    {
        return m_bytes.data();
    }

    void Unmap() override {}

    uint64_t GetDeviceAddress() const override
    {
        return 0u;
    }

    bool SetTexelFormat(DataFormat) override
    {
        return true;
    }

private:
    void Destroy() override
    {
        m_log.Record(GetStableId());
        ZEN_DELETE(this);
    }

    HeapVector<uint8_t>       m_bytes;
    ControlledDestructionLog& m_log;
};

class ControlledTextureView final : public RHITextureView
{
public:
    ControlledTextureView(ControlledDestructionLog& log, RHITexture* tex, const RHITextureViewCreateInfo& info) :
        RHITextureView(tex, info), m_log(log)
    {}

private:
    void Destroy() override
    {
        m_log.Record(GetStableId());
        ZEN_DELETE(this);
    }

    ControlledDestructionLog& m_log;
};

class ControlledTexture final : public RHITexture
{
public:
    ControlledTexture(ControlledDestructionLog& log, const RHITextureCreateInfo& info) : RHITexture(info), m_log(log)
    {
        RHITextureViewCreateInfo view{};
        view.format      = info.format;
        view.type        = info.type;
        view.mipLevels   = info.mipmaps;
        view.arrayLayers = info.arrayLayers;
        m_pDefaultView   = CreateView(view);
    }

    bool IsAsyncComputeAccessible() const override
    {
        return true;
    }

    uint64_t GetAllocationSize() const override
    {
        return static_cast<uint64_t>(GetWidth()) * static_cast<uint64_t>(GetHeight()) * 4u;
    }

    RHITextureView* CreateView(const RHITextureViewCreateInfo& info) override
    {
        ControlledTextureView* view = ZEN_NEW() ControlledTextureView(m_log, this, info);
        view->BindRuntime(GetRuntime());
        RegisterOwnedView(view);
        return view;
    }

private:
    void Destroy() override
    {
        DestroyOwnedViews();
        m_log.Record(GetStableId());
        ZEN_DELETE(this);
    }

    ControlledDestructionLog& m_log;
};

class ControlledSampler final : public RHISampler
{
public:
    ControlledSampler(ControlledDestructionLog& log, const RHISamplerCreateInfo& info) : RHISampler(info), m_log(log) {}

private:
    void Destroy() override
    {
        m_log.Record(GetStableId());
        ZEN_DELETE(this);
    }

    ControlledDestructionLog& m_log;
};

class ControlledShader final : public RHIShader
{
public:
    ControlledShader(ControlledDestructionLog& log, const RHIShaderCreateInfo& info) : RHIShader(info), m_log(log)
    {
        m_shaderStageFlags = info.stageFlags;
        m_SRDTable.resize(2);
    }

    void AddComputeBindings(const ProgramContract& contract)
    {
        m_SRDTable.clear();
        m_SRDTable.resize(2);
        m_namedSRDLut.clear();
        uint32_t bindingIdx = 0u;
        for (const ProgramBindingContract& b : contract.bindings)
        {
            RHIShaderResourceDescriptor srd{};
            srd.name       = b.name;
            srd.set        = 1u;
            srd.binding    = bindingIdx++;
            srd.arraySize  = 1u;
            srd.stageFlags = int64_t(RHIShaderStageFlagBits::eCompute);
            srd.readable   = b.readable;
            srd.writable   = b.writable;
            if (b.kind == ProgramBindingKind::eStorageImage)
            {
                srd.type = RHIShaderResourceType::eImage;
            }
            else if (b.kind == ProgramBindingKind::eStorageBuffer)
            {
                srd.type = RHIShaderResourceType::eStorageBuffer;
            }
            else if (b.kind == ProgramBindingKind::eSampledTexture)
            {
                srd.type = RHIShaderResourceType::eSamplerWithTexture;
            }
            else if (b.kind == ProgramBindingKind::eValue || b.kind == ProgramBindingKind::eUniformBuffer)
            {
                srd.type      = RHIShaderResourceType::eUniformBuffer;
                srd.blockSize = b.valueByteSize > 0u ? b.valueByteSize : 4u;
            }
            m_SRDTable[1].push_back(srd);
        }
        for (const RHIShaderResourceDescriptor& srd : m_SRDTable[1])
        {
            m_namedSRDLut[srd.name] = &srd;
        }
    }

private:
    void Destroy() override
    {
        m_log.Record(GetStableId());
        ZEN_DELETE(this);
    }

    ControlledDestructionLog& m_log;
};

class ControlledPipeline final : public RHIPipeline
{
public:
    ControlledPipeline(ControlledDestructionLog& log, const RHIGfxPipelineCreateInfo& info) : RHIPipeline(info), m_log(log) {}
    ControlledPipeline(ControlledDestructionLog& log, const RHIComputePipelineCreateInfo& info) : RHIPipeline(info), m_log(log)
    {}
    ControlledPipeline(ControlledDestructionLog& log, const RHIRayTracingPipelineCreateInfo& info) :
        RHIPipeline(info), m_log(log)
    {}

private:
    void Destroy() override
    {
        m_log.Record(GetStableId());
        ZEN_DELETE(this);
    }

    ControlledDestructionLog& m_log;
};

class ControlledContextLog
{
public:
    explicit ControlledContextLog(RHICommandContextType type) : contextType(type) {}

    RHICommandContextType               contextType;
    uint32_t                            dispatchCount{0u};
    uint32_t                            clearCount{0u};
    HeapVector<RHITexture*>             clearedTextures;
    HeapVector<RHIResource*>            boundResources;
    HeapVector<std::array<uint32_t, 3>> dispatches;
};

class ControlledCommandContext final : public IRHICommandContext
{
public:
    explicit ControlledCommandContext(ControlledContextLog& log) : m_log(log) {}

    RHICommandContextType GetContextType() override
    {
        return m_log.contextType;
    }
    void RHIBeginRendering(const RHIRenderingLayout*) override {}
    void RHIEndRendering() override {}
    void RHISetScissor(uint32_t, uint32_t, uint32_t, uint32_t) override {}
    void RHISetViewport(uint32_t, uint32_t, uint32_t, uint32_t) override {}
    void RHISetDepthBias(float, float, float) override {}
    void RHISetLineWidth(float) override {}
    void RHISetBlendConstants(const Color&) override {}
    void RHIBindPipeline(RHIPipeline*) override {}
    void RHISetShaderParameters(RHIShaderParameterView parameters) override
    {
        for (const RHIShaderResourceParameter& r : parameters.GetResourceParams())
        {
            m_log.boundResources.push_back(r.pResource);
        }
    }
    void RHIBindVertexBuffers(std::span<RHIBuffer*>, std::span<uint64_t>) override {}
    void RHIBindVertexBuffer(RHIBuffer*, uint64_t) override {}
    void RHIDraw(uint32_t, uint32_t, uint32_t, uint32_t) override {}
    void RHIDrawIndexed(RHIBuffer*, DataFormat, uint64_t, uint32_t, uint32_t, uint32_t, int32_t, uint32_t) override {}
    void RHIDrawIndexedIndirect(RHIBuffer*, RHIBuffer*, DataFormat, uint64_t, uint64_t, uint32_t, uint32_t) override {}
    void RHIDispatch(uint32_t gx, uint32_t gy, uint32_t gz) override
    {
        ++m_log.dispatchCount;
        m_log.dispatches.push_back({gx, gy, gz});
    }
    void RHIDispatchIndirect(RHIBuffer*, uint64_t) override {}
    void RHITraceRays(uint32_t, uint32_t, uint32_t) override {}
    void RHITraceRaysIndirect(RHIBuffer*, uint64_t) override {}
    void RHISetPushConstants(RHIPipeline*, std::span<const uint8_t>, uint32_t) override {}
    void RHIAddTransitions(RHIFlags<RHIPipelineStageFlagBits>,
                           RHIFlags<RHIPipelineStageFlagBits>,
                           std::span<RHIMemoryTransition>,
                           std::span<RHIBufferTransition>,
                           std::span<RHITextureTransition>) override
    {}
    void RHIClearBuffer(RHIBuffer*, uint64_t, uint64_t) override {}
    void RHIBuildAccelerationStructure(const RHIAccelerationStructureBuildInfo&) override {}
    void RHICopyBuffer(RHIBuffer*, RHIBuffer*, const RHIBufferCopyRegion&) override {}
    void RHIClearTexture(RHITexture* tex, const Color&, const RHITextureSubresourceRange&) override
    {
        ++m_log.clearCount;
        m_log.clearedTextures.push_back(tex);
    }
    void RHICopyTexture(RHITexture*, RHITexture*, std::span<RHITextureCopyRegion>) override {}
    void RHIBlitTexture(RHITexture*, RHITexture*, std::span<RHITextureBlitRegion>, RHISamplerFilter) override {}
    void RHICopyTextureToBuffer(RHITexture*, RHIBuffer*, std::span<RHIBufferTextureCopyRegion>) override {}
    void RHICopyBufferToTexture(RHIBuffer*, RHITexture*, std::span<RHIBufferTextureCopyRegion>) override {}
    void RHIResolveTexture(RHITexture*, RHITexture*, uint32_t, uint32_t, uint32_t, uint32_t) override {}

private:
    ControlledContextLog& m_log;
};

class ControlledRHI final : public DynamicRHI
{
public:
    explicit ControlledRHI(ControlledDestructionLog& log) : m_log(log)
    {
        info.maxComputeWorkGroupSize          = {1024u, 1024u, 64u};
        info.maxComputeWorkGroupInvocations   = 1024u;
        info.maxComputeWorkGroupCount         = {65535u, 65535u, 65535u};
        info.maxStorageBufferRange            = 128u * 1024u * 1024u;
        info.maxColorAttachments              = 4u;
        info.maxBoundDescriptorSets           = 4u;
        queueCaps.asyncSubmissionDependencies = true;
    }

    ControlledContextLog    graphics{RHICommandContextType::eGraphics};
    ControlledContextLog    compute{RHICommandContextType::eAsyncCompute};
    ControlledContextLog    transfer{RHICommandContextType::eTransfer};
    RHIGPUInfo              info{};
    RHIDeviceDesc           deviceDesc{};
    RHIQueueCapabilities    queueCaps{};
    std::array<uint64_t, 3> submitted{0u, 0u, 0u};
    std::array<uint64_t, 3> completed{0u, 0u, 0u};
    bool                    autoCompleteOnSubmit{false};
    uint32_t                submissionAttempts{0u};
    uint32_t                failSubmissionAt{0u};
    RHISubmissionResult     submissionFailure{RHISubmissionResult::eRejected};
    bool                    submissionsBlocked{false};
    std::function<void()>   beforeSubmission;
    HeapVector<uint64_t>    createdTextureIds;

    void AdvanceCompletedSerial(RHICommandContextType queue, uint64_t serial)
    {
        const size_t idx = static_cast<size_t>(queue);
        if (serial > completed[idx])
        {
            completed[idx] = serial;
        }
    }

    void AdvanceAllCompletedToSubmitted()
    {
        completed = submitted;
    }

    void Destroy() override {}
    void BeginFrame() override {}

    IRHICommandContext* GetCommandContext(RHICommandContextType type) override
    {
        ControlledContextLog& target = (type == RHICommandContextType::eAsyncCompute) ? compute
                                     : (type == RHICommandContextType::eTransfer)     ? transfer
                                                                                      : graphics;
        return Bind(ZEN_NEW() ControlledCommandContext(target));
    }

    RHIAPIType GetAPIType() override
    {
        return RHIAPIType::eVulkan;
    }

    std::string_view GetName() override
    {
        return "ControlledRHI";
    }

    DataFormat GetSupportedDepthFormat() override
    {
        return DataFormat::eD32SFloat;
    }

    RHIViewport* CreateViewport(zen::RHIWindowHandle, uint32_t, uint32_t, bool) override
    {
        return nullptr;
    }

    void DestroyViewport(RHIViewport*) override {}

    RHIShader* CreateShader(const RHIShaderCreateInfo& createInfo) override
    {
        return Bind(ZEN_NEW() ControlledShader(m_log, createInfo));
    }

    RHIPipeline* CreatePipeline(const RHIGfxPipelineCreateInfo& createInfo) override
    {
        return Bind(ZEN_NEW() ControlledPipeline(m_log, createInfo));
    }

    RHIPipeline* CreatePipeline(const RHIComputePipelineCreateInfo& createInfo) override
    {
        return Bind(ZEN_NEW() ControlledPipeline(m_log, createInfo));
    }

    RHIPipeline* CreatePipeline(const RHIRayTracingPipelineCreateInfo& createInfo) override
    {
        return Bind(ZEN_NEW() ControlledPipeline(m_log, createInfo));
    }

    RHISampler* CreateSampler(const RHISamplerCreateInfo& createInfo) override
    {
        return Bind(ZEN_NEW() ControlledSampler(m_log, createInfo));
    }

    RHITexture* CreateTexture(const RHITextureCreateInfo& createInfo) override
    {
        RHITexture* tex = Bind(ZEN_NEW() ControlledTexture(m_log, createInfo));
        createdTextureIds.push_back(tex->GetStableId());
        return tex;
    }

    RHITextureView* CreateTextureView(RHITexture* texture, const RHITextureViewCreateInfo& createInfo) override
    {
        return texture->CreateView(createInfo);
    }

    uint64_t GetBufferAllocationSize(const RHIBufferCreateInfo& createInfo) override
    {
        return createInfo.size;
    }

    RHIBuffer* CreateBuffer(const RHIBufferCreateInfo& createInfo) override
    {
        return Bind(ZEN_NEW() ControlledBuffer(m_log, createInfo));
    }

    RHIAccelerationStructureBuildSizes GetAccelerationStructureBuildSizes(const RHIAccelerationStructureBuildDesc&) override
    {
        return {};
    }

    RHIAccelerationStructure* CreateAccelerationStructure(const RHIAccelerationStructureCreateInfo&) override
    {
        return nullptr;
    }

    RHISubmissionResult SubmitCommandLists(std::span<RHICommandList*> lists) override
    {
        RHISubmissionResult result = RHISubmissionResult::eSuccess;
        if (submissionsBlocked)
        {
            result = RHISubmissionResult::eRejected;
        }
        else if (!lists.empty())
        {
            ++submissionAttempts;
            if (beforeSubmission)
            {
                beforeSubmission();
            }
            if (failSubmissionAt != 0u && submissionAttempts == failSubmissionAt)
            {
                result = submissionFailure;
            }
            else
            {
                std::array<bool, 3> started{false, false, false};
                for (RHICommandList* list : lists)
                {
                    if (list != nullptr)
                    {
                        list->Execute();
                        const size_t q = static_cast<size_t>(list->GetContext()->GetContextType());
                        if (list->HasSubmissionBoundary() || !started[q])
                        {
                            ++submitted[q];
                        }
                        started[q] = true;
                        list->SetSubmittedSerial(submitted[q]);
                    }
                }
                if (autoCompleteOnSubmit)
                {
                    completed = submitted;
                }
            }
        }
        return result;
    }

    RHIQueueCapabilities GetQueueCapabilities() const override
    {
        return queueCaps;
    }

    bool PrepareSubmissionDependencies(IRHICommandContext*, std::span<const RHISubmissionDependency>) override
    {
        return true;
    }

    bool AreSubmissionsBlocked() const override
    {
        return submissionsBlocked;
    }

    uint64_t GetLastSubmittedSerial(RHICommandContextType type) const override
    {
        return submitted[static_cast<size_t>(type)];
    }

    uint64_t QueryLastCompletedSerial(RHICommandContextType type) override
    {
        return completed[static_cast<size_t>(type)];
    }

    RHIWaitResult WaitForCompletion(RHICommandContextType type, uint64_t serial, uint64_t timeoutNS = UINT64_MAX) override
    {
        bool         done = false;
        const size_t q    = static_cast<size_t>(type);
        if (serial <= submitted[q])
        {
            if (completed[q] >= serial)
            {
                done = true;
            }
            else if (timeoutNS != 0u)
            {
                completed[q] = serial;
                done         = true;
            }
        }
        return MakeWaitResult(done);
    }

    void WaitDeviceIdle() override
    {
        completed = submitted;
    }

    const RHIGPUInfo& QueryGPUInfo() const override
    {
        return info;
    }

    const RHIDeviceDesc& GetDeviceDesc() const override
    {
        return deviceDesc;
    }

    RHIDeviceRuntime& GetRuntime() override
    {
        return *m_runtime;
    }

    RHIGPUMemoryStats GetGPUMemoryStats() const override
    {
        return {};
    }

    RHITextureCopyCapabilities GetTextureCopyCapabilities(DataFormat) const override
    {
        return {true, true, true, true, true};
    }

    RHIQueueCopyCapabilities GetQueueCopyCapabilities(RHICommandContextType) const override
    {
        return {true, true};
    }

private:
    template <typename T> T* Bind(T* obj)
    {
        obj->BindRuntime(m_runtime.Get());
        return obj;
    }

    ControlledDestructionLog& m_log;
    RHIDeviceRuntimePtr       m_runtime{MakeRefCountPtr<RHIDeviceRuntime>()};
};

RHIResourcePtr<RHIShader> CreateControlledComputeShader(RHICommandListExecutor& executor, const ProgramContract& contract)
{
    RHIShaderCreateInfo info{};
    info.name  = contract.name;
    info.spirv = MakeRefCountPtr<RHIShaderGroupSPIRV>();
    info.stageFlags.SetFlag(RHIShaderStageFlagBits::eCompute);
    RHIResourcePtr<RHIShader> shader = RHIResourcePtr<RHIShader>::Adopt(executor.CreateShader(info));
    if (shader)
    {
        static_cast<ControlledShader*>(shader.Get())->AddComputeBindings(contract);
    }
    return shader;
}

Image CreateControlledTarget(RHICommandListExecutor& executor, uint32_t width, uint32_t height)
{
    RHITextureCreateInfo info{};
    info.type        = RHITextureType::e2D;
    info.format      = DataFormat::eR8G8B8A8UNORM;
    info.width       = width;
    info.height      = height;
    info.depth       = 1u;
    info.mipmaps     = 1u;
    info.arrayLayers = 1u;
    info.samples     = SampleCount::e1;
    info.usageFlags.SetFlags(RHITextureUsageFlagBits::eStorage, RHITextureUsageFlagBits::eTransferSrc,
                             RHITextureUsageFlagBits::eTransferDst, RHITextureUsageFlagBits::eSampled);
    return Image::Adopt(executor.CreateTexture(info));
}

CompileResult CompileText(const Compiler&              compiler,
                          const RenderFeatureRegistry& registry,
                          const CompileOptions&        opts,
                          std::string_view             path,
                          std::string_view             source)
{
    SourceInput input;
    input.path = std::string(path);
    input.text = std::string(source);
    return compiler.Compile(input, registry, {}, opts);
}

std::string MakeTemporalZrl(uint32_t postBias, bool reorderInputs, uint32_t extraDelta = 0u)
{
    const std::string inputsBlock = reorderInputs ? "input cut: bool;\n"
                                                    "input seedValue: uint32;\n"
                                                    "input stepDelta: uint32;\n"
                                                    "input enabled: bool;\n"
                                                    "input height: uint32;\n"
                                                    "input width: uint32;\n"
                                                    "input fallback: image;\n"
                                                    "input target: image;\n"
                                                  : "input target: image;\n"
                                                    "input fallback: image;\n"
                                                    "input width: uint32;\n"
                                                    "input height: uint32;\n"
                                                    "input enabled: bool;\n"
                                                    "input cut: bool;\n"
                                                    "input stepDelta: uint32;\n"
                                                    "input seedValue: uint32;\n";

    std::string src;
    src += "feature TemporalAccumFeature {\n";
    src += "    input width: uint32;\n";
    src += "    input height: uint32;\n";
    src += "    input cut: bool;\n";
    src += "    input stepDelta: uint32;\n";
    src += "    input seedValue: uint32;\n";
    src += "    output color: texture<R8G8B8A8UNORM>;\n";
    src += "    history accum: texture {\n";
    src += "        format: R8G8B8A8UNORM;\n";
    src += "        extent: (width, height);\n";
    src += "        usage: [Storage, TransferSrc, TransferDst];\n";
    src += "        invalid: cut;\n";
    src += "    };\n";
    src += "    version accumNext = next(accum.next);\n";
    src += "    pass Accumulate: compute {\n";
    src += "        program: \"TemporalStep\";\n";
    src += "        bind storage_image(\"PrevHistory\") = accum.prev;\n";
    src += "        bind storage_image(\"NextHistory\") = accumNext full_write;\n";
    src += "        bind value(\"HistoryValidParam\") = accum.valid;\n";
    src += (extraDelta == 0u) ? "        bind value(\"StepParam\") = stepDelta;\n"
                              : ("        bind value(\"StepParam\") = stepDelta + " + std::to_string(extraDelta) + ";\n");
    src += "        bind value(\"SeedParam\") = seedValue;\n";
    src += "        dispatch(ceil_div(width, 8), ceil_div(height, 8), 1) workgroup(8, 8, 1);\n";
    src += "    }\n";
    src += "    output color = accumNext;\n";
    src += "}\n";
    src += "feature TemporalPostFeature {\n";
    src += "    input source: texture<R8G8B8A8UNORM>;\n";
    src += "    input target: image;\n";
    src += "    setting bias: uint32 = " + std::to_string(postBias) + " range 0..255;\n";
    src += "    output color: texture<R8G8B8A8UNORM>;\n";
    src += "    import dst = texture(target, contents: undefined);\n";
    src += "    version dstW = next(dst);\n";
    src += "    pass ApplyPost: compute {\n";
    src += "        program: \"TemporalPost\";\n";
    src += "        bind storage_image(\"InImage\") = source;\n";
    src += "        bind storage_image(\"OutImage\") = dstW full_write;\n";
    src += "        bind value(\"PostParam\") = setting.bias;\n";
    src += "        dispatch(ceil_div(dst.width, 8), ceil_div(dst.height, 8), 1) workgroup(8, 8, 1);\n";
    src += "    }\n";
    src += "    output color = dstW;\n";
    src += "}\n";
    src += "pipeline TemporalDemo {\n";
    src += inputsBlock;
    src += "    step FallbackRead: TextureInput { image = fallback; }\n";
    src += "    step Accum: TemporalAccumFeature when enabled {\n";
    src += "        width = width;\n";
    src += "        height = height;\n";
    src += "        cut = cut;\n";
    src += "        stepDelta = stepDelta;\n";
    src += "        seedValue = seedValue;\n";
    src += "        bypass { color = FallbackRead.color; }\n";
    src += "    }\n";
    src += "    step Post: TemporalPostFeature {\n";
    src += "        source = Accum.color;\n";
    src += "        target = target;\n";
    src += "        setting bias = " + std::to_string(postBias) + ";\n";
    src += "    }\n";
    src += "    result Post.color;\n";
    src += "}\n";
    return src;
}

HistoryStoragePolicy MakeDummyCompletePolicy(uint64_t policyRevision)
{
    HistoryStoragePolicy policy;
    policy.policyRevision  = policyRevision;
    policy.allocateTexture = [](const HistoryTextureRequest&) {
        return Image{};
    };
    policy.captureRetirement = []() {
        return ResourceRetirement{};
    };
    policy.isRetired = [](const ResourceRetirement&) {
        return false;
    };
    policy.retireTexture = [](Image, const ResourceRetirement&) {
    };
    policy.registerHostManagedUpdate = [](uint64_t, NameID, uint64_t, HistoryStoragePolicy::HostSubmissionCallback) {
        return false;
    };
    return policy;
}

RDGSubmission RenderTemporalControlled(Renderer&    renderer,
                                       uint64_t     view,
                                       const Image& tgt,
                                       const Image& fb,
                                       uint32_t     w,
                                       uint32_t     h,
                                       bool         en,
                                       bool         cut,
                                       uint32_t     delta,
                                       uint32_t     seed)
{
    const RenderInput inputs[]{RenderInput::Bind("target", tgt),      RenderInput::Bind("fallback", fb),
                               RenderInput::Bind("width", w),         RenderInput::Bind("height", h),
                               RenderInput::Bind("enabled", en),      RenderInput::Bind("cut", cut),
                               RenderInput::Bind("stepDelta", delta), RenderInput::Bind("seedValue", seed)};
    return renderer.Render(view, inputs);
}

bool TestCompilerHistoryDiagnosticsAndKeys()
{
    bool                  ok = true;
    Compiler              compiler;
    RenderFeatureRegistry registry;
    CompileOptions        opts;
    std::string           canonical;
    std::string           err;
    ok = ok
      && Expect(profiles::BuildHostProfileRegistry("temporal", registry, canonical, err, &opts.host),
                "Build temporal host profile");

    // 1. Valid temporal example file compiles offline without a device.
    const CompileResult validFile =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, opts);
    ok = ok && Expect(validFile.Succeeded(), "Examples/TemporalHost/TemporalAccum.zrl compiles cleanly offline");
    const RenderFeatureType* accumFresh = validFile.candidate.registry.Find("TemporalAccumFeature");
    ok                                  = ok
                                       && Expect(accumFresh != nullptr && accumFresh->historyKey.IsNone(),
                                                 "Fresh default: historyKey is empty when allowHistoryReuse is false");

    // 2. historyKey opt-in contract guarantees: incomplete policy OR empty serviceIdentity must reject reuse.
    CompileOptions reuseOpts         = opts;
    reuseOpts.host.allowHistoryReuse = true;
    reuseOpts.host.serviceIdentity   = "";
    reuseOpts.host.historyPolicy     = MakeDummyCompletePolicy(1u);
    const CompileResult emptyIdRes =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, reuseOpts);
    ok                                                      = ok
                                                           && Expect(emptyIdRes.Succeeded() && emptyIdRes.candidate.registry.Find("TemporalAccumFeature")->historyKey.IsNone(),
                                                                     "Empty serviceIdentity preserves fresh default empty historyKey");

    CompileOptions incompletePolicyOpts                     = opts;
    incompletePolicyOpts.host.allowHistoryReuse             = true;
    incompletePolicyOpts.host.serviceIdentity               = "host.svc.v1";
    incompletePolicyOpts.host.historyPolicy.allocateTexture = [](const HistoryTextureRequest&) {
        return Image{};
    };
    const CompileResult incompletePolicyRes =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, incompletePolicyOpts);
    ok                             = ok
                                  && Expect(incompletePolicyRes.Succeeded()
                                                && incompletePolicyRes.candidate.registry.Find("TemporalAccumFeature")->historyKey.IsNone(),
                                            "Incomplete HistoryStoragePolicy (missing retirement hooks) forces empty historyKey");

    reuseOpts.host.serviceIdentity = "host.svc.v1";
    const CompileResult keyRes1 =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, reuseOpts);
    const CompileResult keyRes2 =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, reuseOpts);
    const NameID key1 = keyRes1.candidate.registry.Find("TemporalAccumFeature")->historyKey;
    const NameID key2 = keyRes2.candidate.registry.Find("TemporalAccumFeature")->historyKey;
    ok = ok && Expect(!key1.IsNone() && key1 == key2, "Deterministic non-empty historyKey when complete contract supplied");

    // Changing serviceIdentity, contractRevision, policyRevision, historyMode, or program revision must change historyKey.
    CompileOptions diffSvc       = reuseOpts;
    diffSvc.host.serviceIdentity = "host.svc.v2";
    const NameID keyDiffSvc =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, diffSvc)
            .candidate.registry.Find("TemporalAccumFeature")
            ->historyKey;
    ok = ok && Expect(!keyDiffSvc.IsNone() && keyDiffSvc != key1, "Changing serviceIdentity invalidates historyKey");

    CompileOptions diffProgRev = reuseOpts;
    for (ProgramContract& prog : diffProgRev.host.programs)
    {
        if (prog.name == "TemporalStep")
        {
            prog.revision = 2u;
        }
    }
    const NameID keyDiffProg =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, diffProgRev)
            .candidate.registry.Find("TemporalAccumFeature")
            ->historyKey;
    ok = ok && Expect(!keyDiffProg.IsNone() && keyDiffProg != key1, "Changing program revision invalidates historyKey");

    CompileOptions diffPolicyRev                    = reuseOpts;
    diffPolicyRev.host.historyPolicy.policyRevision = 2u;
    const NameID keyDiffPolicy =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, diffPolicyRev)
            .candidate.registry.Find("TemporalAccumFeature")
            ->historyKey;
    ok = ok && Expect(!keyDiffPolicy.IsNone() && keyDiffPolicy != key1, "Changing policyRevision invalidates historyKey");

    CompileOptions diffMode   = reuseOpts;
    diffMode.host.historyMode = HistoryExecutionMode::eHostManaged;
    const NameID keyDiffMode =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, diffMode)
            .candidate.registry.Find("TemporalAccumFeature")
            ->historyKey;
    ok = ok && Expect(!keyDiffMode.IsNone() && keyDiffMode != key1, "Changing historyMode invalidates historyKey");

    // Missing offline program contract must force fresh empty historyKey even if allowHistoryReuse=true.
    CompileOptions deferredOpts               = reuseOpts;
    deferredOpts.host.requireProgramContracts = false;
    deferredOpts.host.programs.clear();
    const CompileResult deferredRes =
        compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/TemporalHost/TemporalAccum.zrl", registry, {}, deferredOpts);
    ok = ok
      && Expect(deferredRes.Succeeded() && deferredRes.candidate.registry.Find("TemporalAccumFeature")->historyKey.IsNone(),
                "Deferred program contract forces empty historyKey");

    // 3. Semantic change in pass expression changes historyKey while downstream Post change keeps Accum key identical.
    const CompileResult postChanged =
        CompileText(compiler, registry, reuseOpts, "post_changed.zrl", MakeTemporalZrl(11u, true, 0u));
    const CompileResult accumChanged =
        CompileText(compiler, registry, reuseOpts, "accum_changed.zrl", MakeTemporalZrl(0u, false, 1u));
    const CompileResult baseText   = CompileText(compiler, registry, reuseOpts, "base.zrl", MakeTemporalZrl(0u, false, 0u));
    const NameID        kBase      = baseText.candidate.registry.Find("TemporalAccumFeature")->historyKey;
    const NameID        kPostEdit  = postChanged.candidate.registry.Find("TemporalAccumFeature")->historyKey;
    const NameID        kAccumEdit = accumChanged.candidate.registry.Find("TemporalAccumFeature")->historyKey;
    ok = ok && Expect(kBase == kPostEdit, "Compatible downstream edit preserves upstream TemporalAccumFeature historyKey");
    ok = ok && Expect(kBase != kAccumEdit, "Incompatible pass semantic edit changes TemporalAccumFeature historyKey");

    // 4. Negative compile diagnostics for invalid history usage.
    const CompileResult rNoInvalidPath  = CompileText(compiler, registry, opts, "no_invalid_path.zrl", R"(
        feature BadHist {
            input cut: bool;
            output color: texture<R8G8B8A8UNORM>;
            history accum: texture { format: R8G8B8A8UNORM; extent: (8, 8); usage: [Storage]; invalid: cut; };
            version accumNext = next(accum.next);
            pass P: compute {
                program: "TemporalStep";
                bind storage_image("PrevHistory") = accum.prev;
                bind storage_image("NextHistory") = accumNext full_write;
                bind value("HistoryValidParam") = true;
                bind value("StepParam") = 1;
                bind value("SeedParam") = 1;
                dispatch(1, 1, 1) workgroup(8, 8, 1);
            }
            output color = accumNext;
        }
        pipeline P { input cut: bool; step S: BadHist { cut = cut; } result S.color; }
    )");
    ok                                  = ok
                                       && Expect(!rNoInvalidPath.Succeeded() && HasDiagnostic(rNoInvalidPath, "ZRL5063"),
                                                 "Negative: reading accum.prev without accum.valid/accum.invalid rejected with ZRL5063");

    const CompileResult rBareHist       = CompileText(compiler, registry, opts, "bare_hist.zrl", R"(
        feature BadBare {
            output color: texture<R8G8B8A8UNORM>;
            history accum: texture { format: R8G8B8A8UNORM; extent: (8, 8); usage: [Storage]; };
            version accumNext = next(accum);
            output color = accumNext;
        }
        pipeline P { step S: BadBare {} result S.color; }
    )");
    ok                                  = ok
                                       && Expect(!rBareHist.Succeeded() && HasDiagnostic(rBareHist, "ZRL5061"),
                                                 "Negative: unqualified history reference rejected with ZRL5061");

    const CompileResult rWritePrev      = CompileText(compiler, registry, opts, "write_prev.zrl", R"(
        feature BadPrev {
            output color: texture<R8G8B8A8UNORM>;
            history accum: texture { format: R8G8B8A8UNORM; extent: (8, 8); usage: [Storage]; };
            version bad = next(accum.prev);
            output color = bad;
        }
        pipeline P { step S: BadPrev {} result S.color; }
    )");
    ok                                  = ok
                                       && Expect(!rWritePrev.Succeeded() && HasDiagnostic(rWritePrev, "ZRL5065"),
                                                 "Negative: writing read-only accum.prev rejected with ZRL5065");

    const CompileResult rNonHistQual    = CompileText(compiler, registry, opts, "non_hist_qual.zrl", R"(
        feature BadQual {
            input target: image;
            output color: texture<R8G8B8A8UNORM>;
            import dst = texture(target, contents: undefined);
            version dstW = next(dst.next);
            output color = dstW;
        }
        pipeline P { input target: image; step S: BadQual { target = target; } result S.color; }
    )");
    ok                                  = ok
                                       && Expect(!rNonHistQual.Succeeded() && HasDiagnostic(rNonHistQual, "ZRL5060"),
                                                 "Negative: .next qualifier on non-history resource rejected with ZRL5060");

    const CompileResult rBadInvalidFlag = CompileText(compiler, registry, opts, "bad_invalid_flag.zrl", R"(
        feature BadFlag {
            input stepDelta: uint32;
            output color: texture<R8G8B8A8UNORM>;
            history accum: texture { format: R8G8B8A8UNORM; extent: (8, 8); usage: [Storage]; invalid: stepDelta; };
            version accumNext = next(accum.next);
            pass P: compute {
                program: "TemporalStep";
                bind storage_image("PrevHistory") = accum.prev;
                bind storage_image("NextHistory") = accumNext full_write;
                bind value("HistoryValidParam") = accum.valid;
                bind value("StepParam") = stepDelta;
                bind value("SeedParam") = 1;
                dispatch(1, 1, 1) workgroup(8, 8, 1);
            }
            output color = accumNext;
        }
        pipeline P { input stepDelta: uint32; step S: BadFlag { stepDelta = stepDelta; } result S.color; }
    )");
    ok                                  = ok
                                       && Expect(!rBadInvalidFlag.Succeeded() && HasDiagnostic(rBadInvalidFlag, "ZRL5062"),
                                                 "Negative: non-bool history invalid flag rejected with ZRL5062");

    const CompileResult rCullHist       = CompileText(compiler, registry, opts, "cull_hist.zrl", R"(
        feature BadCull {
            allow_culling;
            output color: texture<R8G8B8A8UNORM>;
            history accum: texture { format: R8G8B8A8UNORM; extent: (8, 8); usage: [Storage]; };
            version accumNext = next(accum.next);
            pass P: compute {
                program: "TemporalStep";
                bind storage_image("PrevHistory") = accum.prev;
                bind storage_image("NextHistory") = accumNext full_write;
                bind value("HistoryValidParam") = accum.valid;
                bind value("StepParam") = 1;
                bind value("SeedParam") = 1;
                dispatch(1, 1, 1) workgroup(8, 8, 1);
            }
            output color = accumNext;
        }
        pipeline P { step S: BadCull {} result S.color; }
    )");
    ok                                  = ok
                                       && Expect(!rCullHist.Succeeded() && HasDiagnostic(rCullHist, "ZRL5028"),
                                                 "Negative: allow_culling on history feature rejected with ZRL5028");

    return ok;
}

bool TestControlledReadWriteRetirementAndStandaloneLifecycle()
{
    bool                     ok = true;
    ControlledDestructionLog destructionLog;
    HeapVector<uint64_t>     allocatedHistoryTexIds;

    {
        ControlledRHI* const   rhi = ZEN_NEW() ControlledRHI(destructionLog);
        RHICommandListExecutor executor(rhi, RHIExecutionMode::eInline);
        RDGContext             context(executor);
        PersistentHistoryStore store(executor, context);

        Compiler              compiler;
        RenderFeatureRegistry profileRegistry;
        RenderFeatureRegistry registry;
        CompileOptions        opts;
        std::string           canonical;
        std::string           err;
        ok                                 = ok
                                          && Expect(profiles::BuildHostProfileRegistry("temporal", profileRegistry, canonical, err, &opts.host),
                                                    "Build temporal profile for controlled inline test");
        const RenderFeatureType* baseTexIn = profileRegistry.Find("TextureInput");
        ok                                 = ok && Expect(baseTexIn != nullptr, "Find TextureInput in temporal profile");
        if (baseTexIn != nullptr)
        {
            RenderFeatureType keyedTextureInput = *baseTexIn;
            keyedTextureInput.historyKey        = "TextureInput.v1";
            ok = ok && Expect(registry.Register(std::move(keyedTextureInput)), "Register keyed TextureInput");
        }

        const ProgramContract*    stepContract = opts.host.FindProgram("TemporalStep");
        const ProgramContract*    postContract = opts.host.FindProgram("TemporalPost");
        RHIResourcePtr<RHIShader> stepShader   = CreateControlledComputeShader(executor, *stepContract);
        RHIResourcePtr<RHIShader> postShader   = CreateControlledComputeShader(executor, *postContract);

        HeapVector<HistoryEventInfo> events;
        opts.host.allowHistoryReuse = true;
        opts.host.serviceIdentity   = "controlled.inline.v1";
        opts.host.resolveShader     = [&stepShader, &postShader](NameID name) -> RHIShader* {
            RHIShader* resolved = nullptr;
            if (name == "TemporalStep")
            {
                resolved = stepShader.Get();
            }
            else if (name == "TemporalPost")
            {
                resolved = postShader.Get();
            }
            return resolved;
        };
        opts.host.queryGpuInfo = [rhi]() -> const RHIGPUInfo* {
            return &rhi->info;
        };
        opts.host.historyPolicy = store.MakePolicy(1u, [&events](const HistoryEventInfo& ev) { events.push_back(ev); });

        const CompileResult compiled =
            CompileText(compiler, registry, opts, "temporal_ctrl.zrl", MakeTemporalZrl(0u, false, 0u));
        ok = ok && Expect(compiled.Succeeded(), "Compile temporal pipeline for controlled inline test");

        Renderer renderer(context);
        ok                      = ok && Expect(renderer.Configure(compiled.candidate), "Configure renderer");
        ok                      = ok && Expect(renderer.AddView(101u) && renderer.AddView(202u), "Add views 101 and 202");

        const Image targetA     = CreateControlledTarget(executor, 8u, 8u);
        const Image targetB     = CreateControlledTarget(executor, 8u, 8u);
        const Image targetBig   = CreateControlledTarget(executor, 16u, 8u);
        const Image fallback    = CreateControlledTarget(executor, 8u, 8u);
        const Image fallbackBig = CreateControlledTarget(executor, 16u, 8u);

        // Frame 1 (view 101): invalid initial history -> allocates Tex1, submitted serial S1=1 (GPU completed=0!).
        const RDGSubmission s1 = RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, true, false, 5u, 10u);
        ok                     = ok && Expect(s1.GetStatus() == RDGSubmissionStatus::eAccepted, "F1 accepted");
        ok                     = ok
                              && Expect(events.size() == 1u && events[0].event == RenderEvent::eAccepted && !events[0].historyValid
                                            && events[0].prevTextureId == 0u && events[0].nextTextureId != 0u && !events[0].reusedNextSlot,
                                        "F1 event: eAccepted, invalid initial history, new slot Tex1");
        if (!ok || events.empty())
        {
            rhi->AdvanceAllCompletedToSubmitted();
            store.ReclaimRetired();
            ok = false;
        }
        else
        {
            const uint64_t tex1    = events.back().nextTextureId;
            const uint64_t serial1 = rhi->submitted[static_cast<size_t>(RHICommandContextType::eGraphics)];
            allocatedHistoryTexIds.push_back(tex1);
            std::printf("[Controlled:ReadWriteRetirement] F1 accepted: prev=%llu next=%llu serial=%llu completed=%llu\n",
                        static_cast<unsigned long long>(events.back().prevTextureId), static_cast<unsigned long long>(tex1),
                        static_cast<unsigned long long>(serial1),
                        static_cast<unsigned long long>(rhi->completed[static_cast<size_t>(RHICommandContextType::eGraphics)]));

            // Prepare (view 101): must emit eDiscarded and NOT advance history or allocate on top of accepted Tex1!
            {
                uint32_t          w = 8u, h = 8u, delta = 5u, seed = 10u;
                bool              en = true, cut = false;
                const RenderInput inputs[]{RenderInput::Bind("target", targetA),  RenderInput::Bind("fallback", fallback),
                                           RenderInput::Bind("width", w),         RenderInput::Bind("height", h),
                                           RenderInput::Bind("enabled", en),      RenderInput::Bind("cut", cut),
                                           RenderInput::Bind("stepDelta", delta), RenderInput::Bind("seedValue", seed)};
                ok = ok && Expect(renderer.Prepare(101u, inputs), "Prepare view 101 succeeds");
                ok = ok
                  && Expect(events.back().event == RenderEvent::eDiscarded && events.back().prevTextureId == tex1,
                            "Prepare emits eDiscarded without advancing history");
            }

            // Bypass (view 101, enabled=false): must emit NO event and NOT advance history!
            const size_t        beforeBypassEvents = events.size();
            const RDGSubmission sBypass =
                RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, false, false, 5u, 10u);
            ok = ok
              && Expect(sBypass.GetStatus() == RDGSubmissionStatus::eAccepted && events.size() == beforeBypassEvents,
                        "Bypass produces no OnSubmission and does not advance history");

            // Synchronous decline (failSubmissionAt): must emit eRejected and preserve accepted Tex1!
            rhi->failSubmissionAt = rhi->submissionAttempts + 1u;
            const RDGSubmission sDeclined =
                RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, true, false, 5u, 10u);
            rhi->failSubmissionAt = 0u;
            ok                    = ok
                                 && Expect(sDeclined.GetStatus() == RDGSubmissionStatus::eDeclined && events.back().event == RenderEvent::eRejected
                                               && events.back().prevTextureId == tex1,
                                           "Synchronous decline emits eRejected and preserves Tex1 as accepted history");

            // Frame 2 (view 101): READS Tex1, WRITES Tex2, accepted at serial S2 (GPU completed still 0!).
            const RDGSubmission s2 = RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, true, false, 5u, 10u);
            ok                     = ok && Expect(s2.GetStatus() == RDGSubmissionStatus::eAccepted, "F2 accepted");
            ok                     = ok
                                  && Expect(events.back().event == RenderEvent::eAccepted && events.back().historyValid
                                                && events.back().prevTextureId == tex1 && events.back().nextTextureId != tex1,
                                            "F2 reads Tex1 and writes distinct Tex2");
            const uint64_t tex2    = events.back().nextTextureId;
            const uint64_t serial2 = rhi->submitted[static_cast<size_t>(RHICommandContextType::eGraphics)];
            allocatedHistoryTexIds.push_back(tex2);
            std::printf("[Controlled:ReadWriteRetirement] F2 accepted: prev=%llu next=%llu serial=%llu completed=%llu\n",
                        static_cast<unsigned long long>(events.back().prevTextureId), static_cast<unsigned long long>(tex2),
                        static_cast<unsigned long long>(serial2),
                        static_cast<unsigned long long>(rhi->completed[static_cast<size_t>(RHICommandContextType::eGraphics)]));

            // CRITICAL PROOF OF READ RETIREMENT:
            // Advance GPU completed serial to serial1 (F1's WRITE of Tex1 is done),
            // while serial2 (F2's READ of Tex1!) is STILL IN FLIGHT!
            // Frame 3 MUST NOT reuse Tex1! It must allocate a 3rd texture Tex3!
            rhi->AdvanceCompletedSerial(RHICommandContextType::eGraphics, serial1);
            const RDGSubmission s3 = RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, true, false, 5u, 10u);
            ok                     = ok && Expect(s3.GetStatus() == RDGSubmissionStatus::eAccepted, "F3 accepted");
            const uint64_t tex3    = events.back().nextTextureId;
            allocatedHistoryTexIds.push_back(tex3);
            ok = ok
              && Expect(events.back().prevTextureId == tex2 && tex3 != tex1 && tex3 != tex2 && !events.back().reusedNextSlot,
                        "PROOF: After F1 write retired but F2 READ of Tex1 still unretired, F3 MUST NOT reuse Tex1");
            std::printf(
                "[Controlled:ReadWriteRetirement] F3 accepted (completed=%llu < S2=%llu): prev=%llu next=%llu reused=%s "
                "(expected Tex3 != Tex1)\n",
                static_cast<unsigned long long>(serial1), static_cast<unsigned long long>(serial2),
                static_cast<unsigned long long>(events.back().prevTextureId), static_cast<unsigned long long>(tex3),
                events.back().reusedNextSlot ? "true" : "false");

            // Now advance GPU completed serial to serial2 (BOTH F1 write AND F2 read of Tex1 are retired!).
            // Frame 4 MUST safely reuse Tex1!
            rhi->AdvanceCompletedSerial(RHICommandContextType::eGraphics, serial2);
            const RDGSubmission s4 = RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, true, false, 5u, 10u);
            ok                     = ok && Expect(s4.GetStatus() == RDGSubmissionStatus::eAccepted, "F4 accepted");
            ok                     = ok
                                  && Expect(events.back().prevTextureId == tex3 && events.back().nextTextureId == tex1
                                                && events.back().reusedNextSlot,
                                            "PROOF: Once F2 READ of Tex1 retires at serial2, F4 safely reuses Tex1");
            std::printf(
                "[Controlled:ReadWriteRetirement] F4 accepted (completed=%llu >= S2=%llu): prev=%llu next=%llu reused=%s "
                "(expected Tex1)\n",
                static_cast<unsigned long long>(serial2), static_cast<unsigned long long>(serial2),
                static_cast<unsigned long long>(events.back().prevTextureId),
                static_cast<unsigned long long>(events.back().nextTextureId), events.back().reusedNextSlot ? "true" : "false");

            // View 202 isolation check: must start invalid and allocate distinct texture from view 101.
            const RDGSubmission v2f1 =
                RenderTemporalControlled(renderer, 202u, targetB, fallback, 8u, 8u, true, false, 3u, 20u);
            ok                    = ok
                                 && Expect(v2f1.GetStatus() == RDGSubmissionStatus::eAccepted && !events.back().historyValid
                                               && events.back().viewId == 202u && events.back().nextTextureId != tex1
                                               && events.back().nextTextureId != tex2 && events.back().nextTextureId != tex3,
                                           "View 202 history isolated from view 101");
            const uint64_t v2tex1 = events.back().nextTextureId;
            allocatedHistoryTexIds.push_back(v2tex1);

            // Compatible live edit: change downstream Post bias & reorder host inputs -> both views REUSE history!
            const CompileResult compatEdit =
                CompileText(compiler, registry, opts, "temporal_compat.zrl", MakeTemporalZrl(17u, true, 0u));
            ok = ok
              && Expect(compatEdit.Succeeded() && renderer.Configure(compatEdit.candidate), "Compatible live edit succeeds");
            const RDGSubmission v1Compat =
                RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, true, false, 5u, 10u);
            ok = ok
              && Expect(v1Compat.GetStatus() == RDGSubmissionStatus::eAccepted && events.back().historyValid
                            && events.back().prevTextureId == tex1,
                        "Compatible live edit preserves view 101 live history (prev=Tex1)");
            const RDGSubmission v2Compat =
                RenderTemporalControlled(renderer, 202u, targetB, fallback, 8u, 8u, true, false, 3u, 20u);
            ok = ok
              && Expect(v2Compat.GetStatus() == RDGSubmissionStatus::eAccepted && events.back().historyValid
                            && events.back().prevTextureId == v2tex1,
                        "Compatible live edit preserves view 202 live history (prev=v2tex1)");

            // Camera cut on view 101: invalidates view 101 ONLY, view 202 unaffected!
            const RDGSubmission v1Cut =
                RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, true, true, 5u, 10u);
            ok = ok
              && Expect(v1Cut.GetStatus() == RDGSubmissionStatus::eAccepted && !events.back().historyValid
                            && events.back().prevTextureId == 0u,
                        "Camera cut invalidates view 101 history");

            // Resize on view 101: invalidates view 101 ONLY, allocates 16x8 texture!
            const RDGSubmission v1Resize =
                RenderTemporalControlled(renderer, 101u, targetBig, fallbackBig, 16u, 8u, true, false, 5u, 10u);
            ok = ok
              && Expect(v1Resize.GetStatus() == RDGSubmissionStatus::eAccepted && !events.back().historyValid
                            && events.back().prevTextureId == 0u,
                        "Resize 8x8->16x8 invalidates view 101 history");

            // Incompatible live edit (semantic change in TemporalAccumFeature): resets BOTH views & defers old textures!
            const CompileResult incompatEdit =
                CompileText(compiler, registry, opts, "temporal_incompat.zrl", MakeTemporalZrl(0u, false, 2u));
            ok = ok
              && Expect(incompatEdit.Succeeded() && renderer.Configure(incompatEdit.candidate),
                        "Incompatible live edit succeeds");
            ok = ok
              && Expect(store.LiveDeferredRetirementCount() > 0u,
                        "Incompatible edit defers unretired old textures instead of destroying them early");
            const RDGSubmission v1Reset =
                RenderTemporalControlled(renderer, 101u, targetA, fallback, 8u, 8u, true, false, 5u, 10u);
            ok = ok
              && Expect(v1Reset.GetStatus() == RDGSubmissionStatus::eAccepted && !events.back().historyValid,
                        "Incompatible live edit resets view 101 history");

            // RemoveView(101) while view 202 survives.
            ok = ok
              && Expect(renderer.RemoveView(101u) && !renderer.HasView(101u) && renderer.HasView(202u),
                        "RemoveView(101) succeeds while view 202 remains live");

            // Complete all GPU work and tear down cleanly.
            rhi->AdvanceAllCompletedToSubmitted();
            ok = ok && Expect(store.ReclaimRetired() > 0u, "ReclaimRetired releases completed deferred textures");
        }
    }

    // After Renderer + PersistentHistoryStore + RDGContext + Executor teardown, every tracked texture must be destroyed!
    for (const uint64_t id : allocatedHistoryTexIds)
    {
        ok = ok && Expect(destructionLog.Contains(id), "Teardown destroyed every allocated history texture without leaks");
    }
    return ok;
}

bool TestControlledThreadedQueuedRejectionAndLiveEditBlock()
{
    bool                     ok = true;
    ControlledDestructionLog destructionLog;
    ControlledSubmissionGate gate;

    {
        ControlledRHI* const   rhi = ZEN_NEW() ControlledRHI(destructionLog);
        RHICommandListExecutor executor(rhi, RHIExecutionMode::eThreaded);
        RDGContext             context(executor);
        PersistentHistoryStore store(executor, context);

        Compiler              compiler;
        RenderFeatureRegistry registry;
        CompileOptions        opts;
        std::string           canonical;
        std::string           err;
        ok                                   = ok
                                            && Expect(profiles::BuildHostProfileRegistry("temporal", registry, canonical, err, &opts.host), "Temporal profile");

        RHIResourcePtr<RHIShader> stepShader = CreateControlledComputeShader(executor, *opts.host.FindProgram("TemporalStep"));
        RHIResourcePtr<RHIShader> postShader = CreateControlledComputeShader(executor, *opts.host.FindProgram("TemporalPost"));

        HeapVector<HistoryEventInfo> events;
        opts.host.allowHistoryReuse = true;
        opts.host.serviceIdentity   = "controlled.threaded.v1";
        opts.host.resolveShader     = [&stepShader, &postShader](NameID name) -> RHIShader* {
            return (name == "TemporalStep") ? stepShader.Get() : ((name == "TemporalPost") ? postShader.Get() : nullptr);
        };
        opts.host.queryGpuInfo = [rhi]() -> const RHIGPUInfo* {
            return &rhi->info;
        };
        opts.host.historyPolicy      = store.MakePolicy(1u, [&events](const HistoryEventInfo& ev) { events.push_back(ev); });

        const CompileResult compiled = CompileText(compiler, registry, opts, "threaded.zrl", MakeTemporalZrl(0u, false, 0u));
        ok                           = ok && Expect(compiled.Succeeded(), "Compile threaded temporal pipeline");

        Renderer renderer(context);
        ok = ok && Expect(renderer.Configure(compiled.candidate) && renderer.AddView(1u), "Configure threaded renderer");

        const Image target   = CreateControlledTarget(executor, 8u, 8u);
        const Image fallback = CreateControlledTarget(executor, 8u, 8u);

        // Warm 3 accepted frames (Tex1, Tex2, Tex3) without completing GPU work yet so the pool holds
        // 3 distinct textures; then retire all GPU work so Tex1 and Tex2 are retired reusable slots
        // while Tex3 is the accepted baseline. This lets F_late1 and F_late2 queue behind the worker
        // gate without needing a synchronous CreateTexture round-trip to the paused RHI worker.
        uint64_t acceptedBaselineTex = 0u;
        for (uint32_t warm = 0u; warm < 3u; ++warm)
        {
            events.clear();
            const RDGSubmission fw =
                RenderTemporalControlled(renderer, 1u, target, fallback, 8u, 8u, true, false, 1u + warm, 7u);
            ok = ok && Expect(fw.IsQueued() && renderer.Poll(true), "Warm frame queued and accepted");
            ok = ok
              && Expect(events.size() == 2u && events[0].event == RenderEvent::eQueued
                            && events[1].event == RenderEvent::eAccepted,
                        "Warm frame received eQueued then eAccepted");
            if (events.size() >= 2u)
            {
                acceptedBaselineTex = events[1].nextTextureId;
            }
        }
        events.clear();

        // Advance GPU completion and refresh cached completed serials before pausing the worker thread.
        rhi->AdvanceAllCompletedToSubmitted();
        executor.PollGPUProgress();
        executor.FlushRHIThread();
        rhi->failSubmissionAt = rhi->submissionAttempts + 1u;
        rhi->beforeSubmission = [&gate]() {
            gate.OnSubmission();
        };

        const RDGSubmission f1 = RenderTemporalControlled(renderer, 1u, target, fallback, 8u, 8u, true, false, 2u, 7u);
        ok                     = ok && Expect(f1.IsQueued(), "F1 queued behind gate");
        ok = ok && Expect(gate.entered.wait_for(std::chrono::seconds(2)) == std::future_status::ready, "Worker entered gate");

        // While F1 is queued/unconfirmed: Configure (live edit) AND RemoveView MUST be rejected!
        ok = ok && Expect(!renderer.Configure(compiled.candidate), "Live edit Configure rejected while queued history pending");
        ok = ok && Expect(!renderer.RemoveView(1u), "RemoveView rejected while queued history pending");

        // Queue F2 while F1 is still provisional — F2 should provisionally chain off F1's next texture (distinct from baseline)!
        const RDGSubmission f2 = RenderTemporalControlled(renderer, 1u, target, fallback, 8u, 8u, true, false, 3u, 7u);
        ok                     = ok && Expect(f2.IsQueued(), "F2 queued while F1 still in flight");
        ok                     = ok
                              && Expect(events.size() == 2u && events[0].event == RenderEvent::eQueued && events[1].event == RenderEvent::eQueued
                                            && events[1].prevTextureId == events[0].nextTextureId && events[1].nextTextureId != acceptedBaselineTex
                                            && events[1].nextTextureId != events[0].nextTextureId,
                                        "F2 provisionally chained from F1 with 3rd distinct slot (preserving baseline)");

        // Release gate -> F1 fails on worker -> Poll(true) delivers eRejected to BOTH F1 and F2 in order!
        gate.Open();
        const bool pollHealthy = renderer.Poll(true);
        rhi->beforeSubmission  = nullptr;
        ok                     = ok && Expect(!pollHealthy, "Poll reports unhealthy context after late native rejection");
        ok                     = ok
                              && Expect(events.size() == 4u && events[2].event == RenderEvent::eRejected && events[2].frame == events[0].frame
                                            && events[3].event == RenderEvent::eRejected && events[3].frame == events[1].frame,
                                        "Late worker rejection delivers eRejected to both F1 and F2 in submission order");
        if (events.size() >= 4u)
        {
            std::printf("[Controlled:LateRejection] baselineTex=%llu F1(frame=%llu)=%s->%s F2(frame=%llu)=%s->%s\n",
                        static_cast<unsigned long long>(acceptedBaselineTex), static_cast<unsigned long long>(events[0].frame),
                        RenderEventName(events[0].event), RenderEventName(events[2].event),
                        static_cast<unsigned long long>(events[1].frame), RenderEventName(events[1].event),
                        RenderEventName(events[3].event));
        }

        // After Poll(true) drained pending handoffs, RemoveView now succeeds cleanly!
        ok = ok && Expect(renderer.RemoveView(1u), "RemoveView succeeds after pending rejection drained");
        executor.WaitDeviceIdle();
        store.ReclaimRetired();
    }

    return ok;
}

bool TestEmbeddedBuildRejectionAndHostManagedHistory()
{
    bool                     ok = true;
    ControlledDestructionLog destructionLog;

    {
        ControlledRHI* const   rhi = ZEN_NEW() ControlledRHI(destructionLog);
        RHICommandListExecutor executor(rhi, RHIExecutionMode::eInline);
        RDGContext             context(executor);
        PersistentHistoryStore store(executor, context);

        Compiler              compiler;
        RenderFeatureRegistry registry;
        CompileOptions        standaloneOpts;
        std::string           canonical;
        std::string           err;
        ok = ok
          && Expect(profiles::BuildHostProfileRegistry("temporal", registry, canonical, err, &standaloneOpts.host),
                    "Temporal profile for embedded test");

        RHIResourcePtr<RHIShader> stepShader =
            CreateControlledComputeShader(executor, *standaloneOpts.host.FindProgram("TemporalStep"));
        RHIResourcePtr<RHIShader> postShader =
            CreateControlledComputeShader(executor, *standaloneOpts.host.FindProgram("TemporalPost"));

        HeapVector<HistoryEventInfo> events;
        standaloneOpts.host.resolveShader = [&stepShader, &postShader](NameID name) -> RHIShader* {
            return (name == "TemporalStep") ? stepShader.Get() : ((name == "TemporalPost") ? postShader.Get() : nullptr);
        };
        standaloneOpts.host.queryGpuInfo = [rhi]() -> const RHIGPUInfo* {
            return &rhi->info;
        };
        standaloneOpts.host.historyPolicy =
            store.MakePolicy(1u, [&events](const HistoryEventInfo& ev) { events.push_back(ev); });
        standaloneOpts.host.historyMode = HistoryExecutionMode::eStandalone;

        const Image       target        = CreateControlledTarget(executor, 8u, 8u);
        const Image       fallback      = CreateControlledTarget(executor, 8u, 8u);
        uint32_t          w = 8u, h = 8u, delta = 4u, seed = 9u;
        bool              en = true, cut = false;
        const RenderInput inputs[]{RenderInput::Bind("target", target),   RenderInput::Bind("fallback", fallback),
                                   RenderInput::Bind("width", w),         RenderInput::Bind("height", h),
                                   RenderInput::Bind("enabled", en),      RenderInput::Bind("cut", cut),
                                   RenderInput::Bind("stepDelta", delta), RenderInput::Bind("seedValue", seed)};

        // 1. Embedded Renderer::Build MUST reject eStandalone automatic history BEFORE recording ANY pass!
        {
            const CompileResult standaloneCompiled =
                CompileText(compiler, registry, standaloneOpts, "embedded_auto.zrl", MakeTemporalZrl(0u, false, 0u));
            ok = ok && Expect(standaloneCompiled.Succeeded(), "Compile standalone temporal pipeline");

            Renderer renderer(context);
            ok = ok
              && Expect(renderer.Configure(standaloneCompiled.candidate) && renderer.AddView(7u),
                        "Configure standalone temporal renderer");

            RenderGraph hostGraph(context, "HostEmbeddedReject");
            ok               = ok && Expect(hostGraph.Begin(), "Begin hostGraph");
            const bool built = renderer.Build(hostGraph, 7u, inputs);
            ok               = ok && Expect(!built, "Embedded Renderer::Build rejects automatic standalone history");
            ok               = ok
                            && Expect(hostGraph.GetResult().code == RDGErrorCode::eLifecycle,
                                      "Embedded rejection records RDGErrorCode::eLifecycle");
            ok               = ok
                            && Expect(hostGraph.GetCompileStats().passCount == 0u && hostGraph.GetCompileStats().nodeCount == 0u,
                                      "Embedded rejection occurs BEFORE recording any pass into hostGraph");
            ok               = ok
                            && Expect(events.empty() && store.StagedHostUpdateCount() == 0u,
                                      "Embedded rejection leaves zero staged history state");
            hostGraph.Reset();
        }

        // 2. Embedded Renderer::Build with HistoryExecutionMode::eHostManaged supports real host-managed history!
        {
            CompileOptions hostManagedOpts   = standaloneOpts;
            hostManagedOpts.host.historyMode = HistoryExecutionMode::eHostManaged;
            const CompileResult hmCompiled =
                CompileText(compiler, registry, hostManagedOpts, "embedded_host_managed.zrl", MakeTemporalZrl(0u, false, 0u));
            ok = ok && Expect(hmCompiled.Succeeded(), "Compile host-managed temporal pipeline");

            Renderer renderer(context);
            ok = ok
              && Expect(renderer.Configure(hmCompiled.candidate) && renderer.AddView(9u), "Configure host-managed renderer");

            // Host Prepare + DiscardHostBuild -> eDiscarded, never advances!
            RenderGraph hostGraph(context, "HostEmbeddedManaged");
            ok = ok
              && Expect(hostGraph.Begin() && renderer.Build(hostGraph, 9u, inputs) && hostGraph.End()
                            && context.Prepare(hostGraph),
                        "Host-managed embedded Build + Prepare succeeds");
            ok = ok && Expect(store.StagedHostUpdateCount() == 1u, "Host store captured 1 staged update");
            store.DiscardHostBuild();
            ok = ok
              && Expect(events.size() == 1u && events.back().event == RenderEvent::eDiscarded
                            && store.StagedHostUpdateCount() == 0u,
                        "DiscardHostBuild delivers eDiscarded without advancing history");
            hostGraph.Reset();

            // Host Submit F1 -> eAccepted (TexA, invalid initial history).
            ok                       = ok
                                    && Expect(hostGraph.Begin() && renderer.Build(hostGraph, 9u, inputs) && hostGraph.End(),
                                              "Host-managed F1 Build+End succeeds");
            const RDGSubmission sub1 = context.Submit(hostGraph);
            store.OnHostSubmitted(sub1);
            hostGraph.Reset();
            ok                       = ok
                                    && Expect(sub1.GetStatus() == RDGSubmissionStatus::eAccepted && events.back().event == RenderEvent::eAccepted
                                                  && !events.back().historyValid && events.back().nextTextureId != 0u,
                                              "Host-managed F1 accepted");
            const uint64_t hmTex1    = events.back().nextTextureId;
            const uint64_t hmSerial1 = rhi->submitted[static_cast<size_t>(RHICommandContextType::eGraphics)];

            // Host Submit declined -> eRejected, preserves hmTex1!
            rhi->failSubmissionAt           = rhi->submissionAttempts + 1u;
            ok                              = ok
                                           && Expect(hostGraph.Begin() && renderer.Build(hostGraph, 9u, inputs) && hostGraph.End(),
                                                     "Host-managed declined Build+End succeeds");
            const RDGSubmission subDeclined = context.Submit(hostGraph);
            rhi->failSubmissionAt           = 0u;
            store.OnHostSubmitted(subDeclined);
            hostGraph.Reset();
            ok = ok
              && Expect(subDeclined.GetStatus() == RDGSubmissionStatus::eDeclined
                            && events.back().event == RenderEvent::eRejected && events.back().prevTextureId == hmTex1,
                        "Host-managed decline delivers eRejected and preserves hmTex1");

            // Host Submit F2 -> reads hmTex1, writes hmTex2!
            ok                       = ok
                                    && Expect(hostGraph.Begin() && renderer.Build(hostGraph, 9u, inputs) && hostGraph.End(),
                                              "Host-managed F2 Build+End succeeds");
            const RDGSubmission sub2 = context.Submit(hostGraph);
            store.OnHostSubmitted(sub2);
            hostGraph.Reset();
            ok                       = ok
                                    && Expect(sub2.GetStatus() == RDGSubmissionStatus::eAccepted && events.back().event == RenderEvent::eAccepted
                                                  && events.back().historyValid && events.back().prevTextureId == hmTex1
                                                  && events.back().nextTextureId != hmTex1,
                                              "Host-managed F2 reads hmTex1 and writes distinct hmTex2");
            const uint64_t hmTex2    = events.back().nextTextureId;
            const uint64_t hmSerial2 = rhi->submitted[static_cast<size_t>(RHICommandContextType::eGraphics)];

            // Host-managed read retirement proof: serial1 done, serial2 NOT done -> F3 MUST NOT reuse hmTex1!
            rhi->AdvanceCompletedSerial(RHICommandContextType::eGraphics, hmSerial1);
            ok                       = ok
                                    && Expect(hostGraph.Begin() && renderer.Build(hostGraph, 9u, inputs) && hostGraph.End(),
                                              "Host-managed F3 Build+End succeeds");
            const RDGSubmission sub3 = context.Submit(hostGraph);
            store.OnHostSubmitted(sub3);
            hostGraph.Reset();
            ok = ok
              && Expect(events.back().prevTextureId == hmTex2 && events.back().nextTextureId != hmTex1
                            && !events.back().reusedNextSlot,
                        "Host-managed F3 refuses unsafe reuse of hmTex1 while F2 read unretired");

            // Advance to hmSerial2 -> F4 reuses hmTex1!
            rhi->AdvanceCompletedSerial(RHICommandContextType::eGraphics, hmSerial2);
            ok                       = ok
                                    && Expect(hostGraph.Begin() && renderer.Build(hostGraph, 9u, inputs) && hostGraph.End(),
                                              "Host-managed F4 Build+End succeeds");
            const RDGSubmission sub4 = context.Submit(hostGraph);
            store.OnHostSubmitted(sub4);
            hostGraph.Reset();
            ok = ok
              && Expect(events.back().nextTextureId == hmTex1 && events.back().reusedNextSlot,
                        "Host-managed F4 safely reuses hmTex1 after read retirement completes");

            rhi->AdvanceAllCompletedToSubmitted();
            store.ReclaimRetired();
        }
    }

    return ok;
}

bool TestReviewRegressions()
{
    bool                     ok = true;
    ControlledDestructionLog destructionLog;

    {
        ControlledRHI* const   rhi = ZEN_NEW() ControlledRHI(destructionLog);
        RHICommandListExecutor executor(rhi, RHIExecutionMode::eInline);
        RDGContext             context(executor);
        PersistentHistoryStore store(executor, context);

        Compiler              compiler;
        RenderFeatureRegistry registry;
        CompileOptions        baseOpts;
        std::string           canonical;
        std::string           err;
        ok = ok
          && Expect(profiles::BuildHostProfileRegistry("temporal", registry, canonical, err, &baseOpts.host),
                    "Build temporal profile for review regressions");

        RHIResourcePtr<RHIShader> stepShader =
            CreateControlledComputeShader(executor, *baseOpts.host.FindProgram("TemporalStep"));
        RHIResourcePtr<RHIShader> postShader =
            CreateControlledComputeShader(executor, *baseOpts.host.FindProgram("TemporalPost"));
        baseOpts.host.resolveShader = [&stepShader, &postShader](NameID name) -> RHIShader* {
            return (name == "TemporalStep") ? stepShader.Get() : ((name == "TemporalPost") ? postShader.Get() : nullptr);
        };
        baseOpts.host.queryGpuInfo = [rhi]() -> const RHIGPUInfo* {
            return &rhi->info;
        };

        const Image tgt8 = CreateControlledTarget(executor, 8u, 8u);
        const Image fb8  = CreateControlledTarget(executor, 8u, 8u);

        // 1. Missing captureRetirement / isRetired / retireTexture MUST fail before recording!
        {
            CompileOptions partialOpts               = baseOpts;
            partialOpts.host.historyPolicy           = store.MakePolicy(1u);
            partialOpts.host.historyPolicy.isRetired = nullptr;
            const CompileResult compiled =
                CompileText(compiler, registry, partialOpts, "incomplete_policy.zrl", MakeTemporalZrl(0u, false, 0u));
            Renderer renderer(context);
            ok                                 = ok
                                              && Expect(compiled.Succeeded() && renderer.Configure(compiled.candidate) && renderer.AddView(1u),
                                                        "Configure incomplete-policy regression");
            const uint32_t      attemptsBefore = rhi->submissionAttempts;
            const RDGSubmission sub            = RenderTemporalControlled(renderer, 1u, tgt8, fb8, 8u, 8u, true, false, 1u, 1u);
            ok                                 = ok
                                              && Expect(!sub.IsSubmitted() && rhi->submissionAttempts == attemptsBefore,
                                                        "Incomplete history policy (missing isRetired) fails before recording");
        }

        // 2. Repeated Prepare() with varied extents must reclaim unused slots without unbounded growth!
        {
            CompileOptions prepOpts     = baseOpts;
            prepOpts.host.historyPolicy = store.MakePolicy(1u);
            const CompileResult compiled =
                CompileText(compiler, registry, prepOpts, "varied_prepare.zrl", MakeTemporalZrl(0u, false, 0u));
            Renderer renderer(context);
            ok                         = ok
                                      && Expect(compiled.Succeeded() && renderer.Configure(compiled.candidate) && renderer.AddView(2u),
                                                "Configure varied-Prepare regression");

            const uint64_t allocBefore = store.TotalAllocatedTextures();
            for (uint32_t k = 0u; k < 6u; ++k)
            {
                const uint32_t    w   = 8u + k * 2u;
                const uint32_t    h   = 8u + k;
                const Image       tgt = CreateControlledTarget(executor, w, h);
                const Image       fb  = CreateControlledTarget(executor, w, h);
                uint32_t          d   = 1u;
                uint32_t          s   = 1u;
                bool              en  = true;
                bool              cut = false;
                const RenderInput inputs[]{RenderInput::Bind("target", tgt),  RenderInput::Bind("fallback", fb),
                                           RenderInput::Bind("width", w),     RenderInput::Bind("height", h),
                                           RenderInput::Bind("enabled", en),  RenderInput::Bind("cut", cut),
                                           RenderInput::Bind("stepDelta", d), RenderInput::Bind("seedValue", s)};
                ok = ok && Expect(renderer.Prepare(2u, inputs), "Varied-extent Prepare succeeds");
            }
            const uint64_t allocDelta      = store.TotalAllocatedTextures() - allocBefore;
            const uint64_t liveUnreclaimed = store.TotalAllocatedTextures() - store.TotalReclaimedTextures();
            ok                             = ok
                                          && Expect(allocDelta == 6u && liveUnreclaimed == 0u && store.LiveDeferredRetirementCount() == 0u,
                                                    "Repeated Prepare with varied extents reclaims discarded slots with zero unbounded growth");
        }

        // 3. Buggy allocator returning a live/accepted slot during camera cut MUST be rejected before recording!
        {
            Image                      leakedFirstTex;
            bool                       returnLiveSlot    = false;
            CompileOptions             aliasOpts         = baseOpts;
            const HistoryStoragePolicy basePolicy        = store.MakePolicy(1u);
            aliasOpts.host.historyPolicy                 = basePolicy;
            aliasOpts.host.historyPolicy.allocateTexture = [&basePolicy, &leakedFirstTex,
                                                            &returnLiveSlot](const HistoryTextureRequest& req) -> Image {
                Image tex;
                if (returnLiveSlot && leakedFirstTex)
                {
                    tex = leakedFirstTex;
                }
                else
                {
                    tex = basePolicy.allocateTexture(req);
                    if (!leakedFirstTex)
                    {
                        leakedFirstTex = tex;
                    }
                }
                return tex;
            };
            const CompileResult compiled =
                CompileText(compiler, registry, aliasOpts, "cut_alias.zrl", MakeTemporalZrl(0u, false, 0u));
            Renderer renderer(context);
            ok                     = ok
                                  && Expect(compiled.Succeeded() && renderer.Configure(compiled.candidate) && renderer.AddView(3u),
                                            "Configure cut-alias regression");

            const RDGSubmission f1 = RenderTemporalControlled(renderer, 3u, tgt8, fb8, 8u, 8u, true, false, 1u, 1u);
            ok                     = ok && Expect(f1.GetStatus() == RDGSubmissionStatus::eAccepted, "Cut-alias F1 accepted");
            returnLiveSlot         = true;
            const uint32_t      attemptsBefore = rhi->submissionAttempts;
            const RDGSubmission f2Cut          = RenderTemporalControlled(renderer, 3u, tgt8, fb8, 8u, 8u, true, true, 1u, 1u);
            ok                                 = ok
                                              && Expect(!f2Cut.IsSubmitted() && rhi->submissionAttempts == attemptsBefore,
                                                        "Allocator returning live accepted slot during camera cut rejected before recording");
            leakedFirstTex.Reset();
            rhi->AdvanceAllCompletedToSubmitted();
        }

        // 4. Embedded RemoveView BEFORE host settlement preserves staged texture until host submission + GPU retirement!
        {
            HeapVector<HistoryEventInfo> hmEvents;
            CompileOptions               hmOpts = baseOpts;
            hmOpts.host.historyMode             = HistoryExecutionMode::eHostManaged;
            hmOpts.host.historyPolicy =
                store.MakePolicy(1u, [&hmEvents](const HistoryEventInfo& ev) { hmEvents.push_back(ev); });
            const CompileResult compiled =
                CompileText(compiler, registry, hmOpts, "embedded_remove_before_submit.zrl", MakeTemporalZrl(0u, false, 0u));
            Renderer renderer(context);
            ok = ok
              && Expect(compiled.Succeeded() && renderer.Configure(compiled.candidate) && renderer.AddView(44u),
                        "Configure embedded RemoveView-before-submit regression");

            RenderGraph       hostGraph(context, "HostRemoveBeforeSubmit");
            uint32_t          w = 8u, h = 8u, d = 3u, s = 5u;
            bool              en = true, cut = false;
            const RenderInput inputs[]{RenderInput::Bind("target", tgt8), RenderInput::Bind("fallback", fb8),
                                       RenderInput::Bind("width", w),     RenderInput::Bind("height", h),
                                       RenderInput::Bind("enabled", en),  RenderInput::Bind("cut", cut),
                                       RenderInput::Bind("stepDelta", d), RenderInput::Bind("seedValue", s)};
            const size_t      createdCountBefore = rhi->createdTextureIds.size();
            ok                                   = ok
                                                && Expect(hostGraph.Begin() && renderer.Build(hostGraph, 44u, inputs) && hostGraph.End(),
                                                          "Embedded Build+End before RemoveView succeeds");
            ok = ok && Expect(rhi->createdTextureIds.size() > createdCountBefore, "Embedded Build allocated history texture");
            const uint64_t stagedTexId = rhi->createdTextureIds.back();

            // Destroy the view BEFORE submitting hostGraph!
            ok = ok && Expect(renderer.RemoveView(44u) && !renderer.HasView(44u), "RemoveView(44) before host Submit succeeds");
            ok = ok
              && Expect(!destructionLog.Contains(stagedTexId),
                        "Staged embedded history texture stays alive after RemoveView before host submission");

            // Now submit hostGraph (GPU completed serial is still behind submitted!).
            const RDGSubmission sub = context.Submit(hostGraph);
            store.OnHostSubmitted(sub);
            hostGraph.Reset();
            ok = ok
              && Expect(sub.GetStatus() == RDGSubmissionStatus::eAccepted && hmEvents.size() == 1u
                            && hmEvents[0].event == RenderEvent::eAccepted && hmEvents[0].nextTextureId == stagedTexId,
                        "Host submission settles callback even after RemoveView");
            ok = ok
              && Expect(!destructionLog.Contains(stagedTexId) && store.LiveDeferredRetirementCount() > 0u,
                        "Staged embedded history texture stays deferred until GPU retirement completes");

            // Now advance GPU completion and reclaim -> texture is finally destroyed!
            rhi->AdvanceAllCompletedToSubmitted();
            store.ReclaimRetired();
            ok = ok
              && Expect(destructionLog.Contains(stagedTexId) && store.LiveDeferredRetirementCount() == 0u,
                        "Staged embedded history texture cleanly destroyed after GPU retirement");
        }
    }

    return ok;
}
} // namespace

int main()
{
    bool ok = true;
    ok      = ok && TestCompilerHistoryDiagnosticsAndKeys();
    ok      = ok && TestControlledReadWriteRetirementAndStandaloneLifecycle();
    ok      = ok && TestControlledThreadedQueuedRejectionAndLiveEditBlock();
    ok      = ok && TestEmbeddedBuildRejectionAndHostManagedHistory();
    ok      = ok && TestReviewRegressions();

    if (ok)
    {
        std::printf("ZenRenderLangTemporalUnitTests PASSED\n");
    }
    return ok ? 0 : 1;
}
