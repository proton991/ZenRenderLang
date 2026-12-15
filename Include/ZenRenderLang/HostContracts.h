#pragma once

#include "ZenFoundation/Templates/HeapVector.h"
#include "ZenFoundation/Templates/NameID.h"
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

// Host-supplied contracts and runtime resolution callbacks for authored pass features.
// Lifetime contract:
// - Program metadata and device limits are copied into immutable compiled descriptions.
// - Runtime resolvers (resolveShader, resolveSampler, queryGpuInfo) are captured by candidate factories.
// - Any borrowed RHIShader*, RHISampler*, or RHIGPUInfo* returned by callbacks must remain owned by the
//   host and outlive all recorded graphs and pending GPU retirement.
struct HostContract
{
    HeapVector<ProgramContract>        programs;
    HeapVector<std::string>            samplers;
    std::optional<DeviceLimits>        deviceLimits;
    bool                               requireProgramContracts{false};
    uint64_t                           contractRevision{1u};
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
