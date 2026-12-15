#include "ZenRenderLang/HostContracts.h"
#include <cstring>

namespace zen::zrl
{
namespace
{
constexpr uint32_t kSpirvMagic                 = 0x07230203u;
constexpr uint32_t kSpirvHeaderWords           = 5u;
constexpr uint32_t kSpirvOpName                = 5u;
constexpr uint32_t kSpirvOpExecutionMode       = 16u;
constexpr uint32_t kSpirvOpTypeInt             = 21u;
constexpr uint32_t kSpirvOpTypeFloat           = 22u;
constexpr uint32_t kSpirvOpTypeVector          = 23u;
constexpr uint32_t kSpirvOpTypeImage           = 25u;
constexpr uint32_t kSpirvOpTypePointer         = 32u;
constexpr uint32_t kSpirvOpVariable            = 59u;
constexpr uint32_t kSpirvOpDecorate            = 71u;
constexpr uint32_t kSpirvOpDemoteToHelper      = 238u;
constexpr uint32_t kSpirvOpKill                = 252u;
constexpr uint32_t kSpirvOpTerminateInvocation = 4416u;
constexpr uint32_t kSpirvExecLocalSize         = 17u;
constexpr uint32_t kSpirvStorageInput          = 1u;
constexpr uint32_t kSpirvStorageOutput         = 3u;
constexpr uint32_t kSpirvDecorBuiltIn          = 11u;
constexpr uint32_t kSpirvDecorLocation         = 30u;

uint32_t ReadSpirvWord(const uint8_t* data, size_t wordIndex)
{
    uint32_t word = 0u;
    std::memcpy(&word, data + wordIndex * sizeof(uint32_t), sizeof(uint32_t));
    return word;
}

std::string ReadSpirvString(const uint8_t* data, size_t startWord, size_t wordCount)
{
    std::string text;
    bool        done = false;
    for (size_t w = 0u; !done && w < wordCount; ++w)
    {
        const uint32_t word = ReadSpirvWord(data, startWord + w);
        for (uint32_t b = 0u; b < 4u; ++b)
        {
            const char ch = static_cast<char>((word >> (b * 8u)) & 0xFFu);
            if (ch == '\0')
            {
                done = true;
                break;
            }
            text.push_back(ch);
        }
    }
    return text;
}

DataFormat MapSpirvImageFormat(uint32_t spvFormat)
{
    DataFormat fmt = DataFormat::eUndefined;
    switch (spvFormat)
    {
        case 1u: fmt = DataFormat::eR32G32B32A32SFloat; break; // Rgba32f
        case 2u: fmt = DataFormat::eR16G16B16A16SFloat; break; // Rgba16f
        case 3u: fmt = DataFormat::eR32SFloat; break;          // R32f
        case 4u: fmt = DataFormat::eR8G8B8A8UNORM; break;      // Rgba8
        case 6u: fmt = DataFormat::eR16G16SFloat; break;       // Rg16f
        case 7u: fmt = DataFormat::eR32G32SFloat; break;       // Rg32f
        case 9u: fmt = DataFormat::eR16SFloat; break;          // R16f
        case 11u: fmt = DataFormat::eR16G16UNORM; break;       // Rg16
        case 13u: fmt = DataFormat::eR8UNORM; break;           // R8
        case 21u: fmt = DataFormat::eR32G32B32A32SInt; break;  // Rgba32i
        case 22u: fmt = DataFormat::eR16G16B16A16SInt; break;  // Rgba16i
        case 24u: fmt = DataFormat::eR32SInt; break;           // R32i
        case 25u: fmt = DataFormat::eR32G32SInt; break;        // Rg32i
        case 26u: fmt = DataFormat::eR16G16SInt; break;        // Rg16i
        case 28u: fmt = DataFormat::eR16SInt; break;           // R16i
        case 30u: fmt = DataFormat::eR32G32B32A32UInt; break;  // Rgba32ui
        case 31u: fmt = DataFormat::eR16G16B16A16UInt; break;  // Rgba16ui
        case 32u: fmt = DataFormat::eR8G8B8A8UInt; break;      // Rgba8ui
        case 33u: fmt = DataFormat::eR32UInt; break;           // R32ui
        case 35u: fmt = DataFormat::eR32G32UInt; break;        // Rg32ui
        case 36u: fmt = DataFormat::eR16G16UInt; break;        // Rg16ui
        case 38u: fmt = DataFormat::eR16UInt; break;           // R16ui
        case 39u: fmt = DataFormat::eR8UInt; break;            // R8ui
        default: break;
    }
    return fmt;
}
} // namespace

const ProgramBindingContract* ProgramContract::FindBinding(std::string_view bindingName) const
{
    const ProgramBindingContract* found = nullptr;
    for (const ProgramBindingContract& binding : bindings)
    {
        if (binding.name == bindingName)
        {
            found = &binding;
            break;
        }
    }
    return found;
}

const ProgramColorOutputContract* ProgramContract::FindColorOutput(uint32_t location) const
{
    const ProgramColorOutputContract* found = nullptr;
    for (const ProgramColorOutputContract& output : colorOutputs)
    {
        if (output.location == location)
        {
            found = &output;
            break;
        }
    }
    return found;
}

DeviceLimits DeviceLimits::FromGPUInfo(const RHIGPUInfo& gpu)
{
    DeviceLimits limits;
    limits.maxComputeWorkGroupSize        = gpu.maxComputeWorkGroupSize;
    limits.maxComputeWorkGroupInvocations = gpu.maxComputeWorkGroupInvocations;
    limits.maxComputeWorkGroupCount       = gpu.maxComputeWorkGroupCount;
    limits.maxStorageBufferRange          = gpu.maxStorageBufferRange;
    limits.maxColorAttachments            = gpu.maxColorAttachments;
    limits.maxBoundDescriptorSets         = gpu.maxBoundDescriptorSets;
    return limits;
}

const ProgramContract* HostContract::FindProgram(std::string_view programName) const
{
    const ProgramContract* found = nullptr;
    for (const ProgramContract& program : programs)
    {
        if (program.name == programName)
        {
            found = &program;
            break;
        }
    }
    return found;
}

bool HostContract::HasSampler(std::string_view samplerName) const
{
    bool found = false;
    for (const std::string& name : samplers)
    {
        if (name == samplerName)
        {
            found = true;
            break;
        }
    }
    return found;
}

bool ExtractComputeWorkgroupSizeFromSpirv(std::span<const uint8_t> spirvBytes, std::array<uint32_t, 3>& outLocalSize)
{
    bool found   = false;
    outLocalSize = {0u, 0u, 0u};

    if (spirvBytes.size() >= kSpirvHeaderWords * sizeof(uint32_t) && (spirvBytes.size() % sizeof(uint32_t)) == 0u)
    {
        const size_t wordCount = spirvBytes.size() / sizeof(uint32_t);
        if (ReadSpirvWord(spirvBytes.data(), 0u) == kSpirvMagic)
        {
            size_t cursor = kSpirvHeaderWords;
            while (cursor < wordCount)
            {
                const uint32_t firstWord = ReadSpirvWord(spirvBytes.data(), cursor);
                const uint32_t instWords = firstWord >> 16u;
                const uint32_t opcode    = firstWord & 0xFFFFu;
                if (instWords == 0u || cursor + instWords > wordCount)
                {
                    break;
                }
                if (opcode == kSpirvOpExecutionMode && instWords >= 6u)
                {
                    const uint32_t mode = ReadSpirvWord(spirvBytes.data(), cursor + 2u);
                    if (mode == kSpirvExecLocalSize)
                    {
                        outLocalSize[0] = ReadSpirvWord(spirvBytes.data(), cursor + 3u);
                        outLocalSize[1] = ReadSpirvWord(spirvBytes.data(), cursor + 4u);
                        outLocalSize[2] = ReadSpirvWord(spirvBytes.data(), cursor + 5u);
                        found           = outLocalSize[0] > 0u && outLocalSize[1] > 0u && outLocalSize[2] > 0u;
                        break;
                    }
                }
                cursor += instWords;
            }
        }
    }
    return found;
}

bool ExtractStorageImageFormatFromSpirv(std::span<const uint8_t> spirvBytes,
                                        std::string_view         bindingName,
                                        DataFormat&              outFormat)
{
    bool found = false;
    outFormat  = DataFormat::eUndefined;

    if (!bindingName.empty() && spirvBytes.size() >= kSpirvHeaderWords * sizeof(uint32_t)
        && (spirvBytes.size() % sizeof(uint32_t)) == 0u)
    {
        const size_t wordCount = spirvBytes.size() / sizeof(uint32_t);
        if (ReadSpirvWord(spirvBytes.data(), 0u) == kSpirvMagic)
        {
            struct IdFormat
            {
                uint32_t   id;
                DataFormat format;
            };
            struct IdPair
            {
                uint32_t id;
                uint32_t targetId;
            };

            HeapVector<uint32_t> namedVarIds;
            HeapVector<IdFormat> imageTypeFormats;
            HeapVector<IdPair>   pointerTypes;
            HeapVector<IdPair>   variables;

            size_t cursor = kSpirvHeaderWords;
            while (cursor < wordCount)
            {
                const uint32_t firstWord = ReadSpirvWord(spirvBytes.data(), cursor);
                const uint32_t instWords = firstWord >> 16u;
                const uint32_t opcode    = firstWord & 0xFFFFu;
                if (instWords == 0u || cursor + instWords > wordCount)
                {
                    break;
                }
                if (opcode == kSpirvOpName && instWords >= 3u)
                {
                    const uint32_t    targetId = ReadSpirvWord(spirvBytes.data(), cursor + 1u);
                    const std::string name     = ReadSpirvString(spirvBytes.data(), cursor + 2u, instWords - 2u);
                    if (name == bindingName)
                    {
                        namedVarIds.push_back(targetId);
                    }
                }
                else if (opcode == kSpirvOpTypeImage && instWords >= 9u)
                {
                    const uint32_t   resultId = ReadSpirvWord(spirvBytes.data(), cursor + 1u);
                    const uint32_t   spvFmt   = ReadSpirvWord(spirvBytes.data(), cursor + 8u);
                    const DataFormat mapped   = MapSpirvImageFormat(spvFmt);
                    if (mapped != DataFormat::eUndefined)
                    {
                        imageTypeFormats.push_back({resultId, mapped});
                    }
                }
                else if (opcode == kSpirvOpTypePointer && instWords >= 4u)
                {
                    const uint32_t resultId  = ReadSpirvWord(spirvBytes.data(), cursor + 1u);
                    const uint32_t pointeeId = ReadSpirvWord(spirvBytes.data(), cursor + 3u);
                    pointerTypes.push_back({resultId, pointeeId});
                }
                else if (opcode == kSpirvOpVariable && instWords >= 4u)
                {
                    const uint32_t ptrTypeId = ReadSpirvWord(spirvBytes.data(), cursor + 1u);
                    const uint32_t varId     = ReadSpirvWord(spirvBytes.data(), cursor + 2u);
                    variables.push_back({varId, ptrTypeId});
                }
                cursor += instWords;
            }

            for (const uint32_t varId : namedVarIds)
            {
                if (found)
                {
                    break;
                }
                for (const IdPair& var : variables)
                {
                    if (var.id != varId)
                    {
                        continue;
                    }
                    for (const IdPair& ptr : pointerTypes)
                    {
                        if (ptr.id != var.targetId)
                        {
                            continue;
                        }
                        for (const IdFormat& img : imageTypeFormats)
                        {
                            if (img.id == ptr.targetId)
                            {
                                outFormat = img.format;
                                found     = true;
                                break;
                            }
                        }
                        if (found)
                        {
                            break;
                        }
                    }
                    if (found)
                    {
                        break;
                    }
                }
            }
        }
    }

    return found;
}

bool ExtractFragmentColorOutputsFromSpirv(std::span<const uint8_t>                spirvBytes,
                                          HeapVector<ProgramColorOutputContract>& outOutputs)
{
    bool valid = false;
    outOutputs.clear();

    if (spirvBytes.size() >= kSpirvHeaderWords * sizeof(uint32_t) && (spirvBytes.size() % sizeof(uint32_t)) == 0u)
    {
        const size_t wordCount = spirvBytes.size() / sizeof(uint32_t);
        if (ReadSpirvWord(spirvBytes.data(), 0u) == kSpirvMagic)
        {
            struct IdPair
            {
                uint32_t id;
                uint32_t targetId;
            };
            struct IdScalar
            {
                uint32_t           id;
                FragmentOutputType type;
            };
            struct IdLocation
            {
                uint32_t id;
                uint32_t location;
            };

            HeapVector<uint32_t>   builtInIds;
            HeapVector<IdLocation> locations;
            HeapVector<IdScalar>   scalarTypes;
            HeapVector<IdPair>     vectorTypes;
            HeapVector<IdPair>     pointerTypes;
            HeapVector<IdPair>     outputVars;

            size_t cursor = kSpirvHeaderWords;
            valid         = true;
            while (cursor < wordCount)
            {
                const uint32_t firstWord = ReadSpirvWord(spirvBytes.data(), cursor);
                const uint32_t instWords = firstWord >> 16u;
                const uint32_t opcode    = firstWord & 0xFFFFu;
                if (instWords == 0u || cursor + instWords > wordCount)
                {
                    valid = false;
                    break;
                }
                if (opcode == kSpirvOpDecorate && instWords >= 3u)
                {
                    const uint32_t targetId   = ReadSpirvWord(spirvBytes.data(), cursor + 1u);
                    const uint32_t decoration = ReadSpirvWord(spirvBytes.data(), cursor + 2u);
                    if (decoration == kSpirvDecorBuiltIn)
                    {
                        builtInIds.push_back(targetId);
                    }
                    else if (decoration == kSpirvDecorLocation && instWords >= 4u)
                    {
                        const uint32_t loc = ReadSpirvWord(spirvBytes.data(), cursor + 3u);
                        locations.push_back({targetId, loc});
                    }
                }
                else if (opcode == kSpirvOpTypeFloat && instWords >= 3u)
                {
                    scalarTypes.push_back({ReadSpirvWord(spirvBytes.data(), cursor + 1u), FragmentOutputType::eFloat});
                }
                else if (opcode == kSpirvOpTypeInt && instWords >= 4u)
                {
                    const uint32_t resultId   = ReadSpirvWord(spirvBytes.data(), cursor + 1u);
                    const uint32_t signedness = ReadSpirvWord(spirvBytes.data(), cursor + 3u);
                    scalarTypes.push_back({resultId, signedness == 0u ? FragmentOutputType::eUInt : FragmentOutputType::eSInt});
                }
                else if (opcode == kSpirvOpTypeVector && instWords >= 4u)
                {
                    vectorTypes.push_back(
                        {ReadSpirvWord(spirvBytes.data(), cursor + 1u), ReadSpirvWord(spirvBytes.data(), cursor + 2u)});
                }
                else if (opcode == kSpirvOpTypePointer && instWords >= 4u)
                {
                    pointerTypes.push_back(
                        {ReadSpirvWord(spirvBytes.data(), cursor + 1u), ReadSpirvWord(spirvBytes.data(), cursor + 3u)});
                }
                else if (opcode == kSpirvOpVariable && instWords >= 4u)
                {
                    const uint32_t ptrTypeId    = ReadSpirvWord(spirvBytes.data(), cursor + 1u);
                    const uint32_t varId        = ReadSpirvWord(spirvBytes.data(), cursor + 2u);
                    const uint32_t storageClass = ReadSpirvWord(spirvBytes.data(), cursor + 3u);
                    if (storageClass == kSpirvStorageOutput)
                    {
                        outputVars.push_back({varId, ptrTypeId});
                    }
                }
                cursor += instWords;
            }

            if (valid)
            {
                for (const IdPair& var : outputVars)
                {
                    bool isBuiltIn = false;
                    for (const uint32_t bid : builtInIds)
                    {
                        if (bid == var.id)
                        {
                            isBuiltIn = true;
                            break;
                        }
                    }
                    if (isBuiltIn)
                    {
                        continue;
                    }

                    bool     hasLoc = false;
                    uint32_t loc    = 0u;
                    for (const IdLocation& l : locations)
                    {
                        if (l.id == var.id)
                        {
                            hasLoc = true;
                            loc    = l.location;
                            break;
                        }
                    }
                    if (!hasLoc)
                    {
                        continue;
                    }

                    uint32_t pointeeId = 0u;
                    for (const IdPair& ptr : pointerTypes)
                    {
                        if (ptr.id == var.targetId)
                        {
                            pointeeId = ptr.targetId;
                            break;
                        }
                    }
                    uint32_t elemTypeId = pointeeId;
                    for (const IdPair& vec : vectorTypes)
                    {
                        if (vec.id == pointeeId)
                        {
                            elemTypeId = vec.targetId;
                            break;
                        }
                    }

                    FragmentOutputType outType = FragmentOutputType::eFloat;
                    for (const IdScalar& sc : scalarTypes)
                    {
                        if (sc.id == elemTypeId)
                        {
                            outType = sc.type;
                            break;
                        }
                    }

                    bool exists = false;
                    for (const ProgramColorOutputContract& existing : outOutputs)
                    {
                        if (existing.location == loc)
                        {
                            exists = true;
                            break;
                        }
                    }
                    if (!exists)
                    {
                        outOutputs.push_back({loc, outType});
                    }
                }
            }
        }
    }

    return valid;
}

bool ExtractVertexHasInputsFromSpirv(std::span<const uint8_t> spirvBytes, bool& outHasInputs)
{
    bool valid   = false;
    outHasInputs = false;

    if (spirvBytes.size() >= kSpirvHeaderWords * sizeof(uint32_t) && (spirvBytes.size() % sizeof(uint32_t)) == 0u)
    {
        const size_t wordCount = spirvBytes.size() / sizeof(uint32_t);
        if (ReadSpirvWord(spirvBytes.data(), 0u) == kSpirvMagic)
        {
            HeapVector<uint32_t> builtInIds;
            HeapVector<uint32_t> inputVarIds;
            size_t               cursor = kSpirvHeaderWords;
            valid                       = true;
            while (cursor < wordCount)
            {
                const uint32_t firstWord = ReadSpirvWord(spirvBytes.data(), cursor);
                const uint32_t instWords = firstWord >> 16u;
                const uint32_t opcode    = firstWord & 0xFFFFu;
                if (instWords == 0u || cursor + instWords > wordCount)
                {
                    valid = false;
                    break;
                }
                if (opcode == kSpirvOpDecorate && instWords >= 3u)
                {
                    const uint32_t targetId   = ReadSpirvWord(spirvBytes.data(), cursor + 1u);
                    const uint32_t decoration = ReadSpirvWord(spirvBytes.data(), cursor + 2u);
                    if (decoration == kSpirvDecorBuiltIn)
                    {
                        builtInIds.push_back(targetId);
                    }
                }
                else if (opcode == kSpirvOpVariable && instWords >= 4u)
                {
                    const uint32_t varId        = ReadSpirvWord(spirvBytes.data(), cursor + 2u);
                    const uint32_t storageClass = ReadSpirvWord(spirvBytes.data(), cursor + 3u);
                    if (storageClass == kSpirvStorageInput)
                    {
                        inputVarIds.push_back(varId);
                    }
                }
                cursor += instWords;
            }

            if (valid)
            {
                for (const uint32_t varId : inputVarIds)
                {
                    bool isBuiltIn = false;
                    for (const uint32_t bid : builtInIds)
                    {
                        if (bid == varId)
                        {
                            isBuiltIn = true;
                            break;
                        }
                    }
                    if (!isBuiltIn)
                    {
                        outHasInputs = true;
                        break;
                    }
                }
            }
        }
    }

    return valid;
}

bool ExtractFragmentMayDiscardFromSpirv(std::span<const uint8_t> spirvBytes, bool& outMayDiscard)
{
    bool valid    = false;
    outMayDiscard = false;

    if (spirvBytes.size() >= kSpirvHeaderWords * sizeof(uint32_t) && (spirvBytes.size() % sizeof(uint32_t)) == 0u)
    {
        const size_t wordCount = spirvBytes.size() / sizeof(uint32_t);
        if (ReadSpirvWord(spirvBytes.data(), 0u) == kSpirvMagic)
        {
            size_t cursor = kSpirvHeaderWords;
            valid         = true;
            while (cursor < wordCount)
            {
                const uint32_t firstWord = ReadSpirvWord(spirvBytes.data(), cursor);
                const uint32_t instWords = firstWord >> 16u;
                const uint32_t opcode    = firstWord & 0xFFFFu;
                if (instWords == 0u || cursor + instWords > wordCount)
                {
                    valid = false;
                    break;
                }
                if (opcode == kSpirvOpKill || opcode == kSpirvOpDemoteToHelper || opcode == kSpirvOpTerminateInvocation)
                {
                    outMayDiscard = true;
                }
                cursor += instWords;
            }
        }
    }

    return valid;
}

bool ExtractProgramContractFromShader(std::string_view          name,
                                      const RHIShader&          shader,
                                      const ProgramConstraints& constraints,
                                      ProgramContract&          outContract)
{
    bool ok                                          = false;
    outContract                                      = ProgramContract{};

    const RHIShaderResourceDescriptorTable* srdTable = shader.GetSRDTable();
    if (srdTable != nullptr && !shader.GetStageFlags().IsEmpty())
    {
        outContract.name                         = std::string(name);
        outContract.stages                       = shader.GetStageFlags();
        outContract.dispatchDomain               = constraints.dispatchDomain;
        outContract.boundsChecked                = constraints.boundsChecked;
        outContract.guaranteesFullRasterCoverage = constraints.guaranteesFullRasterCoverage;
        outContract.elementCountBinding          = constraints.elementCountBinding;
        outContract.revision                     = constraints.revision;

        std::span<const uint8_t> computeSpirv;
        if (shader.GetModules().HasShaderStage(RHIShaderStage::eCompute))
        {
            computeSpirv = shader.GetModules().GetStageSPIRV(RHIShaderStage::eCompute);
            std::array<uint32_t, 3> localSize{0u, 0u, 0u};
            if (ExtractComputeWorkgroupSizeFromSpirv(computeSpirv, localSize))
            {
                outContract.workgroupSize = localSize;
            }
        }
        if (shader.GetModules().HasShaderStage(RHIShaderStage::eVertex))
        {
            const RHIShaderCreateInfo createInfo = shader.GetCreateInfo();
            if (createInfo.reflection.has_value() && !createInfo.reflection->vertexInputAttributes.empty())
            {
                outContract.hasVertexInputs = true;
            }
            else
            {
                bool hasInputs = false;
                if (ExtractVertexHasInputsFromSpirv(shader.GetModules().GetStageSPIRV(RHIShaderStage::eVertex), hasInputs))
                {
                    outContract.hasVertexInputs = hasInputs;
                }
            }
        }
        bool validDescriptors = true;
        if (shader.GetModules().HasShaderStage(RHIShaderStage::eFragment))
        {
            const std::span<const uint8_t> fragSpirv = shader.GetModules().GetStageSPIRV(RHIShaderStage::eFragment);
            if (ExtractFragmentColorOutputsFromSpirv(fragSpirv, outContract.colorOutputs))
            {
                outContract.hasColorOutputInfo = true;
            }
            bool fragMayDiscard = false;
            if (!ExtractFragmentMayDiscardFromSpirv(fragSpirv, fragMayDiscard)
                || (constraints.guaranteesFullRasterCoverage && fragMayDiscard))
            {
                validDescriptors = false;
            }
        }

        for (const std::vector<RHIShaderResourceDescriptor>& setDescs : *srdTable)
        {
            for (const RHIShaderResourceDescriptor& srd : setDescs)
            {
                if (srd.bindless)
                {
                    continue;
                }
                if (srd.name.empty())
                {
                    validDescriptors = false;
                    break;
                }
                ProgramBindingContract binding;
                binding.name            = srd.name;
                binding.readable        = srd.readable;
                binding.writable        = srd.writable;
                binding.arraySize       = srd.arraySize;
                binding.valueByteSize   = srd.blockSize;
                binding.elementByteSize = constraints.defaultElementByteSize;

                switch (srd.type)
                {
                    case RHIShaderResourceType::eStorageBuffer: binding.kind = ProgramBindingKind::eStorageBuffer; break;
                    case RHIShaderResourceType::eUniformBuffer: binding.kind = ProgramBindingKind::eUniformBuffer; break;
                    case RHIShaderResourceType::eImage:
                        binding.kind = ProgramBindingKind::eStorageImage;
                        if (!computeSpirv.empty())
                        {
                            ExtractStorageImageFormatFromSpirv(computeSpirv, srd.name, binding.storageImageFormat);
                        }
                        break;
                    case RHIShaderResourceType::eSamplerWithTexture:
                        binding.kind            = ProgramBindingKind::eSampledTexture;
                        binding.combinedSampler = true;
                        break;
                    case RHIShaderResourceType::eTexture:
                        binding.kind            = ProgramBindingKind::eSampledTexture;
                        binding.combinedSampler = false;
                        break;
                    case RHIShaderResourceType::eSampler: binding.kind = ProgramBindingKind::eSampler; break;
                    default: validDescriptors = false; break;
                }

                if (!validDescriptors)
                {
                    break;
                }
                outContract.bindings.push_back(std::move(binding));
            }
            if (!validDescriptors)
            {
                break;
            }
        }

        // Apply host-declared per-binding constraints and verify compatibility with reflection.
        for (const ProgramBindingConstraint& bc : constraints.bindings)
        {
            if (!validDescriptors)
            {
                break;
            }
            ProgramBindingContract* target = nullptr;
            for (ProgramBindingContract& existing : outContract.bindings)
            {
                if (existing.name == bc.name)
                {
                    target = &existing;
                    break;
                }
            }
            if (target == nullptr)
            {
                validDescriptors = false;
            }
            else
            {
                if (bc.valueScalarKind != ProgramValueScalarKind::eAny)
                {
                    if (target->kind != ProgramBindingKind::eUniformBuffer && target->kind != ProgramBindingKind::eValue)
                    {
                        validDescriptors = false;
                    }
                    else
                    {
                        target->kind            = ProgramBindingKind::eValue;
                        target->valueScalarKind = bc.valueScalarKind;
                    }
                }
                if (bc.elementByteSize > 0u)
                {
                    target->elementByteSize = bc.elementByteSize;
                }
                if (bc.storageImageFormat != DataFormat::eUndefined)
                {
                    if (target->kind != ProgramBindingKind::eStorageImage)
                    {
                        validDescriptors = false;
                    }
                    else if (target->storageImageFormat != DataFormat::eUndefined
                             && target->storageImageFormat != bc.storageImageFormat)
                    {
                        validDescriptors = false;
                    }
                    else
                    {
                        target->storageImageFormat = bc.storageImageFormat;
                    }
                }
            }
        }

        // Validate elementCountBinding references an existing uint32 scalar/uniform binding.
        if (validDescriptors && !outContract.elementCountBinding.empty())
        {
            ProgramBindingContract* countBind = nullptr;
            for (ProgramBindingContract& existing : outContract.bindings)
            {
                if (existing.name == outContract.elementCountBinding)
                {
                    countBind = &existing;
                    break;
                }
            }
            if (countBind == nullptr
                || (countBind->kind != ProgramBindingKind::eValue && countBind->kind != ProgramBindingKind::eUniformBuffer))
            {
                validDescriptors = false;
            }
            else if (countBind->valueScalarKind == ProgramValueScalarKind::eAny)
            {
                countBind->kind            = ProgramBindingKind::eValue;
                countBind->valueScalarKind = ProgramValueScalarKind::eUInt32;
            }
            else if (countBind->valueScalarKind != ProgramValueScalarKind::eUInt32)
            {
                validDescriptors = false;
            }
        }

        ok = validDescriptors;
    }

    return ok;
}

bool ExtractProgramContractFromShader(std::string_view name,
                                      const RHIShader& shader,
                                      bool             boundsChecked,
                                      ProgramContract& outContract,
                                      uint32_t         elementByteSize,
                                      uint64_t         revision)
{
    ProgramConstraints constraints;
    constraints.boundsChecked          = boundsChecked;
    constraints.defaultElementByteSize = elementByteSize;
    constraints.revision               = revision;
    return ExtractProgramContractFromShader(name, shader, constraints, outContract);
}
} // namespace zen::zrl
