#pragma once

#include "ZenFoundation/Templates/HeapVector.h"
#include "ZenFoundation/Templates/NameID.h"
#include "ZenRender/Renderer/RenderPipeline.h"
#include "ZenRHI/RHICommon.h"
#include "ZenRHI/RHIResource.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace zen::zrl
{
enum class ProgramBindingKind : uint8_t
{
    eSampledTexture = 0,
    eStorageImage,
    eStorageBuffer,
    eUniformBuffer,
    eSampler,
    eValue
};

enum class DispatchDomain : uint8_t
{
    e1D = 0, // Shader indexes X only (requires gy == 1, gz == 1, wy == 1, wz == 1).
    e2D,     // Shader indexes X and Y (requires gz == 1, wz == 1).
    e3D      // Shader indexes X, Y, and Z.
};

enum class ProgramValueScalarKind : uint8_t
{
    eAny = 0,
    eBool,
    eUInt32,
    eFloat
};

enum class FragmentOutputType : uint8_t
{
    eFloat = 0,
    eUInt,
    eSInt
};

struct ProgramColorOutputContract
{
    uint32_t           location{0u};
    FragmentOutputType type{FragmentOutputType::eFloat};
};

struct ProgramBindingContract
{
    std::string        name;
    ProgramBindingKind kind{ProgramBindingKind::eStorageBuffer};
    bool               readable{true};
    bool               writable{false};
    // For eSampledTexture: true for combined sampler+texture (sampler2D), false for separate texture2D.
    bool combinedSampler{true};
    // For eValue / eUniformBuffer scalar bindings: uniform block byte size and required scalar kind.
    uint32_t               valueByteSize{0u};
    ProgramValueScalarKind valueScalarKind{ProgramValueScalarKind::eAny};
    // For eStorageBuffer bindings: element stride in bytes used for linear bounds/coverage checks.
    uint32_t elementByteSize{4u};
    // For eStorageImage bindings: required image format (eUndefined means unspecified).
    DataFormat storageImageFormat{DataFormat::eUndefined};
    uint32_t   arraySize{1u};
};

// Host-declared per-binding constraints merged with shader reflection.
struct ProgramBindingConstraint
{
    std::string            name;
    ProgramValueScalarKind valueScalarKind{ProgramValueScalarKind::eAny};
    uint32_t               elementByteSize{4u};
    DataFormat             storageImageFormat{DataFormat::eUndefined};
};

// Host-declared program-level constraints merged with shader reflection.
struct ProgramConstraints
{
    DispatchDomain dispatchDomain{DispatchDomain::e1D};
    bool           boundsChecked{false};
    // Explicit host guarantee that a fullscreen raster fragment shader writes every pixel without discard/kill.
    bool guaranteesFullRasterCoverage{false};
    // Optional name of a uint32 scalar value binding that supplies the shader's checked linear element count.
    std::string                          elementCountBinding;
    uint32_t                             defaultElementByteSize{4u};
    uint64_t                             revision{1u};
    HeapVector<ProgramBindingConstraint> bindings;
};

// Offline and runtime contract for a host-supplied shader program.
struct ProgramContract
{
    std::string                            name;
    RHIFlags<RHIShaderStageFlagBits>       stages;
    DispatchDomain                         dispatchDomain{DispatchDomain::e1D};
    std::array<uint32_t, 3>                workgroupSize{0u, 0u, 0u};
    bool                                   boundsChecked{false};
    bool                                   guaranteesFullRasterCoverage{false};
    std::string                            elementCountBinding;
    bool                                   hasVertexInputs{false};
    bool                                   hasColorOutputInfo{false};
    HeapVector<ProgramColorOutputContract> colorOutputs;
    uint64_t                               revision{1u};
    HeapVector<ProgramBindingContract>     bindings;

    const ProgramBindingContract*     FindBinding(std::string_view bindingName) const;
    const ProgramColorOutputContract* FindColorOutput(uint32_t location) const;
};

struct DeviceLimits
{
    std::array<uint32_t, 3> maxComputeWorkGroupSize{128u, 128u, 64u};
    uint32_t                maxComputeWorkGroupInvocations{128u};
    std::array<uint32_t, 3> maxComputeWorkGroupCount{65535u, 65535u, 65535u};
    uint32_t                maxStorageBufferRange{128u * 1024u * 1024u};
    uint32_t                maxColorAttachments{4u};
    uint32_t                maxBoundDescriptorSets{4u};
    uint32_t                maxTextureDimension2D{16384u};

    static DeviceLimits FromGPUInfo(const RHIGPUInfo& gpu);
};

enum class HistoryExecutionMode : uint8_t
{
    eStandalone = 0, // Renderer::Render / Renderer::Prepare owns submission and TrackHistory.
    eHostManaged     // Embedded Renderer::Build: host owns submission, history handoff, and retirement.
};

struct HistoryTextureRequest
{
    uint64_t                          viewId{0u};
    NameID                            instancePath;
    NameID                            resourceName;
    uint32_t                          width{0u};
    uint32_t                          height{0u};
    DataFormat                        format{DataFormat::eUndefined};
    RHIFlags<RHITextureUsageFlagBits> usageFlags;
};

struct HistoryEventInfo
{
    uint64_t        viewId{0u};
    NameID          instancePath;
    NameID          resourceName;
    uint64_t        frame{0u};
    rc::RenderEvent event{rc::RenderEvent::eDiscarded};
    uint64_t        prevTextureId{0u};
    uint64_t        nextTextureId{0u};
    bool            historyValid{false};
    bool            reusedNextSlot{false};
};

// Reusable host-owned persistent storage policy for authored history resources.
// Lifetime contract:
// - All callbacks execute on the render owner.
// - Allocated textures and retirement services must remain valid through recorded graphs and GPU retirement.
// - In eHostManaged mode, registerHostManagedUpdate stages each participating feature's submission callback
//   so the host delivers eDiscarded / eQueued / eAccepted / eRejected and merges ResourceRetirement.
struct HistoryStoragePolicy
{
    using HostSubmissionCallback = std::function<void(rc::RenderEvent, const rc::ResourceRetirement*)>;

    uint64_t                                                                       policyRevision{1u};
    std::function<RHIResourcePtr<RHITexture>(const HistoryTextureRequest&)>        allocateTexture;
    std::function<rc::ResourceRetirement()>                                        captureRetirement;
    std::function<bool(const rc::ResourceRetirement&)>                             isRetired;
    std::function<void(RHIResourcePtr<RHITexture>, const rc::ResourceRetirement&)> retireTexture;
    std::function<bool(uint64_t viewId, NameID instancePath, uint64_t frame, HostSubmissionCallback callback)>
                                                 registerHostManagedUpdate;
    std::function<void(const HistoryEventInfo&)> onHistoryEvent;
};

// Host-supplied contracts and runtime resolution callbacks for authored pass features.
// Lifetime contract:
// - Program metadata and device limits are copied into immutable compiled descriptions.
// - Runtime resolvers (resolveShader, resolveSampler, queryGpuInfo, historyPolicy) are captured by candidate factories.
// - Any borrowed RHIShader*, RHISampler*, RHIGPUInfo*, or host history storage must remain owned by the
//   host and outlive all recorded graphs and pending GPU retirement.
// - History reuse across Renderer::Configure is disabled by default (empty historyKey). Set allowHistoryReuse = true
//   with a non-empty serviceIdentity (and offline ProgramContracts with nonzero revisions) ONLY when all factory
//   captures and host services remain valid across compatible replacements.
struct HostContract
{
    HeapVector<ProgramContract>        programs;
    HeapVector<std::string>            samplers;
    std::optional<DeviceLimits>        deviceLimits;
    bool                               requireProgramContracts{false};
    uint64_t                           contractRevision{1u};
    bool                               allowHistoryReuse{false};
    std::string                        serviceIdentity;
    HistoryExecutionMode               historyMode{HistoryExecutionMode::eStandalone};
    HistoryStoragePolicy               historyPolicy;
    std::function<RHIShader*(NameID)>  resolveShader;
    std::function<RHISampler*(NameID)> resolveSampler;
    std::function<const RHIGPUInfo*()> queryGpuInfo;

    const ProgramContract* FindProgram(std::string_view programName) const;
    bool                   HasSampler(std::string_view samplerName) const;
};

// Parses SPIR-V OpExecutionMode LocalSize from a compute stage bytecode buffer.
bool ExtractComputeWorkgroupSizeFromSpirv(std::span<const uint8_t> spirvBytes, std::array<uint32_t, 3>& outLocalSize);

// Parses SPIR-V OpTypeImage format for a named storage image variable.
bool ExtractStorageImageFormatFromSpirv(std::span<const uint8_t> spirvBytes,
                                        std::string_view         bindingName,
                                        DataFormat&              outFormat);

// Parses fragment SPIR-V OpVariable Output locations and scalar classes (excluding BuiltIns).
bool ExtractFragmentColorOutputsFromSpirv(std::span<const uint8_t>                spirvBytes,
                                          HeapVector<ProgramColorOutputContract>& outOutputs);

// Parses vertex SPIR-V OpVariable Input declarations (excluding BuiltIns) to detect vertex attributes.
bool ExtractVertexHasInputsFromSpirv(std::span<const uint8_t> spirvBytes, bool& outHasInputs);

// Parses fragment SPIR-V for discard/kill/demote/terminate instructions.
bool ExtractFragmentMayDiscardFromSpirv(std::span<const uint8_t> spirvBytes, bool& outMayDiscard);

// Builds a ProgramContract from a reflected RHIShader while preserving host-declared constraints.
bool ExtractProgramContractFromShader(std::string_view          name,
                                      const RHIShader&          shader,
                                      const ProgramConstraints& constraints,
                                      ProgramContract&          outContract);

bool ExtractProgramContractFromShader(std::string_view name,
                                      const RHIShader& shader,
                                      bool             boundsChecked,
                                      ProgramContract& outContract,
                                      uint32_t         elementByteSize = 4u,
                                      uint64_t         revision        = 1u);
} // namespace zen::zrl
