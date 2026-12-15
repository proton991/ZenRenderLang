#include "AuthoredFeatureIR.h"
#include "FormatNames.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <typeindex>
#include <utility>

namespace zen::zrl::detail
{
namespace
{
struct HistoryKeyHasher
{
    uint64_t h1{0xcbf29ce484222325ull};
    uint64_t h2{0x84222325cbf29ce4ull};

    void MixByte(uint8_t byte)
    {
        h1 ^= static_cast<uint64_t>(byte);
        h1 *= 0x100000001b3ull;
        h2 ^= static_cast<uint64_t>(byte ^ 0xa5u);
        h2 *= 0x100000001b3ull;
        h2  = (h2 << 7u) | (h2 >> 57u);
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

    std::string Finalize() const
    {
        char buf[48]{};
        std::snprintf(buf, sizeof(buf), "zrl.hk.%016llx.%016llx", static_cast<unsigned long long>(h1),
                      static_cast<unsigned long long>(h2));
        return std::string(buf);
    }
};

NameID ComputeAuthoredHistoryKey(const AuthoredFeatureDesc& desc, std::string_view registeredName, const HostContract& host)
{
    NameID key;
    bool   eligible = host.allowHistoryReuse && !host.serviceIdentity.empty();

    if (eligible && !desc.histories.empty())
    {
        const bool policyComplete =
            static_cast<bool>(host.historyPolicy.allocateTexture) && static_cast<bool>(host.historyPolicy.captureRetirement)
            && static_cast<bool>(host.historyPolicy.isRetired) && static_cast<bool>(host.historyPolicy.retireTexture)
            && (host.historyMode != HistoryExecutionMode::eHostManaged
                || static_cast<bool>(host.historyPolicy.registerHostManagedUpdate));
        if (!policyComplete)
        {
            eligible = false;
        }
    }

    for (size_t i = 0u; eligible && i < desc.passes.size(); ++i)
    {
        const CompiledPass& pass = desc.passes[i];
        if (pass.kind == CompiledPassKind::eCompute || pass.kind == CompiledPassKind::eRaster)
        {
            if (!pass.hasOfflineContract || pass.offlineContract.revision == 0u)
            {
                eligible = false;
            }
        }
    }

    if (eligible)
    {
        HistoryKeyHasher hasher;
        hasher.MixString("zrl.authored.history.v1");
        hasher.MixString(registeredName);
        hasher.MixString(desc.featureName);
        hasher.MixBool(desc.allowCulling);
        hasher.MixString(host.serviceIdentity);
        hasher.MixU64(host.contractRevision);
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

        hasher.MixBool(desc.staticDeviceLimits.has_value());
        if (desc.staticDeviceLimits.has_value())
        {
            const DeviceLimits& lim = *desc.staticDeviceLimits;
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

        hasher.MixU64(desc.inputs.size());
        for (const CompiledInputSlot& in : desc.inputs)
        {
            hasher.MixName(in.name);
            hasher.MixU32(static_cast<uint32_t>(in.kind));
            hasher.MixU32(static_cast<uint32_t>(in.expectedFormat));
        }

        hasher.MixU64(desc.settings.size());
        for (const CompiledSettingSlot& s : desc.settings)
        {
            hasher.MixName(s.name);
            hasher.MixU32(static_cast<uint32_t>(s.kind));
            hasher.MixVariant(s.defaultValue);
        }

        hasher.MixU64(desc.resources.size());
        for (const CompiledResource& r : desc.resources)
        {
            hasher.MixName(r.name);
            hasher.MixBool(r.isTexture);
            hasher.MixU32(static_cast<uint32_t>(r.origin));
            hasher.MixU64(r.inputSlot);
            hasher.MixU64(r.historyIndex);
            hasher.MixU32(static_cast<uint32_t>(r.importContents));
            hasher.MixBool(r.formatFromResource);
            hasher.MixU32(static_cast<uint32_t>(r.format));
            hasher.MixU64(r.formatSourceAlloc);
            hasher.MixU64(r.extentXExpr);
            hasher.MixU64(r.extentYExpr);
            hasher.MixU64(r.sizeExpr);
            hasher.MixU64(static_cast<uint64_t>(int64_t(r.texUsage)));
            hasher.MixU64(static_cast<uint64_t>(int64_t(r.bufUsage)));
            hasher.MixBool(r.initialDefined);
        }

        hasher.MixU64(desc.histories.size());
        for (const CompiledHistoryResource& h : desc.histories)
        {
            hasher.MixName(h.name);
            hasher.MixU64(h.prevAllocIndex);
            hasher.MixU64(h.nextAllocIndex);
            hasher.MixU64(h.prevBaseVersionIndex);
            hasher.MixU64(h.nextBaseVersionIndex);
            hasher.MixU64(h.invalidInputSlot);
            hasher.MixU64(h.finalNextVersionIndex);
            hasher.MixBool(h.readsPrev);
            hasher.MixBool(h.usesValidityExpr);
        }

        hasher.MixU64(desc.versions.size());
        for (const CompiledVersion& v : desc.versions)
        {
            hasher.MixName(v.name);
            hasher.MixU64(v.allocIndex);
            hasher.MixU64(v.prevVersionIndex);
            hasher.MixU64(v.nextVersionIndex);
            hasher.MixU32(v.versionNumber);
            hasher.MixU64(v.producerPassIndex);
            hasher.MixBool(v.guaranteedDefined);
        }

        hasher.MixU64(desc.exprNodes.size());
        for (const CompiledExprNode& e : desc.exprNodes)
        {
            hasher.MixU32(static_cast<uint32_t>(e.type));
            hasher.MixU32(static_cast<uint32_t>(e.kind));
            hasher.MixU64(e.uintVal);
            uint32_t fbits = 0u;
            std::memcpy(&fbits, &e.floatVal, sizeof(fbits));
            hasher.MixU32(fbits);
            hasher.MixBool(e.boolVal);
            hasher.MixName(e.nameVal);
            hasher.MixU64(e.slotIndex);
            hasher.MixU64(e.left);
            hasher.MixU64(e.right);
        }

        hasher.MixU64(desc.passes.size());
        for (const CompiledPass& p : desc.passes)
        {
            hasher.MixName(p.name);
            hasher.MixU32(static_cast<uint32_t>(p.kind));
            hasher.MixBool(p.allowCulling);
            hasher.MixBool(p.neverCull);
            hasher.MixName(p.programName);
            hasher.MixBool(p.hasOfflineContract);
            if (p.hasOfflineContract)
            {
                const ProgramContract& pc = p.offlineContract;
                hasher.MixString(pc.name);
                hasher.MixU64(static_cast<uint64_t>(int64_t(pc.stages)));
                hasher.MixU32(static_cast<uint32_t>(pc.dispatchDomain));
                hasher.MixU32(pc.workgroupSize[0]);
                hasher.MixU32(pc.workgroupSize[1]);
                hasher.MixU32(pc.workgroupSize[2]);
                hasher.MixBool(pc.boundsChecked);
                hasher.MixBool(pc.guaranteesFullRasterCoverage);
                hasher.MixString(pc.elementCountBinding);
                hasher.MixBool(pc.hasVertexInputs);
                hasher.MixBool(pc.hasColorOutputInfo);
                hasher.MixU64(pc.revision);
                hasher.MixU64(pc.colorOutputs.size());
                for (const ProgramColorOutputContract& co : pc.colorOutputs)
                {
                    hasher.MixU32(co.location);
                    hasher.MixU32(static_cast<uint32_t>(co.type));
                }
                hasher.MixU64(pc.bindings.size());
                for (const ProgramBindingContract& bc : pc.bindings)
                {
                    hasher.MixString(bc.name);
                    hasher.MixU32(static_cast<uint32_t>(bc.kind));
                    hasher.MixBool(bc.readable);
                    hasher.MixBool(bc.writable);
                    hasher.MixBool(bc.combinedSampler);
                    hasher.MixU32(bc.valueByteSize);
                    hasher.MixU32(static_cast<uint32_t>(bc.valueScalarKind));
                    hasher.MixU32(bc.elementByteSize);
                    hasher.MixU32(static_cast<uint32_t>(bc.storageImageFormat));
                    hasher.MixU32(bc.arraySize);
                }
            }
            hasher.MixU64(p.elementCountBindIndex);
            hasher.MixU64(p.binds.size());
            for (const CompiledComputeBind& b : p.binds)
            {
                hasher.MixName(b.glslName);
                hasher.MixU32(static_cast<uint32_t>(b.kind));
                hasher.MixU64(b.versionIndex);
                hasher.MixName(b.samplerName);
                hasher.MixBool(b.hasSampler);
                hasher.MixU64(b.valueExpr);
                hasher.MixU32(static_cast<uint32_t>(b.valueType));
                hasher.MixU32(b.valueByteSize);
                hasher.MixU32(static_cast<uint32_t>(b.requiredScalarKind));
                hasher.MixBool(b.fullWrite);
                hasher.MixBool(b.readable);
                hasher.MixBool(b.writable);
                hasher.MixBool(b.accessKnownOffline);
                hasher.MixU32(b.elementByteSize);
                hasher.MixU32(static_cast<uint32_t>(b.requiredImageFormat));
            }
            hasher.MixU64(p.dispatchX);
            hasher.MixU64(p.dispatchY);
            hasher.MixU64(p.dispatchZ);
            hasher.MixBool(p.hasWorkgroup);
            hasher.MixU64(p.workgroupX);
            hasher.MixU64(p.workgroupY);
            hasher.MixU64(p.workgroupZ);
            hasher.MixU64(p.copyBuffers.size());
            for (const CompiledCopyBuffer& cb : p.copyBuffers)
            {
                hasher.MixU64(cb.srcVersion);
                hasher.MixU64(cb.dstVersion);
                hasher.MixU64(cb.srcOffsetExpr);
                hasher.MixU64(cb.dstOffsetExpr);
                hasher.MixU64(cb.sizeExpr);
            }
            hasher.MixU64(p.copyTextures.size());
            for (const CompiledCopyTexture& ct : p.copyTextures)
            {
                hasher.MixU64(ct.srcVersion);
                hasher.MixU64(ct.dstVersion);
            }
            hasher.MixU64(p.colorAttachments.size());
            for (const CompiledColorAttachment& att : p.colorAttachments)
            {
                hasher.MixU32(att.slot);
                hasher.MixU64(att.versionIndex);
                hasher.MixU32(static_cast<uint32_t>(att.loadOp));
                hasher.MixU32(static_cast<uint32_t>(att.storeOp));
                hasher.MixBool(att.fullWrite);
            }
            hasher.MixBool(p.hasViewport);
            hasher.MixU64(p.viewportX);
            hasher.MixU64(p.viewportY);
            hasher.MixU64(p.viewportW);
            hasher.MixU64(p.viewportH);
        }

        hasher.MixU64(desc.outputs.size());
        for (const CompiledOutputBinding& out : desc.outputs)
        {
            hasher.MixName(out.portName);
            hasher.MixBool(out.isTexture);
            hasher.MixU32(static_cast<uint32_t>(out.expectedFormat));
            hasher.MixU64(out.versionIndex);
        }

        key = NameID(hasher.Finalize());
    }
    return key;
}

class AuthoredCompilerState
{
public:
    AuthoredCompilerState(const AstFeatureDecl&            feature,
                          std::string_view                 registeredName,
                          const rc::RenderFeatureRegistry& hostRegistry,
                          const HostContract&              hostContract,
                          DiagnosticSink&                  sink) :
        m_feat(feature),
        m_registeredName(registeredName),
        m_hostRegistry(hostRegistry),
        m_host(hostContract),
        m_sink(sink),
        m_desc(std::make_shared<AuthoredFeatureDesc>())
    {
        m_desc->featureName        = m_feat.name.name;
        m_desc->allowCulling       = m_feat.allowCulling;
        m_desc->staticDeviceLimits = m_host.deviceLimits;
        m_desc->contractRevision   = m_host.contractRevision;
        m_desc->historyMode        = m_host.historyMode;
        m_desc->historyPolicy      = m_host.historyPolicy;
        m_desc->resolveShader      = m_host.resolveShader;
        m_desc->resolveSampler     = m_host.resolveSampler;
        m_desc->queryGpuInfo       = m_host.queryGpuInfo;
    }

    bool Compile(CompiledAuthoredFeature& outCompiled)
    {
        bool ok     = false;
        outCompiled = CompiledAuthoredFeature{};

        if (!m_sink.HasErrors())
        {
            LowerHeaderPortsAndSettings(outCompiled.featureType);
        }
        if (!m_sink.HasErrors())
        {
            CompileResourcesAndVersions();
        }
        if (!m_sink.HasErrors())
        {
            CompilePasses(outCompiled.requiredPrograms, outCompiled.deferredChecks);
        }
        if (!m_sink.HasErrors())
        {
            CompileOutputsAndFinalChecks(outCompiled);
        }

        if (!m_sink.HasErrors())
        {
            if (!m_host.deviceLimits.has_value())
            {
                AddUniqueString(outCompiled.deferredChecks,
                                "Device compute/storage limits not supplied offline; will validate against live GPU limits");
            }
            if (!m_desc->histories.empty() && !m_host.historyPolicy.allocateTexture)
            {
                AddUniqueString(outCompiled.deferredChecks,
                                "Persistent history storage policy not supplied offline; required at device execution");
            }

            const std::shared_ptr<const AuthoredFeatureDesc> immutableDesc = m_desc;
            outCompiled.featureType.name                                   = NameID(m_registeredName);
            outCompiled.featureType.allowCulling                           = m_feat.allowCulling;
            outCompiled.featureType.historyKey = ComputeAuthoredHistoryKey(*immutableDesc, m_registeredName, m_host);
            outCompiled.featureType.create     = AuthoredFeatureFactory{immutableDesc};
            ok                                 = true;
        }
        return ok;
    }

private:
    static void AddUniqueString(HeapVector<std::string>& list, std::string_view value)
    {
        bool exists = false;
        for (const std::string& existing : list)
        {
            if (existing == value)
            {
                exists = true;
                break;
            }
        }
        if (!exists)
        {
            list.push_back(std::string(value));
        }
    }

    size_t FindInputSlot(std::string_view name) const
    {
        size_t found = kInvalidAstIndex;
        for (size_t i = 0u; i < m_desc->inputs.size(); ++i)
        {
            if (std::string_view(m_desc->inputs[i].name.CStr()) == name)
            {
                found = i;
                break;
            }
        }
        return found;
    }

    size_t FindSettingSlot(std::string_view name) const
    {
        size_t found = kInvalidAstIndex;
        for (size_t i = 0u; i < m_desc->settings.size(); ++i)
        {
            if (std::string_view(m_desc->settings[i].name.CStr()) == name)
            {
                found = i;
                break;
            }
        }
        return found;
    }

    size_t FindVersionByName(std::string_view name) const
    {
        size_t found = kInvalidAstIndex;
        for (size_t i = 0u; i < m_desc->versions.size(); ++i)
        {
            if (std::string_view(m_desc->versions[i].name.CStr()) == name)
            {
                found = i;
                break;
            }
        }
        return found;
    }

    size_t FindHistoryByName(std::string_view name) const
    {
        size_t found = kInvalidAstIndex;
        for (size_t i = 0u; i < m_desc->histories.size(); ++i)
        {
            if (std::string_view(m_desc->histories[i].name.CStr()) == name)
            {
                found = i;
                break;
            }
        }
        return found;
    }

    size_t ResolveResourceRefVersion(const AstResourceRef& ref,
                                     std::string_view      contextPath,
                                     std::string_view      pinName,
                                     std::string_view      usageContext)
    {
        size_t       resolved = kInvalidAstIndex;
        const size_t histIdx  = FindHistoryByName(ref.name.name);
        if (histIdx != kInvalidAstIndex)
        {
            if (ref.qualifier == AstResourceQualifier::ePrev)
            {
                resolved = m_desc->histories[histIdx].prevBaseVersionIndex;
            }
            else if (ref.qualifier == AstResourceQualifier::eNext)
            {
                resolved = m_desc->histories[histIdx].nextBaseVersionIndex;
            }
            else
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5061", ref.span,
                                 "History resource '" + ref.name.name + "' in " + std::string(usageContext)
                                     + " must be qualified as '" + ref.name.name + ".prev' or '" + ref.name.name + ".next'",
                                 contextPath, pinName);
            }
        }
        else if (ref.qualifier != AstResourceQualifier::eNone)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5060", ref.qualifierSpan,
                             "History qualifier '.prev'/'.next' is only valid on history resources, not '" + ref.name.name
                                 + "'",
                             contextPath, pinName);
        }
        else
        {
            resolved = FindVersionByName(ref.name.name);
            if (resolved == kInvalidAstIndex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5015", ref.span,
                                 std::string(usageContext) + " references undeclared resource '" + ref.name.name + "'",
                                 contextPath, pinName);
            }
        }
        return resolved;
    }

    size_t ResolveFormatSourceAlloc(const AstFormatExpr& fmtExpr) const
    {
        size_t       allocIdx = kInvalidAstIndex;
        const size_t histIdx  = FindHistoryByName(fmtExpr.resourceRef.name.name);
        if (histIdx != kInvalidAstIndex)
        {
            allocIdx = (fmtExpr.resourceRef.qualifier == AstResourceQualifier::ePrev)
                         ? m_desc->histories[histIdx].prevAllocIndex
                         : m_desc->histories[histIdx].nextAllocIndex;
        }
        else if (fmtExpr.resourceRef.qualifier == AstResourceQualifier::eNone)
        {
            const size_t srcVer = FindVersionByName(fmtExpr.resourceRef.name.name);
            if (srcVer != kInvalidAstIndex)
            {
                allocIdx = m_desc->versions[srcVer].allocIndex;
            }
        }
        return allocIdx;
    }

    size_t FindOutputPortIndex(std::string_view name) const
    {
        size_t found = kInvalidAstIndex;
        for (size_t i = 0u; i < m_feat.outputs.size(); ++i)
        {
            if (m_feat.outputs[i].name.name == name)
            {
                found = i;
                break;
            }
        }
        return found;
    }

    DataFormat ResolveStaticTextureFormat(size_t allocIdx) const
    {
        DataFormat fmt = DataFormat::eUndefined;
        if (allocIdx < m_desc->resources.size())
        {
            const CompiledResource& alloc = m_desc->resources[allocIdx];
            if (alloc.formatFromResource && alloc.formatSourceAlloc < m_desc->resources.size())
            {
                fmt = m_desc->resources[alloc.formatSourceAlloc].format;
            }
            else
            {
                fmt = alloc.format;
            }
        }
        return fmt;
    }

    void LowerHeaderPortsAndSettings(rc::RenderFeatureType& outType)
    {
        for (const AstRequiresDecl& req : m_feat.requiresDecls)
        {
            for (const AstIdentifier& cap : req.capabilities)
            {
                outType.capabilities.push_back(NameID(cap.name));
            }
        }

        for (const AstPortDecl& port : m_feat.inputs)
        {
            rc::RenderPort    loweredPort;
            CompiledInputSlot slot;
            slot.name = NameID(port.name.name);

            if (port.type.baseType == "texture")
            {
                DataFormat fmt = DataFormat::eUndefined;
                if (port.type.hasFormatParam && !ParseDataFormatName(port.type.formatParam, fmt))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.formatSpan,
                                     "Unknown texture format '" + port.type.formatParam + "'", m_feat.name.name,
                                     port.name.name);
                    continue;
                }
                loweredPort         = rc::RenderPort::Texture(slot.name, fmt);
                slot.kind           = InputSlotKind::eLogicalTexture;
                slot.expectedFormat = fmt;
            }
            else if (port.type.baseType == "buffer")
            {
                loweredPort = rc::RenderPort::Buffer(slot.name);
                slot.kind   = InputSlotKind::eLogicalBuffer;
            }
            else
            {
                const std::type_index hostType = m_hostRegistry.HostType(NameID(port.type.baseType));
                if (hostType == std::type_index(typeid(void)))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.span,
                                     "Unregistered host type '" + port.type.baseType + "' for input '" + port.name.name + "'",
                                     m_feat.name.name, port.name.name);
                    continue;
                }
                loweredPort.name = slot.name;
                loweredPort.type = hostType;
                if (hostType == std::type_index(typeid(bool)))
                {
                    slot.kind = InputSlotKind::eBool;
                }
                else if (hostType == std::type_index(typeid(uint32_t)))
                {
                    slot.kind = InputSlotKind::eUInt32;
                }
                else if (hostType == std::type_index(typeid(float)))
                {
                    slot.kind = InputSlotKind::eFloat;
                }
                else if (hostType == std::type_index(typeid(NameID)))
                {
                    slot.kind = InputSlotKind::eName;
                }
                else if (hostType == std::type_index(typeid(RHIResourcePtr<RHITexture>)))
                {
                    slot.kind = InputSlotKind::eHostTextureRefPtr;
                }
                else if (hostType == std::type_index(typeid(RHITexture*)))
                {
                    slot.kind = InputSlotKind::eHostTexturePtr;
                }
                else if (hostType == std::type_index(typeid(RHIResourcePtr<RHIBuffer>)))
                {
                    slot.kind = InputSlotKind::eHostBufferRefPtr;
                }
                else if (hostType == std::type_index(typeid(RHIBuffer*)))
                {
                    slot.kind = InputSlotKind::eHostBufferPtr;
                }
                else
                {
                    slot.kind = InputSlotKind::eOpaqueHost;
                }
            }

            outType.inputs.push_back(loweredPort);
            m_desc->inputs.push_back(slot);
        }

        for (const AstPortDecl& port : m_feat.outputs)
        {
            if (port.type.baseType == "texture")
            {
                DataFormat fmt = DataFormat::eUndefined;
                if (port.type.hasFormatParam && !ParseDataFormatName(port.type.formatParam, fmt))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL4001", port.type.formatSpan,
                                     "Unknown texture format '" + port.type.formatParam + "'", m_feat.name.name,
                                     port.name.name);
                }
                else
                {
                    outType.outputs.push_back(rc::RenderPort::Texture(NameID(port.name.name), fmt));
                }
            }
            else if (port.type.baseType == "buffer")
            {
                outType.outputs.push_back(rc::RenderPort::Buffer(NameID(port.name.name)));
            }
            else
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5016", port.type.span,
                                 "Pass-defined feature output '" + port.name.name + "' must have type 'texture' or 'buffer'",
                                 m_feat.name.name, port.name.name);
            }
        }

        for (const AstSettingDecl& setting : m_feat.settings)
        {
            rc::RenderParameter param;
            param.name = NameID(setting.name.name);
            CompiledSettingSlot slot;
            slot.name = param.name;

            if (setting.scalarType == "bool")
            {
                slot.kind   = ScalarKind::eBool;
                param.value = setting.defaultValue.boolValue;
            }
            else if (setting.scalarType == "uint32")
            {
                slot.kind   = ScalarKind::eUInt32;
                param.value = setting.defaultValue.uintValue;
                if (setting.range.present)
                {
                    param.minimum = static_cast<double>(setting.range.minValue.uintValue);
                    param.maximum = static_cast<double>(setting.range.maxValue.uintValue);
                }
            }
            else if (setting.scalarType == "float")
            {
                slot.kind         = ScalarKind::eFloat;
                const float value = (setting.defaultValue.kind == AstLiteralKind::eFloat)
                                      ? setting.defaultValue.floatValue
                                      : (setting.defaultValue.isNegative ? -static_cast<float>(setting.defaultValue.uintValue)
                                                                         : static_cast<float>(setting.defaultValue.uintValue));
                param.value       = value;
                if (setting.range.present)
                {
                    const float minV =
                        (setting.range.minValue.kind == AstLiteralKind::eFloat)
                            ? setting.range.minValue.floatValue
                            : (setting.range.minValue.isNegative ? -static_cast<float>(setting.range.minValue.uintValue)
                                                                 : static_cast<float>(setting.range.minValue.uintValue));
                    const float maxV =
                        (setting.range.maxValue.kind == AstLiteralKind::eFloat)
                            ? setting.range.maxValue.floatValue
                            : (setting.range.maxValue.isNegative ? -static_cast<float>(setting.range.maxValue.uintValue)
                                                                 : static_cast<float>(setting.range.maxValue.uintValue));
                    param.minimum = static_cast<double>(minV);
                    param.maximum = static_cast<double>(maxV);
                }
            }
            else if (setting.scalarType == "name")
            {
                slot.kind   = ScalarKind::eName;
                param.value = NameID(setting.defaultValue.stringValue);
            }

            slot.defaultValue = param.value;
            outType.defaults.push_back(param);
            m_desc->settings.push_back(slot);
            m_defaultSettings.push_back(param.value);
        }
    }

    size_t PushCompiledExpr(const CompiledExprNode& node, ExprValueType& outType)
    {
        const size_t idx = m_desc->exprNodes.size();
        m_desc->exprNodes.push_back(node);
        outType = node.type;
        return idx;
    }

    size_t CompileAstExprDepth(size_t astNodeIdx, uint32_t depth, std::string_view contextPath, ExprValueType& outType)
    {
        size_t compiledIdx = kInvalidAstIndex;
        outType            = ExprValueType::eInvalid;

        if (astNodeIdx < m_feat.exprNodes.size())
        {
            const AstExprNode& ast = m_feat.exprNodes[astNodeIdx];
            if (depth > m_desc->maxExprDepth || ast.depth > m_desc->maxExprDepth)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL0008", ast.span,
                                 "Expression tree depth exceeds configured nesting limit", contextPath);
            }
            else
            {
                CompiledExprNode node;
                if (ast.kind == AstExprKind::eLiteral)
                {
                    if (!ast.literal.valid || ast.literal.kind == AstLiteralKind::eInvalid)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5040", ast.span, "Invalid literal in expression",
                                         contextPath);
                    }
                    else if (ast.literal.kind == AstLiteralKind::eUInt32)
                    {
                        if (ast.literal.isNegative)
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5040", ast.span,
                                             "Negative integer literal is not valid for unsigned uint32 expression",
                                             contextPath);
                        }
                        else
                        {
                            node.kind    = CompiledExprKind::eConstUInt;
                            node.type    = ExprValueType::eUInt;
                            node.uintVal = ast.literal.uintValue;
                            compiledIdx  = PushCompiledExpr(node, outType);
                        }
                    }
                    else if (ast.literal.kind == AstLiteralKind::eFloat)
                    {
                        if (!std::isfinite(ast.literal.floatValue))
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5040", ast.span,
                                             "Non-finite float literal in expression", contextPath);
                        }
                        else
                        {
                            node.kind     = CompiledExprKind::eConstFloat;
                            node.type     = ExprValueType::eFloat;
                            node.floatVal = ast.literal.floatValue;
                            compiledIdx   = PushCompiledExpr(node, outType);
                        }
                    }
                    else if (ast.literal.kind == AstLiteralKind::eBool)
                    {
                        node.kind    = CompiledExprKind::eConstBool;
                        node.type    = ExprValueType::eBool;
                        node.boolVal = ast.literal.boolValue;
                        compiledIdx  = PushCompiledExpr(node, outType);
                    }
                    else if (ast.literal.kind == AstLiteralKind::eString)
                    {
                        node.kind    = CompiledExprKind::eConstName;
                        node.type    = ExprValueType::eName;
                        node.nameVal = NameID(ast.literal.stringValue);
                        compiledIdx  = PushCompiledExpr(node, outType);
                    }
                }
                else if (ast.kind == AstExprKind::eSettingRef)
                {
                    const size_t slotIdx = FindSettingSlot(ast.ident.name);
                    if (slotIdx == kInvalidAstIndex)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5041", ast.ident.span,
                                         "Unknown setting '" + ast.ident.name + "' referenced in expression", contextPath,
                                         ast.ident.name);
                    }
                    else
                    {
                        node.kind      = CompiledExprKind::eSetting;
                        node.slotIndex = slotIdx;
                        switch (m_desc->settings[slotIdx].kind)
                        {
                            case ScalarKind::eBool: node.type = ExprValueType::eBool; break;
                            case ScalarKind::eUInt32: node.type = ExprValueType::eUInt; break;
                            case ScalarKind::eFloat: node.type = ExprValueType::eFloat; break;
                            case ScalarKind::eName: node.type = ExprValueType::eName; break;
                        }
                        compiledIdx = PushCompiledExpr(node, outType);
                    }
                }
                else if (ast.kind == AstExprKind::eIdent)
                {
                    const size_t slotIdx = FindInputSlot(ast.ident.name);
                    if (slotIdx == kInvalidAstIndex)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5042", ast.ident.span,
                                         "Unknown scalar input '" + ast.ident.name + "' in expression", contextPath,
                                         ast.ident.name);
                    }
                    else
                    {
                        const InputSlotKind kind = m_desc->inputs[slotIdx].kind;
                        if (kind == InputSlotKind::eBool)
                        {
                            node.type = ExprValueType::eBool;
                        }
                        else if (kind == InputSlotKind::eUInt32)
                        {
                            node.type = ExprValueType::eUInt;
                        }
                        else if (kind == InputSlotKind::eFloat)
                        {
                            node.type = ExprValueType::eFloat;
                        }
                        else if (kind == InputSlotKind::eName)
                        {
                            node.type = ExprValueType::eName;
                        }
                        else
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5042", ast.ident.span,
                                             "Input '" + ast.ident.name
                                                 + "' is not a scalar type and cannot be used directly as a value",
                                             contextPath, ast.ident.name);
                        }
                        if (node.type != ExprValueType::eInvalid)
                        {
                            node.kind      = CompiledExprKind::eInputScalar;
                            node.slotIndex = slotIdx;
                            compiledIdx    = PushCompiledExpr(node, outType);
                        }
                    }
                }
                else if (ast.kind == AstExprKind::eMemberAccess)
                {
                    const size_t histIdx = FindHistoryByName(ast.ident.name);
                    if (histIdx != kInvalidAstIndex)
                    {
                        CompiledHistoryResource& hist = m_desc->histories[histIdx];
                        if (ast.member.name == "valid")
                        {
                            node.kind             = CompiledExprKind::eHistoryValid;
                            node.type             = ExprValueType::eBool;
                            node.slotIndex        = histIdx;
                            hist.usesValidityExpr = true;
                            compiledIdx           = PushCompiledExpr(node, outType);
                        }
                        else if (ast.member.name == "invalid")
                        {
                            node.kind             = CompiledExprKind::eHistoryInvalid;
                            node.type             = ExprValueType::eBool;
                            node.slotIndex        = histIdx;
                            hist.usesValidityExpr = true;
                            compiledIdx           = PushCompiledExpr(node, outType);
                        }
                        else if (ast.member.name == "width" || ast.member.name == "x")
                        {
                            node.kind      = CompiledExprKind::eTexWidth;
                            node.type      = ExprValueType::eUInt;
                            node.slotIndex = hist.nextAllocIndex;
                            compiledIdx    = PushCompiledExpr(node, outType);
                        }
                        else if (ast.member.name == "height" || ast.member.name == "y")
                        {
                            node.kind      = CompiledExprKind::eTexHeight;
                            node.type      = ExprValueType::eUInt;
                            node.slotIndex = hist.nextAllocIndex;
                            compiledIdx    = PushCompiledExpr(node, outType);
                        }
                        else
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5043", ast.member.span,
                                             "Unsupported property '." + ast.member.name + "' on history texture '"
                                                 + ast.ident.name + "'",
                                             contextPath, ast.ident.name);
                        }
                    }
                    else
                    {
                        const size_t verIdx = FindVersionByName(ast.ident.name);
                        if (verIdx == kInvalidAstIndex)
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5043", ast.ident.span,
                                             "Unknown resource '" + ast.ident.name + "' in member access '." + ast.member.name
                                                 + "'",
                                             contextPath, ast.ident.name);
                        }
                        else
                        {
                            const size_t            allocIdx = m_desc->versions[verIdx].allocIndex;
                            const CompiledResource& alloc    = m_desc->resources[allocIdx];
                            if (alloc.isTexture && (ast.member.name == "width" || ast.member.name == "x"))
                            {
                                node.kind      = CompiledExprKind::eTexWidth;
                                node.type      = ExprValueType::eUInt;
                                node.slotIndex = allocIdx;
                                compiledIdx    = PushCompiledExpr(node, outType);
                            }
                            else if (alloc.isTexture && (ast.member.name == "height" || ast.member.name == "y"))
                            {
                                node.kind      = CompiledExprKind::eTexHeight;
                                node.type      = ExprValueType::eUInt;
                                node.slotIndex = allocIdx;
                                compiledIdx    = PushCompiledExpr(node, outType);
                            }
                            else if (!alloc.isTexture && ast.member.name == "size")
                            {
                                node.kind      = CompiledExprKind::eBufSize;
                                node.type      = ExprValueType::eUInt;
                                node.slotIndex = allocIdx;
                                compiledIdx    = PushCompiledExpr(node, outType);
                            }
                            else
                            {
                                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5043", ast.member.span,
                                                 "Unsupported property '." + ast.member.name + "' on "
                                                     + (alloc.isTexture ? "texture '" : "buffer '") + ast.ident.name + "'",
                                                 contextPath, ast.ident.name);
                            }
                        }
                    }
                }
                else if (ast.kind == AstExprKind::eUnaryNeg)
                {
                    ExprValueType opType = ExprValueType::eInvalid;
                    const size_t  inner  = CompileAstExprDepth(ast.left, depth + 1u, contextPath, opType);
                    if (inner != kInvalidAstIndex)
                    {
                        if (opType == ExprValueType::eFloat)
                        {
                            node.kind   = CompiledExprKind::eUnaryNeg;
                            node.type   = ExprValueType::eFloat;
                            node.left   = inner;
                            compiledIdx = PushCompiledExpr(node, outType);
                        }
                        else
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", ast.span,
                                             "Unary '-' is only valid on float expressions", contextPath);
                        }
                    }
                }
                else if (ast.kind == AstExprKind::eBinary)
                {
                    ExprValueType lType = ExprValueType::eInvalid;
                    ExprValueType rType = ExprValueType::eInvalid;
                    const size_t  lIdx  = CompileAstExprDepth(ast.left, depth + 1u, contextPath, lType);
                    const size_t  rIdx  = CompileAstExprDepth(ast.right, depth + 1u, contextPath, rType);
                    if (lIdx != kInvalidAstIndex && rIdx != kInvalidAstIndex)
                    {
                        if (lType == ExprValueType::eUInt && rType == ExprValueType::eUInt)
                        {
                            node.type = ExprValueType::eUInt;
                        }
                        else if (lType == ExprValueType::eFloat && rType == ExprValueType::eFloat)
                        {
                            node.type = ExprValueType::eFloat;
                        }
                        else
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", ast.span,
                                             "Arithmetic binary operator requires matching uint32 or float operands",
                                             contextPath);
                        }

                        if (node.type != ExprValueType::eInvalid)
                        {
                            switch (ast.binaryOp)
                            {
                                case AstBinaryOp::eAdd: node.kind = CompiledExprKind::eAdd; break;
                                case AstBinaryOp::eSub: node.kind = CompiledExprKind::eSub; break;
                                case AstBinaryOp::eMul: node.kind = CompiledExprKind::eMul; break;
                                case AstBinaryOp::eDiv: node.kind = CompiledExprKind::eDiv; break;
                            }
                            node.left   = lIdx;
                            node.right  = rIdx;
                            compiledIdx = PushCompiledExpr(node, outType);
                        }
                    }
                }
                else if (ast.kind == AstExprKind::eBuiltinCall)
                {
                    ExprValueType lType = ExprValueType::eInvalid;
                    ExprValueType rType = ExprValueType::eInvalid;
                    const size_t  lIdx  = CompileAstExprDepth(ast.left, depth + 1u, contextPath, lType);
                    const size_t  rIdx  = CompileAstExprDepth(ast.right, depth + 1u, contextPath, rType);
                    if (lIdx != kInvalidAstIndex && rIdx != kInvalidAstIndex)
                    {
                        if (ast.builtinOp == AstBuiltinOp::eCeilDiv)
                        {
                            if (lType == ExprValueType::eUInt && rType == ExprValueType::eUInt)
                            {
                                node.kind   = CompiledExprKind::eCeilDiv;
                                node.type   = ExprValueType::eUInt;
                                node.left   = lIdx;
                                node.right  = rIdx;
                                compiledIdx = PushCompiledExpr(node, outType);
                            }
                            else
                            {
                                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", ast.span,
                                                 "'ceil_div' requires uint32 operands", contextPath);
                            }
                        }
                        else if ((lType == ExprValueType::eUInt && rType == ExprValueType::eUInt)
                                 || (lType == ExprValueType::eFloat && rType == ExprValueType::eFloat))
                        {
                            node.kind = (ast.builtinOp == AstBuiltinOp::eMin) ? CompiledExprKind::eMin : CompiledExprKind::eMax;
                            node.type = lType;
                            node.left = lIdx;
                            node.right  = rIdx;
                            compiledIdx = PushCompiledExpr(node, outType);
                        }
                        else
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", ast.span,
                                             "'min'/'max' requires matching uint32 or float operands", contextPath);
                        }
                    }
                }
            }
        }
        return compiledIdx;
    }

    size_t CompileAstExpr(size_t astNodeIdx, std::string_view contextPath, ExprValueType& outType)
    {
        return CompileAstExprDepth(astNodeIdx, 1u, contextPath, outType);
    }

    bool EvaluateStaticExpr(size_t            exprIdx,
                            const SourceSpan& span,
                            std::string_view  contextPath,
                            EvalValue&        outVal,
                            bool&             outIsDyn)
    {
        const std::span<const std::variant<bool, uint32_t, float, NameID>> settingSpan(m_defaultSettings.data(),
                                                                                       m_defaultSettings.size());
        EvalContext ctx{*m_desc, settingSpan, nullptr, &m_staticTexW, &m_staticTexH, &m_staticBufSize, nullptr, false};
        std::string err;
        const bool  ok = EvalExprNode(ctx, exprIdx, outVal, outIsDyn, err);
        if (!ok)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5045", span, err, contextPath);
        }
        return ok;
    }

    void RegisterBaseAllocation(const CompiledResource& res)
    {
        const size_t allocIdx = m_desc->resources.size();
        m_desc->resources.push_back(res);

        CompiledVersion baseVer;
        baseVer.name              = res.name;
        baseVer.allocIndex        = allocIdx;
        baseVer.prevVersionIndex  = kInvalidAstIndex;
        baseVer.nextVersionIndex  = kInvalidAstIndex;
        baseVer.versionNumber     = 0u;
        baseVer.guaranteedDefined = res.initialDefined;
        m_desc->versions.push_back(baseVer);

        m_staticBufKnown.push_back(false);
        m_staticBufSize.push_back(0u);
        m_staticTexKnown.push_back(false);
        m_staticTexW.push_back(0u);
        m_staticTexH.push_back(0u);
    }

    void CompileResourcesAndVersions()
    {
        for (size_t i = 0u; i < m_desc->inputs.size(); ++i)
        {
            const CompiledInputSlot& slot = m_desc->inputs[i];
            if (slot.kind == InputSlotKind::eLogicalTexture || slot.kind == InputSlotKind::eLogicalBuffer)
            {
                CompiledResource res;
                res.name           = slot.name;
                res.isTexture      = (slot.kind == InputSlotKind::eLogicalTexture);
                res.origin         = ResourceOrigin::eLogicalPin;
                res.inputSlot      = i;
                res.format         = slot.expectedFormat;
                res.initialDefined = true;
                RegisterBaseAllocation(res);
            }
        }

        HeapVector<size_t> importedInputSlots;
        for (const AstImportResDecl& imp : m_feat.importResources)
        {
            const size_t inputSlot = FindInputSlot(imp.inputPin.name);
            if (inputSlot == kInvalidAstIndex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5005", imp.inputPin.span,
                                 "Resource import references undeclared feature input '" + imp.inputPin.name + "'",
                                 m_feat.name.name, imp.name.name);
                continue;
            }
            bool dupInputPin = false;
            for (const size_t prevSlot : importedInputSlots)
            {
                if (prevSlot == inputSlot)
                {
                    dupInputPin = true;
                    break;
                }
            }
            if (dupInputPin)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5011", imp.inputPin.span,
                                 "Host input '" + imp.inputPin.name
                                     + "' cannot be imported multiple times (incompatible alias)",
                                 m_feat.name.name, imp.name.name);
                continue;
            }
            const InputSlotKind slotKind = m_desc->inputs[inputSlot].kind;
            const bool          typeOk =
                imp.isTexture ? (slotKind == InputSlotKind::eHostTextureRefPtr || slotKind == InputSlotKind::eHostTexturePtr)
                              : (slotKind == InputSlotKind::eHostBufferRefPtr || slotKind == InputSlotKind::eHostBufferPtr);
            if (!typeOk)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5012", imp.inputPin.span,
                                 "Input '" + imp.inputPin.name + "' does not have a compatible host "
                                     + (imp.isTexture ? "texture" : "buffer") + " type for import",
                                 m_feat.name.name, imp.name.name);
                continue;
            }
            ImportContentsKind contentsKind = ImportContentsKind::eUndefined;
            std::string        contentsErr;
            if (!ParseImportContentsMode(imp.contents.name, imp.isTexture, contentsKind, contentsErr))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5013", imp.contents.span, contentsErr, m_feat.name.name,
                                 imp.name.name);
                continue;
            }

            importedInputSlots.push_back(inputSlot);
            CompiledResource res;
            res.name           = NameID(imp.name.name);
            res.isTexture      = imp.isTexture;
            res.origin         = ResourceOrigin::eHostImport;
            res.inputSlot      = inputSlot;
            res.importContents = contentsKind;
            res.initialDefined = (contentsKind == ImportContentsKind::ePreserve || contentsKind == ImportContentsKind::eDefined
                                  || contentsKind == ImportContentsKind::eHostWritten);
            RegisterBaseAllocation(res);
        }

        for (const AstTransientResDecl& tr : m_feat.transientResources)
        {
            CompileTransientResource(tr);
        }

        for (const AstHistoryResDecl& hist : m_feat.historyResources)
        {
            CompileHistoryResource(hist);
        }

        for (const AstVersionDecl& ver : m_feat.versions)
        {
            const size_t prevIdx =
                ResolveResourceRefVersion(ver.previous, m_feat.name.name, ver.name.name, "Version '" + ver.name.name + "'");
            if (prevIdx == kInvalidAstIndex)
            {
                continue;
            }
            const CompiledResource& prevAlloc = m_desc->resources[m_desc->versions[prevIdx].allocIndex];
            if (prevAlloc.origin == ResourceOrigin::eHistoryPrev)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5065", ver.previous.span,
                                 "Cannot create a write version of read-only history input '"
                                     + std::string(prevAlloc.name.CStr()) + "'; write to '.next' instead",
                                 m_feat.name.name, ver.name.name);
            }
            else if (m_desc->versions[prevIdx].nextVersionIndex != kInvalidAstIndex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5020", ver.span,
                                 "Resource version '" + ver.previous.name.name
                                     + "' already has a successor version; branching version chains are invalid",
                                 m_feat.name.name, ver.name.name);
            }
            else
            {
                const size_t    newIdx = m_desc->versions.size();
                CompiledVersion cv;
                cv.name                                    = NameID(ver.name.name);
                cv.allocIndex                              = m_desc->versions[prevIdx].allocIndex;
                cv.prevVersionIndex                        = prevIdx;
                cv.nextVersionIndex                        = kInvalidAstIndex;
                cv.versionNumber                           = m_desc->versions[prevIdx].versionNumber + 1u;
                cv.guaranteedDefined                       = false;
                m_desc->versions[prevIdx].nextVersionIndex = newIdx;
                m_desc->versions.push_back(cv);
            }
        }
    }

    void CompileTransientResource(const AstTransientResDecl& tr)
    {
        CompiledResource res;
        res.name           = NameID(tr.name.name);
        res.isTexture      = tr.isTexture;
        res.origin         = ResourceOrigin::eTransient;
        res.initialDefined = false;

        bool valid         = true;
        if (!tr.hasUsage || tr.usages.empty())
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", tr.span,
                             "Transient resource '" + tr.name.name + "' must declare at least one usage flag", m_feat.name.name,
                             tr.name.name);
            valid = false;
        }

        if (tr.isTexture)
        {
            for (const AstIdentifier& u : tr.usages)
            {
                RHITextureUsageFlagBits flag{};
                if (!ParseTextureUsageFlag(u.name, flag))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", u.span, "Unknown texture usage flag '" + u.name + "'",
                                     m_feat.name.name, tr.name.name);
                    valid = false;
                }
                else
                {
                    res.texUsage.SetFlag(flag);
                }
            }
            if (!tr.hasFormat)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", tr.span,
                                 "Transient texture '" + tr.name.name + "' must declare 'format'", m_feat.name.name,
                                 tr.name.name);
                valid = false;
            }
            else if (tr.format.isResourceFormat)
            {
                const size_t srcAlloc = ResolveFormatSourceAlloc(tr.format);
                if (srcAlloc == kInvalidAstIndex || !m_desc->resources[srcAlloc].isTexture)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", tr.format.span,
                                     "Format reference '" + tr.format.resourceRef.name.name
                                         + ".format' must name a declared texture resource",
                                     m_feat.name.name, tr.name.name);
                    valid = false;
                }
                else
                {
                    res.formatFromResource = true;
                    res.formatSourceAlloc  = srcAlloc;
                }
            }
            else if (!ParseDataFormatName(tr.format.formatName.name, res.format))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", tr.format.formatName.span,
                                 "Unknown texture format '" + tr.format.formatName.name + "'", m_feat.name.name, tr.name.name);
                valid = false;
            }
            else if (!IsSupportedV1ColorFormat(res.format))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", tr.format.formatName.span,
                                 "Transient texture format '" + tr.format.formatName.name
                                     + "' is unsupported in v1 (requires single-plane uncompressed color format)",
                                 m_feat.name.name, tr.name.name);
                valid = false;
            }

            if (!tr.hasExtent)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", tr.span,
                                 "Transient texture '" + tr.name.name + "' must declare 'extent'", m_feat.name.name,
                                 tr.name.name);
                valid = false;
            }
            else
            {
                ExprValueType xType = ExprValueType::eInvalid;
                ExprValueType yType = ExprValueType::eInvalid;
                res.extentXExpr     = CompileAstExpr(tr.extentX, m_feat.name.name, xType);
                res.extentYExpr     = CompileAstExpr(tr.extentY, m_feat.name.name, yType);
                if (res.extentXExpr == kInvalidAstIndex || res.extentYExpr == kInvalidAstIndex || xType != ExprValueType::eUInt
                    || yType != ExprValueType::eUInt)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", tr.span,
                                     "Transient texture extent components must be uint32 expressions", m_feat.name.name,
                                     tr.name.name);
                    valid = false;
                }
            }
        }
        else
        {
            for (const AstIdentifier& u : tr.usages)
            {
                RHIBufferUsageFlagBits flag{};
                if (!ParseBufferUsageFlag(u.name, flag))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", u.span, "Unknown buffer usage flag '" + u.name + "'",
                                     m_feat.name.name, tr.name.name);
                    valid = false;
                }
                else
                {
                    res.bufUsage.SetFlag(flag);
                }
            }
            if (!tr.hasSize)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", tr.span,
                                 "Transient buffer '" + tr.name.name + "' must declare 'size'", m_feat.name.name, tr.name.name);
                valid = false;
            }
            else
            {
                ExprValueType szType = ExprValueType::eInvalid;
                res.sizeExpr         = CompileAstExpr(tr.sizeExpr, m_feat.name.name, szType);
                if (res.sizeExpr == kInvalidAstIndex || szType != ExprValueType::eUInt)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", tr.span,
                                     "Transient buffer size must be a uint32 expression", m_feat.name.name, tr.name.name);
                    valid = false;
                }
            }
        }

        if (valid)
        {
            const size_t allocIdx = m_desc->resources.size();
            RegisterBaseAllocation(res);

            const DeviceLimits limits = m_host.deviceLimits.has_value() ? *m_host.deviceLimits : DeviceLimits{};
            if (res.isTexture)
            {
                EvalValue ex;
                EvalValue ey;
                bool      dx = false;
                bool      dy = false;
                if (EvaluateStaticExpr(res.extentXExpr, tr.span, m_feat.name.name, ex, dx)
                    && EvaluateStaticExpr(res.extentYExpr, tr.span, m_feat.name.name, ey, dy) && !dx && !dy)
                {
                    if (ex.uintVal == 0u || ey.uintVal == 0u || ex.uintVal > limits.maxTextureDimension2D
                        || ey.uintVal > limits.maxTextureDimension2D)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5046", tr.span,
                                         "Transient texture '" + tr.name.name + "' extent (" + std::to_string(ex.uintVal) + ", "
                                             + std::to_string(ey.uintVal) + ") is invalid or exceeds device limits",
                                         m_feat.name.name, tr.name.name);
                    }
                    else
                    {
                        m_staticTexKnown[allocIdx] = true;
                        m_staticTexW[allocIdx]     = static_cast<uint32_t>(ex.uintVal);
                        m_staticTexH[allocIdx]     = static_cast<uint32_t>(ey.uintVal);
                    }
                }
            }
            else
            {
                EvalValue es;
                bool      ds = false;
                if (EvaluateStaticExpr(res.sizeExpr, tr.span, m_feat.name.name, es, ds) && !ds)
                {
                    if (es.uintVal == 0u)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5046", tr.span,
                                         "Transient buffer '" + tr.name.name + "' size must be greater than zero",
                                         m_feat.name.name, tr.name.name);
                    }
                    else if (m_host.deviceLimits.has_value() && res.bufUsage.HasFlag(RHIBufferUsageFlagBits::eStorageBuffer)
                             && es.uintVal > static_cast<uint64_t>(limits.maxStorageBufferRange))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5046", tr.span,
                                         "Transient storage buffer '" + tr.name.name + "' size (" + std::to_string(es.uintVal)
                                             + " bytes) exceeds device maxStorageBufferRange ("
                                             + std::to_string(limits.maxStorageBufferRange) + ")",
                                         m_feat.name.name, tr.name.name);
                    }
                    else
                    {
                        m_staticBufKnown[allocIdx] = true;
                        m_staticBufSize[allocIdx]  = es.uintVal;
                    }
                }
            }
        }
    }

    void CompileHistoryResource(const AstHistoryResDecl& hist)
    {
        CompiledResource baseRes;
        baseRes.isTexture = true;

        bool valid        = true;
        if (!hist.hasUsage || hist.usages.empty())
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", hist.span,
                             "History texture '" + hist.name.name + "' must declare at least one usage flag", m_feat.name.name,
                             hist.name.name);
            valid = false;
        }
        else
        {
            for (const AstIdentifier& u : hist.usages)
            {
                RHITextureUsageFlagBits flag{};
                if (!ParseTextureUsageFlag(u.name, flag))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", u.span, "Unknown texture usage flag '" + u.name + "'",
                                     m_feat.name.name, hist.name.name);
                    valid = false;
                }
                else
                {
                    baseRes.texUsage.SetFlag(flag);
                }
            }
        }

        if (!hist.hasFormat)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", hist.span,
                             "History texture '" + hist.name.name + "' must declare 'format'", m_feat.name.name,
                             hist.name.name);
            valid = false;
        }
        else if (hist.format.isResourceFormat)
        {
            const size_t srcAlloc = ResolveFormatSourceAlloc(hist.format);
            if (srcAlloc == kInvalidAstIndex || !m_desc->resources[srcAlloc].isTexture)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", hist.format.span,
                                 "Format reference '" + hist.format.resourceRef.name.name
                                     + ".format' must name a declared texture resource",
                                 m_feat.name.name, hist.name.name);
                valid = false;
            }
            else
            {
                baseRes.formatFromResource = true;
                baseRes.formatSourceAlloc  = srcAlloc;
            }
        }
        else if (!ParseDataFormatName(hist.format.formatName.name, baseRes.format))
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", hist.format.formatName.span,
                             "Unknown texture format '" + hist.format.formatName.name + "'", m_feat.name.name, hist.name.name);
            valid = false;
        }
        else if (!IsSupportedV1ColorFormat(baseRes.format))
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", hist.format.formatName.span,
                             "History texture format '" + hist.format.formatName.name
                                 + "' is unsupported in v1 (requires single-plane uncompressed color format)",
                             m_feat.name.name, hist.name.name);
            valid = false;
        }

        if (!hist.hasExtent)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5014", hist.span,
                             "History texture '" + hist.name.name + "' must declare 'extent'", m_feat.name.name,
                             hist.name.name);
            valid = false;
        }
        else
        {
            ExprValueType xType = ExprValueType::eInvalid;
            ExprValueType yType = ExprValueType::eInvalid;
            baseRes.extentXExpr = CompileAstExpr(hist.extentX, m_feat.name.name, xType);
            baseRes.extentYExpr = CompileAstExpr(hist.extentY, m_feat.name.name, yType);
            if (baseRes.extentXExpr == kInvalidAstIndex || baseRes.extentYExpr == kInvalidAstIndex
                || xType != ExprValueType::eUInt || yType != ExprValueType::eUInt)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", hist.span,
                                 "History texture extent components must be uint32 expressions", m_feat.name.name,
                                 hist.name.name);
                valid = false;
            }
        }

        size_t invalidInputSlot = kInvalidAstIndex;
        if (hist.hasInvalid)
        {
            if (hist.invalidSource.hasSecond)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5062", hist.invalidSource.span,
                                 "History 'invalid' flag must reference a single bool feature input", m_feat.name.name,
                                 hist.name.name);
                valid = false;
            }
            else
            {
                invalidInputSlot = FindInputSlot(hist.invalidSource.first.name);
                if (invalidInputSlot == kInvalidAstIndex || m_desc->inputs[invalidInputSlot].kind != InputSlotKind::eBool)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5062", hist.invalidSource.span,
                                     "History 'invalid' flag '" + hist.invalidSource.first.name
                                         + "' must reference a 'bool' feature input",
                                     m_feat.name.name, hist.name.name);
                    valid = false;
                }
            }
        }

        if (valid)
        {
            const size_t histIdx     = m_desc->histories.size();
            const size_t prevAlloc   = m_desc->resources.size();
            const size_t prevVer     = m_desc->versions.size();

            CompiledResource prevRes = baseRes;
            prevRes.name             = NameID(hist.name.name + ".prev");
            prevRes.origin           = ResourceOrigin::eHistoryPrev;
            prevRes.historyIndex     = histIdx;
            prevRes.initialDefined   = true;
            RegisterBaseAllocation(prevRes);

            const size_t     nextAlloc = m_desc->resources.size();
            const size_t     nextVer   = m_desc->versions.size();
            CompiledResource nextRes   = baseRes;
            nextRes.name               = NameID(hist.name.name + ".next");
            nextRes.origin             = ResourceOrigin::eHistoryNext;
            nextRes.historyIndex       = histIdx;
            nextRes.initialDefined     = false;
            RegisterBaseAllocation(nextRes);

            CompiledHistoryResource ch;
            ch.name                 = NameID(hist.name.name);
            ch.prevAllocIndex       = prevAlloc;
            ch.nextAllocIndex       = nextAlloc;
            ch.prevBaseVersionIndex = prevVer;
            ch.nextBaseVersionIndex = nextVer;
            ch.invalidInputSlot     = invalidInputSlot;
            m_desc->histories.push_back(ch);

            const DeviceLimits limits = m_host.deviceLimits.has_value() ? *m_host.deviceLimits : DeviceLimits{};
            EvalValue          ex;
            EvalValue          ey;
            bool               dx = false;
            bool               dy = false;
            if (EvaluateStaticExpr(baseRes.extentXExpr, hist.span, m_feat.name.name, ex, dx)
                && EvaluateStaticExpr(baseRes.extentYExpr, hist.span, m_feat.name.name, ey, dy) && !dx && !dy)
            {
                if (ex.uintVal == 0u || ey.uintVal == 0u || ex.uintVal > limits.maxTextureDimension2D
                    || ey.uintVal > limits.maxTextureDimension2D)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5046", hist.span,
                                     "History texture '" + hist.name.name + "' extent (" + std::to_string(ex.uintVal) + ", "
                                         + std::to_string(ey.uintVal) + ") is invalid or exceeds device limits",
                                     m_feat.name.name, hist.name.name);
                }
                else
                {
                    m_staticTexKnown[prevAlloc] = true;
                    m_staticTexW[prevAlloc]     = static_cast<uint32_t>(ex.uintVal);
                    m_staticTexH[prevAlloc]     = static_cast<uint32_t>(ey.uintVal);
                    m_staticTexKnown[nextAlloc] = true;
                    m_staticTexW[nextAlloc]     = static_cast<uint32_t>(ex.uintVal);
                    m_staticTexH[nextAlloc]     = static_cast<uint32_t>(ey.uintVal);
                }
            }
        }
    }

    void CompilePasses(HeapVector<std::string>& outPrograms, HeapVector<std::string>& outDeferred)
    {
        for (size_t pIdx = 0u; pIdx < m_feat.passes.size(); ++pIdx)
        {
            const AstPassDecl& astPass  = m_feat.passes[pIdx];
            const std::string  passPath = m_feat.name.name + "/" + astPass.name.name;
            CompiledPass       cPass;
            cPass.name         = NameID(astPass.name.name);
            cPass.allowCulling = astPass.allowCulling;
            cPass.neverCull    = astPass.neverCull;

            if (astPass.allowCulling && astPass.neverCull)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5028", astPass.neverCullSpan,
                                 "Pass '" + astPass.name.name + "' cannot specify both 'allow_culling' and 'never_cull'",
                                 passPath);
            }

            if (astPass.kind == AstPassKind::eCompute)
            {
                cPass.kind = CompiledPassKind::eCompute;
                CompileComputePass(astPass, pIdx, passPath, cPass, outPrograms, outDeferred);
            }
            else if (astPass.kind == AstPassKind::eTransfer)
            {
                cPass.kind = CompiledPassKind::eTransfer;
                CompileTransferPass(astPass, pIdx, passPath, cPass);
            }
            else if (astPass.kind == AstPassKind::eRaster)
            {
                cPass.kind = CompiledPassKind::eRaster;
                CompileRasterPass(astPass, pIdx, passPath, cPass, outPrograms, outDeferred);
            }

            m_desc->passes.push_back(std::move(cPass));
        }
    }

    void CompileComputePass(const AstPassDecl&       astPass,
                            size_t                   passIdx,
                            std::string_view         passPath,
                            CompiledPass&            outPass,
                            HeapVector<std::string>& outPrograms,
                            HeapVector<std::string>& outDeferred)
    {
        if (!astPass.copyBuffers.empty() || !astPass.copyTextures.empty() || !astPass.colorAttachments.empty()
            || !astPass.viewports.empty() || astPass.hasDrawFullscreen || astPass.neverCull)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5007", astPass.span,
                             "Compute pass '" + astPass.name.name + "' contains non-compute pass statements", passPath);
        }

        if (!astPass.hasProgram || !astPass.program.valid || astPass.program.value.empty())
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5008", astPass.span,
                             "Compute pass '" + astPass.name.name + "' must declare a valid 'program'", passPath);
        }
        else
        {
            outPass.programName = NameID(astPass.program.value);
            AddUniqueString(outPrograms, astPass.program.value);
        }

        if (astPass.dispatches.size() != 1u)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5009", astPass.span,
                             "Compute pass '" + astPass.name.name + "' must declare exactly one 'dispatch' statement",
                             passPath);
        }

        const ProgramContract* contract = astPass.hasProgram ? m_host.FindProgram(astPass.program.value) : nullptr;
        if (contract != nullptr)
        {
            outPass.hasOfflineContract = true;
            outPass.offlineContract    = *contract;
            const bool onlyCompute     = contract->stages.HasFlag(RHIShaderStageFlagBits::eCompute)
                                      && (int64_t(contract->stages) == int64_t(RHIShaderStageFlagBits::eCompute));
            if (!onlyCompute)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", astPass.program.span,
                                 "Program '" + astPass.program.value + "' does not match compute shader stage contract",
                                 passPath);
            }
        }
        else if (astPass.hasProgram && (m_host.requireProgramContracts || !m_host.programs.empty()))
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5010", astPass.program.span,
                             "Unknown shader program '" + astPass.program.value + "' not registered in host contract",
                             passPath);
        }
        else if (astPass.hasProgram)
        {
            AddUniqueString(outDeferred,
                            "Shader program contract for '" + astPass.program.value + "' deferred to device reflection");
        }

        HeapVector<size_t> boundAllocs;
        HeapVector<bool>   boundAllocWritable;
        bool               staticElemCountKnown = false;
        uint64_t           staticElemCount      = 0u;
        CompilePassShaderBindings(astPass, contract, passIdx, passPath, false, outPass, boundAllocs, boundAllocWritable,
                                  staticElemCountKnown, staticElemCount, outDeferred);

        if (astPass.dispatches.size() == 1u)
        {
            CompileComputeDispatch(astPass.dispatches[0], contract, passPath, staticElemCountKnown, staticElemCount, outPass);
        }
    }

    void CompilePassShaderBindings(const AstPassDecl&       astPass,
                                   const ProgramContract*   contract,
                                   size_t                   passIdx,
                                   std::string_view         passPath,
                                   bool                     isRaster,
                                   CompiledPass&            outPass,
                                   HeapVector<size_t>&      boundAllocs,
                                   HeapVector<bool>&        boundAllocWritable,
                                   bool&                    outStaticElemCountKnown,
                                   uint64_t&                outStaticElemCount,
                                   HeapVector<std::string>& outDeferred)
    {
        outStaticElemCountKnown = false;
        outStaticElemCount      = 0u;

        for (const AstBindStmt& bind : astPass.binds)
        {
            CompiledComputeBind cb;
            cb.glslName  = NameID(bind.glslName.value);
            cb.kind      = bind.kind;
            cb.fullWrite = bind.fullWrite;
            if (isRaster && (bind.kind == ProgramBindingKind::eStorageBuffer || bind.kind == ProgramBindingKind::eStorageImage))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.kindSpan,
                                 "Storage binding '" + bind.glslName.value
                                     + "' is not supported in v1 fullscreen raster passes",
                                 passPath, bind.glslName.value);
                outPass.binds.push_back(std::move(cb));
                continue;
            }

            const ProgramBindingContract* contractBind =
                (contract != nullptr) ? contract->FindBinding(bind.glslName.value) : nullptr;

            if (contract != nullptr)
            {
                if (contractBind == nullptr)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5033", bind.glslName.span,
                                     "Shader program '" + contract->name + "' has no binding named '" + bind.glslName.value
                                         + "'",
                                     passPath, bind.glslName.value);
                }
                else
                {
                    cb.readable            = contractBind->readable;
                    cb.writable            = contractBind->writable;
                    cb.accessKnownOffline  = true;
                    cb.elementByteSize     = contractBind->elementByteSize > 0u ? contractBind->elementByteSize : 4u;
                    cb.requiredScalarKind  = contractBind->valueScalarKind;
                    cb.requiredImageFormat = contractBind->storageImageFormat;
                    if (!isRaster && !contract->elementCountBinding.empty()
                        && bind.glslName.value == contract->elementCountBinding)
                    {
                        cb.requiredScalarKind = ProgramValueScalarKind::eUInt32;
                    }
                }
            }

            if (bind.kind == ProgramBindingKind::eValue)
            {
                if (bind.fullWrite)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5031", bind.fullWriteSpan,
                                     "'full_write' is not valid on 'value' binding '" + bind.glslName.value + "'", passPath,
                                     bind.glslName.value);
                }
                ExprValueType valType = ExprValueType::eInvalid;
                cb.valueExpr          = CompileAstExpr(bind.exprIdx, passPath, valType);
                cb.valueType          = valType;
                if (cb.valueExpr != kInvalidAstIndex)
                {
                    if (valType != ExprValueType::eUInt && valType != ExprValueType::eFloat && valType != ExprValueType::eBool)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.span,
                                         "'value' binding '" + bind.glslName.value
                                             + "' must evaluate to uint32, float, or bool",
                                         passPath, bind.glslName.value);
                    }
                    else
                    {
                        cb.valueByteSize = 4u;
                        EvalValue ev;
                        bool      isDyn = false;
                        if (EvaluateStaticExpr(cb.valueExpr, bind.span, passPath, ev, isDyn) && !isDyn && !isRaster
                            && contract != nullptr && !contract->elementCountBinding.empty()
                            && bind.glslName.value == contract->elementCountBinding && ev.type == ExprValueType::eUInt)
                        {
                            outStaticElemCountKnown = true;
                            outStaticElemCount      = ev.uintVal;
                        }
                    }
                }
                if (contractBind != nullptr
                    && !BindingKindMatchesContract(bind.kind, false, *contractBind, cb.valueType, cb.valueByteSize))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.span,
                                     "Value binding '" + bind.glslName.value
                                         + "' scalar type or byte layout disagrees with shader program contract",
                                     passPath, bind.glslName.value);
                }
                if (!isRaster && contract != nullptr && !contract->elementCountBinding.empty()
                    && bind.glslName.value == contract->elementCountBinding)
                {
                    outPass.elementCountBindIndex = outPass.binds.size();
                    if (cb.valueType != ExprValueType::eUInt)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.span,
                                         "Element count binding '" + bind.glslName.value + "' must have type 'uint32'",
                                         passPath, bind.glslName.value);
                    }
                }
            }
            else if (bind.kind == ProgramBindingKind::eSampler)
            {
                if (bind.fullWrite)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5031", bind.fullWriteSpan,
                                     "'full_write' is not valid on 'sampler' binding", passPath, bind.glslName.value);
                }
                cb.samplerName = NameID(bind.samplerName.value);
                cb.hasSampler  = true;
                if (contractBind != nullptr
                    && !BindingKindMatchesContract(bind.kind, true, *contractBind, ExprValueType::eInvalid, 0u))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.kindSpan,
                                     "Binding '" + bind.glslName.value + "' kind disagrees with shader program contract",
                                     passPath, bind.glslName.value);
                }
                if (!m_host.HasSampler(bind.samplerName.value))
                {
                    if (m_host.requireProgramContracts || !m_host.samplers.empty())
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5033", bind.samplerName.span,
                                         "Unknown or missing host sampler '" + bind.samplerName.value + "'", passPath,
                                         bind.glslName.value);
                    }
                    else
                    {
                        AddUniqueString(outDeferred,
                                        "Host sampler '" + bind.samplerName.value + "' deferred to device binding");
                    }
                }
            }
            else
            {
                CompileResourceComputeBind(astPass, bind, contractBind, passIdx, passPath, cb, boundAllocs, boundAllocWritable,
                                           outDeferred);
            }

            outPass.binds.push_back(std::move(cb));
        }

        if (contract != nullptr)
        {
            for (const ProgramBindingContract& required : contract->bindings)
            {
                bool found = false;
                for (const CompiledComputeBind& bound : outPass.binds)
                {
                    if (std::string_view(bound.glslName.CStr()) == required.name)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5032", astPass.span,
                                     std::string(isRaster ? "Raster" : "Compute") + " pass '" + astPass.name.name
                                         + "' is missing required shader binding '" + required.name + "' for program '"
                                         + contract->name + "'",
                                     passPath, required.name);
                }
            }
        }
    }

    void CompileResourceComputeBind(const AstPassDecl&            astPass,
                                    const AstBindStmt&            bind,
                                    const ProgramBindingContract* contractBind,
                                    size_t                        passIdx,
                                    std::string_view              passPath,
                                    CompiledComputeBind&          cb,
                                    HeapVector<size_t>&           boundAllocs,
                                    HeapVector<bool>&             boundAllocWritable,
                                    HeapVector<std::string>&      outDeferred)
    {
        if (bind.valueKind == AstBindValueKind::eCombinedSamplerTexture)
        {
            cb.samplerName = NameID(bind.samplerName.value);
            cb.hasSampler  = true;
            if (bind.samplerName.value.empty())
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5033", bind.samplerName.span,
                                 "Empty host sampler name in sampled_texture binding '" + bind.glslName.value + "'", passPath,
                                 bind.glslName.value);
            }
            else if (!m_host.HasSampler(bind.samplerName.value))
            {
                if (m_host.requireProgramContracts || !m_host.samplers.empty())
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5033", bind.samplerName.span,
                                     "Unknown or missing host sampler '" + bind.samplerName.value + "'", passPath,
                                     bind.glslName.value);
                }
                else
                {
                    AddUniqueString(outDeferred, "Host sampler '" + bind.samplerName.value + "' deferred to device binding");
                }
            }
        }
        else if (bind.kind == ProgramBindingKind::eSampledTexture)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.resourceRef.span,
                             "Binding '" + bind.glslName.value
                                 + "' requires a combined sampler and texture '(samplerName, texture)'; missing sampler",
                             passPath, bind.glslName.value);
        }

        const size_t verIdx =
            ResolveResourceRefVersion(bind.resourceRef, passPath, bind.glslName.value, "Binding '" + bind.glslName.value + "'");
        if (verIdx != kInvalidAstIndex)
        {
            cb.versionIndex               = verIdx;
            CompiledVersion&        ver   = m_desc->versions[verIdx];
            const CompiledResource& alloc = m_desc->resources[ver.allocIndex];

            const bool expectsTexture =
                (bind.kind == ProgramBindingKind::eStorageImage || bind.kind == ProgramBindingKind::eSampledTexture);
            if (alloc.isTexture != expectsTexture)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.resourceRef.span,
                                 "Binding '" + bind.glslName.value + "' expects a " + (expectsTexture ? "texture" : "buffer")
                                     + ", but '" + bind.resourceRef.name.name + "' is a "
                                     + (alloc.isTexture ? "texture" : "buffer"),
                                 passPath, bind.glslName.value);
            }

            if (alloc.origin == ResourceOrigin::eTransient || alloc.origin == ResourceOrigin::eHistoryPrev
                || alloc.origin == ResourceOrigin::eHistoryNext)
            {
                if (bind.kind == ProgramBindingKind::eStorageBuffer
                    && !alloc.bufUsage.HasFlag(RHIBufferUsageFlagBits::eStorageBuffer))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.resourceRef.span,
                                     "Transient buffer '" + std::string(alloc.name.CStr()) + "' lacks StorageBuffer usage",
                                     passPath, bind.glslName.value);
                }
                else if (bind.kind == ProgramBindingKind::eUniformBuffer
                         && !alloc.bufUsage.HasFlag(RHIBufferUsageFlagBits::eUniformBuffer))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.resourceRef.span,
                                     "Transient buffer '" + std::string(alloc.name.CStr()) + "' lacks UniformBuffer usage",
                                     passPath, bind.glslName.value);
                }
                else if (bind.kind == ProgramBindingKind::eStorageImage
                         && !alloc.texUsage.HasFlag(RHITextureUsageFlagBits::eStorage))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.resourceRef.span,
                                     "Texture '" + std::string(alloc.name.CStr()) + "' lacks Storage usage", passPath,
                                     bind.glslName.value);
                }
                else if (bind.kind == ProgramBindingKind::eSampledTexture
                         && !alloc.texUsage.HasFlag(RHITextureUsageFlagBits::eSampled))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.resourceRef.span,
                                     "Texture '" + std::string(alloc.name.CStr()) + "' lacks Sampled usage", passPath,
                                     bind.glslName.value);
                }
            }

            // Storage image format compatibility check when statically known.
            if (bind.kind == ProgramBindingKind::eStorageImage && cb.requiredImageFormat != DataFormat::eUndefined)
            {
                const DataFormat staticFmt = ResolveStaticTextureFormat(ver.allocIndex);
                if (staticFmt != DataFormat::eUndefined && staticFmt != cb.requiredImageFormat)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.resourceRef.span,
                                     "Storage image '" + bind.resourceRef.name.name
                                         + "' format disagrees with shader storage image format contract",
                                     passPath, bind.glslName.value);
                }
            }

            if (!cb.accessKnownOffline
                && (bind.kind == ProgramBindingKind::eStorageBuffer || bind.kind == ProgramBindingKind::eStorageImage))
            {
                if (bind.fullWrite || (ver.versionNumber > 0u && ver.producerPassIndex == kInvalidAstIndex))
                {
                    cb.writable = true;
                }
            }

            if (contractBind != nullptr)
            {
                if (!BindingKindMatchesContract(bind.kind, cb.hasSampler, *contractBind, ExprValueType::eInvalid, 0u))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.kindSpan,
                                     "Binding '" + bind.glslName.value + "' kind disagrees with shader program contract",
                                     passPath, bind.glslName.value);
                }
                if ((bind.kind == ProgramBindingKind::eStorageBuffer || bind.kind == ProgramBindingKind::eStorageImage)
                    && !contractBind->readable && !contractBind->writable)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", bind.kindSpan,
                                     "Storage binding '" + bind.glslName.value + "' has neither read nor write access",
                                     passPath, bind.glslName.value);
                }
                if (bind.fullWrite && !contractBind->writable)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5031", bind.fullWriteSpan,
                                     "'full_write' cannot be used on read-only binding '" + bind.glslName.value + "'", passPath,
                                     bind.glslName.value);
                }
            }
            else if (bind.fullWrite && bind.kind != ProgramBindingKind::eStorageBuffer
                     && bind.kind != ProgramBindingKind::eStorageImage)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5031", bind.fullWriteSpan,
                                 "'full_write' is only valid on writable storage bindings", passPath, bind.glslName.value);
            }

            for (size_t a = 0u; a < boundAllocs.size(); ++a)
            {
                if (boundAllocs[a] == ver.allocIndex && (boundAllocWritable[a] || cb.writable))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5029", bind.resourceRef.span,
                                     "Incompatible alias: pass '" + astPass.name.name
                                         + "' binds the same allocation multiple times with a write",
                                     passPath, bind.glslName.value);
                    break;
                }
            }
            boundAllocs.push_back(ver.allocIndex);
            boundAllocWritable.push_back(cb.writable);

            if (cb.writable)
            {
                if (alloc.origin == ResourceOrigin::eHistoryPrev)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5065", bind.resourceRef.span,
                                     "Read-only history input '" + std::string(alloc.name.CStr())
                                         + "' cannot be bound to writable binding '" + bind.glslName.value + "'",
                                     passPath, bind.glslName.value);
                }
                else if (ver.versionNumber == 0u)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5021", bind.resourceRef.span,
                                     "Writable binding '" + bind.glslName.value
                                         + "' must target an explicit 'version', not base resource '"
                                         + bind.resourceRef.name.name + "'",
                                     passPath, bind.glslName.value);
                }
                else if (ver.producerPassIndex != kInvalidAstIndex)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5023", bind.resourceRef.span,
                                     "Resource version '" + bind.resourceRef.name.name
                                         + "' already has a producing pass; each version may be written only once",
                                     passPath, bind.glslName.value);
                }
                else
                {
                    const bool prevDefined = m_desc->versions[ver.prevVersionIndex].guaranteedDefined;
                    if (contractBind != nullptr && contractBind->readable && !prevDefined)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5025", bind.resourceRef.span,
                                         "Read-write binding '" + bind.glslName.value + "' reads undefined prior contents of '"
                                             + bind.resourceRef.name.name + "'",
                                         passPath, bind.glslName.value);
                    }
                    else if (!cb.fullWrite && !prevDefined)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5026", bind.resourceRef.span,
                                         "Writable binding '" + bind.glslName.value + "' on undefined resource '"
                                             + bind.resourceRef.name.name
                                             + "' without 'full_write' leaves contents partially undefined",
                                         passPath, bind.glslName.value);
                    }
                    ver.producerPassIndex = passIdx;
                    ver.guaranteedDefined = true;
                    if (alloc.origin == ResourceOrigin::eHostImport || alloc.origin == ResourceOrigin::eHistoryNext)
                    {
                        if (alloc.origin == ResourceOrigin::eHostImport)
                        {
                            m_writesImportedResource = true;
                        }
                        else
                        {
                            m_writesPersistentHistory = true;
                        }
                        if (astPass.allowCulling)
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5028", astPass.allowCullingSpan,
                                             "Pass '" + astPass.name.name + "' writes persistent/imported resource '"
                                                 + std::string(alloc.name.CStr()) + "' and cannot declare 'allow_culling'",
                                             passPath);
                        }
                    }
                }
            }
            else
            {
                if (alloc.origin == ResourceOrigin::eHistoryPrev && alloc.historyIndex < m_desc->histories.size())
                {
                    m_desc->histories[alloc.historyIndex].readsPrev = true;
                }
                if (!ver.guaranteedDefined)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5025", bind.resourceRef.span,
                                     "Undeclared/unwritten read of resource '" + bind.resourceRef.name.name + "' in binding '"
                                         + bind.glslName.value + "'",
                                     passPath, bind.glslName.value);
                }
            }
        }
    }

    void CompileComputeDispatch(const AstDispatchStmt& disp,
                                const ProgramContract* contract,
                                std::string_view       passPath,
                                bool                   staticElemCountKnown,
                                uint64_t               staticElemCount,
                                CompiledPass&          outPass)
    {
        ExprValueType tx       = ExprValueType::eInvalid;
        ExprValueType ty       = ExprValueType::eInvalid;
        ExprValueType tz       = ExprValueType::eInvalid;
        outPass.dispatchX      = CompileAstExpr(disp.groupX, passPath, tx);
        outPass.dispatchY      = CompileAstExpr(disp.groupY, passPath, ty);
        outPass.dispatchZ      = CompileAstExpr(disp.groupZ, passPath, tz);

        const bool dispTypesOk = (outPass.dispatchX != kInvalidAstIndex && outPass.dispatchY != kInvalidAstIndex
                                  && outPass.dispatchZ != kInvalidAstIndex && tx == ExprValueType::eUInt
                                  && ty == ExprValueType::eUInt && tz == ExprValueType::eUInt);
        if (!dispTypesOk)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", disp.span,
                             "Compute 'dispatch' arguments must be uint32 expressions", passPath);
        }

        outPass.hasWorkgroup = disp.hasWorkgroup;
        bool wgTypesOk       = true;
        if (disp.hasWorkgroup)
        {
            ExprValueType wxT  = ExprValueType::eInvalid;
            ExprValueType wyT  = ExprValueType::eInvalid;
            ExprValueType wzT  = ExprValueType::eInvalid;
            outPass.workgroupX = CompileAstExpr(disp.workgroupX, passPath, wxT);
            outPass.workgroupY = CompileAstExpr(disp.workgroupY, passPath, wyT);
            outPass.workgroupZ = CompileAstExpr(disp.workgroupZ, passPath, wzT);
            wgTypesOk = (outPass.workgroupX != kInvalidAstIndex && outPass.workgroupY != kInvalidAstIndex
                         && outPass.workgroupZ != kInvalidAstIndex && wxT == ExprValueType::eUInt && wyT == ExprValueType::eUInt
                         && wzT == ExprValueType::eUInt);
            if (!wgTypesOk)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", disp.span,
                                 "Compute 'workgroup' arguments must be uint32 expressions", passPath);
            }
        }

        if (dispTypesOk && wgTypesOk)
        {
            EvalValue  gx;
            EvalValue  gy;
            EvalValue  gz;
            bool       dx    = false;
            bool       dy    = false;
            bool       dz    = false;
            const bool gOk   = EvaluateStaticExpr(outPass.dispatchX, disp.span, passPath, gx, dx)
                            && EvaluateStaticExpr(outPass.dispatchY, disp.span, passPath, gy, dy)
                            && EvaluateStaticExpr(outPass.dispatchZ, disp.span, passPath, gz, dz);

            uint32_t wx      = (contract != nullptr) ? contract->workgroupSize[0] : 0u;
            uint32_t wy      = (contract != nullptr) ? contract->workgroupSize[1] : 0u;
            uint32_t wz      = (contract != nullptr) ? contract->workgroupSize[2] : 0u;
            bool     wgKnown = (wx > 0u && wy > 0u && wz > 0u);

            if (disp.hasWorkgroup)
            {
                EvalValue ewx;
                EvalValue ewy;
                EvalValue ewz;
                bool      dwx = false;
                bool      dwy = false;
                bool      dwz = false;
                if (EvaluateStaticExpr(outPass.workgroupX, disp.span, passPath, ewx, dwx)
                    && EvaluateStaticExpr(outPass.workgroupY, disp.span, passPath, ewy, dwy)
                    && EvaluateStaticExpr(outPass.workgroupZ, disp.span, passPath, ewz, dwz) && !dwx && !dwy && !dwz)
                {
                    if (ewx.uintVal == 0u || ewy.uintVal == 0u || ewz.uintVal == 0u || ewx.uintVal > UINT32_MAX
                        || ewy.uintVal > UINT32_MAX || ewz.uintVal > UINT32_MAX)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5035", disp.span,
                                         "Compute workgroup dimensions must be positive uint32 values", passPath);
                        wgKnown = false;
                    }
                    else
                    {
                        const uint32_t dwxU = static_cast<uint32_t>(ewx.uintVal);
                        const uint32_t dwyU = static_cast<uint32_t>(ewy.uintVal);
                        const uint32_t dwzU = static_cast<uint32_t>(ewz.uintVal);
                        if (contract != nullptr && contract->workgroupSize[0] != 0u
                            && (dwxU != contract->workgroupSize[0] || dwyU != contract->workgroupSize[1]
                                || dwzU != contract->workgroupSize[2]))
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5035", disp.span,
                                             "Declared workgroup(" + std::to_string(dwxU) + ", " + std::to_string(dwyU) + ", "
                                                 + std::to_string(dwzU) + ") does not match program '" + contract->name
                                                 + "' workgroup(" + std::to_string(contract->workgroupSize[0]) + ", "
                                                 + std::to_string(contract->workgroupSize[1]) + ", "
                                                 + std::to_string(contract->workgroupSize[2]) + ")",
                                             passPath);
                        }
                        wx      = dwxU;
                        wy      = dwyU;
                        wz      = dwzU;
                        wgKnown = true;
                    }
                }
            }

            if (gOk && contract != nullptr)
            {
                // Enforce dimensionality even when X or Y is dynamic (e.g. non-unit Y/Z on 1D or non-unit Z on 2D)!
                if (contract->dispatchDomain == DispatchDomain::e1D
                    && ((!dy && gy.uintVal != 1u) || (!dz && gz.uintVal != 1u) || (wgKnown && (wy != 1u || wz != 1u))))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5035", disp.span,
                                     "1D compute program '" + contract->name
                                         + "' requires dispatch(..., 1, 1) and workgroup(..., 1, 1)",
                                     passPath);
                }
                else if (contract->dispatchDomain == DispatchDomain::e2D
                         && ((!dz && gz.uintVal != 1u) || (wgKnown && wz != 1u)))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5035", disp.span,
                                     "2D compute program '" + contract->name
                                         + "' requires dispatch(..., ..., 1) and workgroup(..., ..., 1)",
                                     passPath);
                }

                if (contract->dispatchDomain != DispatchDomain::e1D)
                {
                    for (const CompiledComputeBind& cb : outPass.binds)
                    {
                        if (cb.kind != ProgramBindingKind::eStorageBuffer)
                        {
                            continue;
                        }
                        std::string covErr;
                        bool        isOverrun = false;
                        if (!ValidateLinearBufferBounds(1u, 1u, contract->dispatchDomain, contract->boundsChecked,
                                                        !contract->elementCountBinding.empty(), 0u, 0u, cb.elementByteSize,
                                                        cb.writable, cb.fullWrite, covErr, isOverrun))
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, isOverrun ? "ZRL5036" : "ZRL5037", disp.span, covErr,
                                             passPath, cb.glslName.CStr());
                        }
                    }
                }
            }

            if (gOk && !dx && !dy && !dz)
            {
                if (gx.uintVal == 0u || gy.uintVal == 0u || gz.uintVal == 0u || gx.uintVal > UINT32_MAX
                    || gy.uintVal > UINT32_MAX || gz.uintVal > UINT32_MAX)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5035", disp.span,
                                     "Compute dispatch group counts must be positive uint32 values", passPath);
                }
                else if (wgKnown)
                {
                    const DeviceLimits   limits = m_host.deviceLimits.has_value() ? *m_host.deviceLimits : DeviceLimits{};
                    const uint32_t       gxu    = static_cast<uint32_t>(gx.uintVal);
                    const uint32_t       gyu    = static_cast<uint32_t>(gy.uintVal);
                    const uint32_t       gzu    = static_cast<uint32_t>(gz.uintVal);
                    const DispatchDomain domain =
                        (contract != nullptr)
                            ? contract->dispatchDomain
                            : (wz > 1u ? DispatchDomain::e3D : (wy > 1u ? DispatchDomain::e2D : DispatchDomain::e1D));
                    const bool boundsChecked = (contract != nullptr) ? contract->boundsChecked : false;

                    std::string dimErr;
                    if (!ValidateDispatchDimensionsAndLimits(gxu, gyu, gzu, wx, wy, wz, domain, limits,
                                                             m_host.deviceLimits.has_value(), dimErr))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5035", disp.span, dimErr, passPath);
                    }
                    else
                    {
                        for (const CompiledComputeBind& cb : outPass.binds)
                        {
                            if (cb.versionIndex == kInvalidAstIndex)
                            {
                                continue;
                            }
                            const size_t allocIdx = m_desc->versions[cb.versionIndex].allocIndex;
                            std::string  covErr;
                            bool         isOverrun = false;
                            if (cb.kind == ProgramBindingKind::eStorageBuffer && m_staticBufKnown[allocIdx])
                            {
                                if (!ValidateLinearBufferBounds(gxu, wx, domain, boundsChecked, staticElemCountKnown,
                                                                staticElemCount, m_staticBufSize[allocIdx], cb.elementByteSize,
                                                                cb.writable, cb.fullWrite, covErr, isOverrun))
                                {
                                    m_sink.EmitError(DiagnosticPhase::eLower, isOverrun ? "ZRL5036" : "ZRL5037", disp.span,
                                                     covErr, passPath, cb.glslName.CStr());
                                }
                            }
                            else if (cb.kind == ProgramBindingKind::eStorageImage && m_staticTexKnown[allocIdx])
                            {
                                if (!ValidateStorageImageCoverage(gxu, gyu, wx, wy, domain, boundsChecked,
                                                                  m_staticTexW[allocIdx], m_staticTexH[allocIdx], cb.writable,
                                                                  cb.fullWrite, covErr, isOverrun))
                                {
                                    m_sink.EmitError(DiagnosticPhase::eLower, isOverrun ? "ZRL5036" : "ZRL5037", disp.span,
                                                     covErr, passPath, cb.glslName.CStr());
                                }
                            }
                        }
                    }
                }
            }
            else if (gOk && staticElemCountKnown && contract != nullptr && contract->boundsChecked
                     && contract->dispatchDomain == DispatchDomain::e1D)
            {
                for (const CompiledComputeBind& cb : outPass.binds)
                {
                    if (cb.versionIndex == kInvalidAstIndex || cb.kind != ProgramBindingKind::eStorageBuffer)
                    {
                        continue;
                    }
                    const size_t allocIdx = m_desc->versions[cb.versionIndex].allocIndex;
                    if (!m_staticBufKnown[allocIdx])
                    {
                        continue;
                    }
                    const uint64_t stride = (cb.elementByteSize > 0u) ? cb.elementByteSize : 4u;
                    if (staticElemCount == 0u)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5037", disp.span,
                                         "Guarded compute element count binding must be greater than zero", passPath,
                                         cb.glslName.CStr());
                    }
                    else if (staticElemCount > (std::numeric_limits<uint64_t>::max)() / stride
                             || staticElemCount * stride > m_staticBufSize[allocIdx])
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5036", disp.span,
                                         "Guarded compute element count (" + std::to_string(staticElemCount) + " * "
                                             + std::to_string(stride) + "B) exceeds bound buffer size "
                                             + std::to_string(m_staticBufSize[allocIdx]) + "B",
                                         passPath, cb.glslName.CStr());
                    }
                    else if (cb.writable && cb.fullWrite && staticElemCount * stride != m_staticBufSize[allocIdx])
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5037", disp.span,
                                         "Compute pass claims 'full_write' but guarded element count covers only "
                                             + std::to_string(staticElemCount * stride) + " of "
                                             + std::to_string(m_staticBufSize[allocIdx]) + " bytes",
                                         passPath, cb.glslName.CStr());
                    }
                }
            }
        }
    }

    void CompileTransferPass(const AstPassDecl& astPass, size_t passIdx, std::string_view passPath, CompiledPass& outPass)
    {
        if (astPass.hasProgram || !astPass.binds.empty() || !astPass.dispatches.empty() || !astPass.colorAttachments.empty()
            || !astPass.viewports.empty() || astPass.hasDrawFullscreen)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5007", astPass.span,
                             "Transfer pass '" + astPass.name.name + "' contains non-transfer pass statements", passPath);
        }
        if (astPass.copyBuffers.empty() && astPass.copyTextures.empty())
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5008", astPass.span,
                             "Transfer pass '" + astPass.name.name + "' must contain at least one copy operation", passPath);
        }

        for (const AstCopyBufferStmt& copy : astPass.copyBuffers)
        {
            const size_t srcVerIdx = ResolveResourceRefVersion(copy.src, passPath, {}, "copy_buffer source");
            const size_t dstVerIdx = ResolveResourceRefVersion(copy.dst, passPath, {}, "copy_buffer destination");
            if (srcVerIdx == kInvalidAstIndex || dstVerIdx == kInvalidAstIndex)
            {
                continue;
            }
            const CompiledVersion&  srcVer   = m_desc->versions[srcVerIdx];
            CompiledVersion&        dstVer   = m_desc->versions[dstVerIdx];
            const CompiledResource& srcAlloc = m_desc->resources[srcVer.allocIndex];
            const CompiledResource& dstAlloc = m_desc->resources[dstVer.allocIndex];

            if (srcAlloc.isTexture || dstAlloc.isTexture)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", copy.span,
                                 "copy_buffer requires buffer source and destination resources", passPath);
                continue;
            }
            if (srcVerIdx == dstVerIdx)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5029", copy.span,
                                 "copy_buffer cannot copy a resource version onto itself", passPath);
                continue;
            }
            if (!srcVer.guaranteedDefined)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5025", copy.src.span,
                                 "copy_buffer reads unwritten/undefined buffer '" + copy.src.name.name + "'", passPath);
            }
            if (dstVer.versionNumber == 0u)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5021", copy.dst.span,
                                 "copy_buffer destination must be an explicit 'version', not base buffer '" + copy.dst.name.name
                                     + "'",
                                 passPath);
                continue;
            }
            if (dstVer.producerPassIndex != kInvalidAstIndex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5023", copy.dst.span,
                                 "Buffer version '" + copy.dst.name.name + "' already has a producing pass", passPath);
                continue;
            }
            if (srcAlloc.origin == ResourceOrigin::eTransient
                && !srcAlloc.bufUsage.HasFlag(RHIBufferUsageFlagBits::eTransferSrcBuffer))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", copy.src.span,
                                 "Transient source buffer '" + std::string(srcAlloc.name.CStr())
                                     + "' lacks TransferSrcBuffer usage",
                                 passPath);
            }
            if (dstAlloc.origin == ResourceOrigin::eTransient
                && !dstAlloc.bufUsage.HasFlag(RHIBufferUsageFlagBits::eTransferDstBuffer))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", copy.dst.span,
                                 "Transient destination buffer '" + std::string(dstAlloc.name.CStr())
                                     + "' lacks TransferDstBuffer usage",
                                 passPath);
            }

            ExprValueType      tSrcOff = ExprValueType::eInvalid;
            ExprValueType      tDstOff = ExprValueType::eInvalid;
            ExprValueType      tSize   = ExprValueType::eInvalid;
            CompiledCopyBuffer cc;
            cc.srcVersion    = srcVerIdx;
            cc.dstVersion    = dstVerIdx;
            cc.srcOffsetExpr = CompileAstExpr(copy.srcOffset, passPath, tSrcOff);
            cc.dstOffsetExpr = CompileAstExpr(copy.dstOffset, passPath, tDstOff);
            cc.sizeExpr      = CompileAstExpr(copy.size, passPath, tSize);

            if (cc.srcOffsetExpr != kInvalidAstIndex && cc.dstOffsetExpr != kInvalidAstIndex && cc.sizeExpr != kInvalidAstIndex
                && tSrcOff == ExprValueType::eUInt && tDstOff == ExprValueType::eUInt && tSize == ExprValueType::eUInt)
            {
                EvalValue eSrcOff;
                EvalValue eDstOff;
                EvalValue eSize;
                bool      dSrcOff = false;
                bool      dDstOff = false;
                bool      dSize   = false;
                if (EvaluateStaticExpr(cc.srcOffsetExpr, copy.span, passPath, eSrcOff, dSrcOff)
                    && EvaluateStaticExpr(cc.dstOffsetExpr, copy.span, passPath, eDstOff, dDstOff)
                    && EvaluateStaticExpr(cc.sizeExpr, copy.span, passPath, eSize, dSize))
                {
                    if (!dSize && eSize.uintVal == 0u)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5039", copy.span,
                                         "copy_buffer size must be greater than zero", passPath);
                    }
                    if (!dSrcOff && !dSize && m_staticBufKnown[srcVer.allocIndex])
                    {
                        const uint64_t srcBytes = m_staticBufSize[srcVer.allocIndex];
                        if (eSrcOff.uintVal > srcBytes || eSize.uintVal > srcBytes - eSrcOff.uintVal)
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5039", copy.span,
                                             "copy_buffer source range exceeds source buffer size", passPath);
                        }
                    }
                    if (!dDstOff && !dSize && m_staticBufKnown[dstVer.allocIndex])
                    {
                        const uint64_t dstBytes = m_staticBufSize[dstVer.allocIndex];
                        if (eDstOff.uintVal > dstBytes || eSize.uintVal > dstBytes - eDstOff.uintVal)
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5039", copy.span,
                                             "copy_buffer destination range exceeds destination buffer size", passPath);
                        }
                        else if ((eDstOff.uintVal != 0u || eSize.uintVal != dstBytes)
                                 && !m_desc->versions[dstVer.prevVersionIndex].guaranteedDefined)
                        {
                            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5038", copy.span,
                                             "Partial copy_buffer into undefined destination buffer '" + copy.dst.name.name
                                                 + "' leaves bytes uninitialized",
                                             passPath);
                        }
                    }
                    else if (!dDstOff && eDstOff.uintVal != 0u && !m_desc->versions[dstVer.prevVersionIndex].guaranteedDefined)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5038", copy.span,
                                         "Partial copy_buffer with non-zero dst_offset into undefined destination '"
                                             + copy.dst.name.name + "' leaves leading bytes uninitialized",
                                         passPath);
                    }
                    if (!dSrcOff && !dDstOff && !dSize && srcVer.allocIndex == dstVer.allocIndex
                        && (eSrcOff.uintVal < eDstOff.uintVal + eSize.uintVal
                            && eDstOff.uintVal < eSrcOff.uintVal + eSize.uintVal))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5029", copy.span,
                                         "copy_buffer source and destination ranges overlap on the same buffer allocation",
                                         passPath);
                    }
                }
            }
            else
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", copy.span,
                                 "copy_buffer offset and size arguments must be uint32 expressions", passPath);
            }

            dstVer.producerPassIndex = passIdx;
            dstVer.guaranteedDefined = true;
            if (dstAlloc.origin == ResourceOrigin::eHostImport)
            {
                m_writesImportedResource = true;
                if (astPass.allowCulling)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5028", astPass.allowCullingSpan,
                                     "Transfer pass '" + astPass.name.name + "' writes imported buffer '"
                                         + std::string(dstAlloc.name.CStr()) + "' and cannot declare 'allow_culling'",
                                     passPath);
                }
            }
            outPass.copyBuffers.push_back(cc);
        }

        for (const AstCopyTextureStmt& copy : astPass.copyTextures)
        {
            const size_t srcVerIdx = ResolveResourceRefVersion(copy.src, passPath, {}, "copy_texture source");
            const size_t dstVerIdx = ResolveResourceRefVersion(copy.dst, passPath, {}, "copy_texture destination");
            if (srcVerIdx == kInvalidAstIndex || dstVerIdx == kInvalidAstIndex)
            {
                continue;
            }
            const CompiledVersion&  srcVer   = m_desc->versions[srcVerIdx];
            CompiledVersion&        dstVer   = m_desc->versions[dstVerIdx];
            const CompiledResource& srcAlloc = m_desc->resources[srcVer.allocIndex];
            const CompiledResource& dstAlloc = m_desc->resources[dstVer.allocIndex];

            if (!srcAlloc.isTexture || !dstAlloc.isTexture)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", copy.span,
                                 "copy_texture requires texture source and destination resources", passPath);
                continue;
            }
            if (dstAlloc.origin == ResourceOrigin::eHistoryPrev)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5065", copy.dst.span,
                                 "copy_texture cannot write to read-only history input '" + std::string(dstAlloc.name.CStr())
                                     + "'",
                                 passPath);
                continue;
            }
            if (srcVer.allocIndex == dstVer.allocIndex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5029", copy.span,
                                 "copy_texture cannot alias source and destination to the same texture allocation", passPath);
                continue;
            }
            if (!srcVer.guaranteedDefined)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5025", copy.src.span,
                                 "copy_texture reads unwritten/undefined texture '" + copy.src.name.name + "'", passPath);
            }
            if (dstVer.versionNumber == 0u)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5021", copy.dst.span,
                                 "copy_texture destination must be an explicit 'version', not base texture '"
                                     + copy.dst.name.name + "'",
                                 passPath);
                continue;
            }
            if (dstVer.producerPassIndex != kInvalidAstIndex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5023", copy.dst.span,
                                 "Texture version '" + copy.dst.name.name + "' already has a producing pass", passPath);
                continue;
            }
            if ((srcAlloc.origin == ResourceOrigin::eTransient || srcAlloc.origin == ResourceOrigin::eHistoryPrev
                 || srcAlloc.origin == ResourceOrigin::eHistoryNext)
                && !srcAlloc.texUsage.HasFlag(RHITextureUsageFlagBits::eTransferSrc))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", copy.src.span,
                                 "Source texture '" + std::string(srcAlloc.name.CStr()) + "' lacks TransferSrc usage",
                                 passPath);
            }
            if ((dstAlloc.origin == ResourceOrigin::eTransient || dstAlloc.origin == ResourceOrigin::eHistoryNext)
                && !dstAlloc.texUsage.HasFlag(RHITextureUsageFlagBits::eTransferDst))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", copy.dst.span,
                                 "Destination texture '" + std::string(dstAlloc.name.CStr()) + "' lacks TransferDst usage",
                                 passPath);
            }
            const DataFormat srcFmt = ResolveStaticTextureFormat(srcVer.allocIndex);
            const DataFormat dstFmt = ResolveStaticTextureFormat(dstVer.allocIndex);
            if (srcFmt != DataFormat::eUndefined && dstFmt != DataFormat::eUndefined && srcFmt != dstFmt)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5039", copy.span,
                                 "copy_texture source and destination have incompatible formats", passPath);
            }
            if (m_staticTexKnown[srcVer.allocIndex] && m_staticTexKnown[dstVer.allocIndex]
                && (m_staticTexW[srcVer.allocIndex] != m_staticTexW[dstVer.allocIndex]
                    || m_staticTexH[srcVer.allocIndex] != m_staticTexH[dstVer.allocIndex]))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5039", copy.span,
                                 "copy_texture source and destination have mismatched extents (partial texture copy rejected)",
                                 passPath);
            }

            if (srcAlloc.origin == ResourceOrigin::eHistoryPrev && srcAlloc.historyIndex < m_desc->histories.size())
            {
                m_desc->histories[srcAlloc.historyIndex].readsPrev = true;
            }
            dstVer.producerPassIndex = passIdx;
            dstVer.guaranteedDefined = true;
            if (dstAlloc.origin == ResourceOrigin::eHostImport || dstAlloc.origin == ResourceOrigin::eHistoryNext)
            {
                if (dstAlloc.origin == ResourceOrigin::eHostImport)
                {
                    m_writesImportedResource = true;
                }
                else
                {
                    m_writesPersistentHistory = true;
                }
                if (astPass.allowCulling)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5028", astPass.allowCullingSpan,
                                     "Transfer pass '" + astPass.name.name + "' writes persistent/imported texture '"
                                         + std::string(dstAlloc.name.CStr()) + "' and cannot declare 'allow_culling'",
                                     passPath);
                }
            }
            outPass.copyTextures.push_back(CompiledCopyTexture{srcVerIdx, dstVerIdx});
        }
    }

    void CompileRasterPass(const AstPassDecl&       astPass,
                           size_t                   passIdx,
                           std::string_view         passPath,
                           CompiledPass&            outPass,
                           HeapVector<std::string>& outPrograms,
                           HeapVector<std::string>& outDeferred)
    {
        if (!astPass.dispatches.empty() || !astPass.copyBuffers.empty() || !astPass.copyTextures.empty() || astPass.neverCull)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5007", astPass.span,
                             "Raster pass '" + astPass.name.name + "' contains non-raster pass statements", passPath);
        }

        if (!astPass.hasProgram || !astPass.program.valid || astPass.program.value.empty())
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5008", astPass.span,
                             "Raster pass '" + astPass.name.name + "' must declare a valid 'program'", passPath);
        }
        else
        {
            outPass.programName = NameID(astPass.program.value);
            AddUniqueString(outPrograms, astPass.program.value);
        }

        if (astPass.colorAttachments.empty())
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5050", astPass.span,
                             "Raster pass '" + astPass.name.name + "' must declare at least one 'color_attachment'", passPath);
        }

        if (astPass.viewports.size() != 1u)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5051", astPass.span,
                             "Raster pass '" + astPass.name.name + "' must declare exactly one 'viewport' statement", passPath);
        }

        if (!astPass.hasDrawFullscreen)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5052", astPass.span,
                             "Raster pass '" + astPass.name.name + "' must declare 'draw_fullscreen'", passPath);
        }

        const ProgramContract* contract = astPass.hasProgram ? m_host.FindProgram(astPass.program.value) : nullptr;
        if (contract != nullptr)
        {
            outPass.hasOfflineContract  = true;
            outPass.offlineContract     = *contract;
            constexpr int64_t kVertFrag = int64_t(RHIShaderStageFlagBits::eVertex) | int64_t(RHIShaderStageFlagBits::eFragment);
            const bool        exactGfxVf = (int64_t(contract->stages) == kVertFrag);
            if (!exactGfxVf)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", astPass.program.span,
                                 "Program '" + astPass.program.value
                                     + "' must contain exclusively vertex and fragment stages for fullscreen raster pass",
                                 passPath);
            }
            if (contract->hasVertexInputs)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", astPass.program.span,
                                 "Program '" + astPass.program.value
                                     + "' requires vertex input attributes and cannot be used with 'draw_fullscreen'",
                                 passPath);
            }
        }
        else if (astPass.hasProgram && (m_host.requireProgramContracts || !m_host.programs.empty()))
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5010", astPass.program.span,
                             "Unknown shader program '" + astPass.program.value + "' not registered in host contract",
                             passPath);
        }
        else if (astPass.hasProgram)
        {
            AddUniqueString(outDeferred,
                            "Shader program contract for '" + astPass.program.value + "' deferred to device reflection");
        }

        HeapVector<size_t> boundAllocs;
        HeapVector<bool>   boundAllocWritable;
        bool               unusedElemCountKnown = false;
        uint64_t           unusedElemCount      = 0u;
        CompilePassShaderBindings(astPass, contract, passIdx, passPath, true, outPass, boundAllocs, boundAllocWritable,
                                  unusedElemCountKnown, unusedElemCount, outDeferred);

        bool     staticVpKnown = false;
        uint64_t staticVpX     = 0u;
        uint64_t staticVpY     = 0u;
        uint64_t staticVpW     = 0u;
        uint64_t staticVpH     = 0u;
        if (astPass.viewports.size() == 1u)
        {
            const AstViewportStmt& vp = astPass.viewports[0];
            ExprValueType          tx = ExprValueType::eInvalid;
            ExprValueType          ty = ExprValueType::eInvalid;
            ExprValueType          tw = ExprValueType::eInvalid;
            ExprValueType          th = ExprValueType::eInvalid;
            outPass.viewportX         = CompileAstExpr(vp.x, passPath, tx);
            outPass.viewportY         = CompileAstExpr(vp.y, passPath, ty);
            outPass.viewportW         = CompileAstExpr(vp.w, passPath, tw);
            outPass.viewportH         = CompileAstExpr(vp.h, passPath, th);
            const bool vpTypesOk =
                (outPass.viewportX != kInvalidAstIndex && outPass.viewportY != kInvalidAstIndex
                 && outPass.viewportW != kInvalidAstIndex && outPass.viewportH != kInvalidAstIndex && tx == ExprValueType::eUInt
                 && ty == ExprValueType::eUInt && tw == ExprValueType::eUInt && th == ExprValueType::eUInt);
            if (!vpTypesOk)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5044", vp.span,
                                 "Raster 'viewport' arguments must be uint32 expressions", passPath);
            }
            else
            {
                outPass.hasViewport = true;
                EvalValue  vx;
                EvalValue  vy;
                EvalValue  vw;
                EvalValue  vh;
                bool       dx       = false;
                bool       dy       = false;
                bool       dw       = false;
                bool       dh       = false;
                const bool vpEvalOk = EvaluateStaticExpr(outPass.viewportX, vp.span, passPath, vx, dx)
                                   && EvaluateStaticExpr(outPass.viewportY, vp.span, passPath, vy, dy)
                                   && EvaluateStaticExpr(outPass.viewportW, vp.span, passPath, vw, dw)
                                   && EvaluateStaticExpr(outPass.viewportH, vp.span, passPath, vh, dh);
                if (vpEvalOk)
                {
                    constexpr uint64_t kMaxI32 = static_cast<uint64_t>((std::numeric_limits<int32_t>::max)());
                    if ((!dw && vw.uintVal == 0u) || (!dh && vh.uintVal == 0u))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5051", vp.span,
                                         "Raster 'viewport' width and height must be greater than zero", passPath);
                    }
                    else if ((!dx && vx.uintVal > kMaxI32) || (!dy && vy.uintVal > kMaxI32) || (!dw && vw.uintVal > kMaxI32)
                             || (!dh && vh.uintVal > kMaxI32))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5051", vp.span,
                                         "Raster 'viewport' coordinates exceed signed 32-bit RHI range", passPath);
                    }
                    else if (!dx && !dy && !dw && !dh)
                    {
                        staticVpKnown = true;
                        staticVpX     = vx.uintVal;
                        staticVpY     = vy.uintVal;
                        staticVpW     = vw.uintVal;
                        staticVpH     = vh.uintVal;
                    }
                }
            }
        }

        const uint32_t maxSlots = m_host.deviceLimits.has_value()
                                    ? ((m_host.deviceLimits->maxColorAttachments < MAX_NUM_COLOR_ATTACHMENTS)
                                           ? m_host.deviceLimits->maxColorAttachments
                                           : static_cast<uint32_t>(MAX_NUM_COLOR_ATTACHMENTS))
                                    : static_cast<uint32_t>(MAX_NUM_COLOR_ATTACHMENTS);

        if (astPass.colorAttachments.size() > maxSlots)
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5054", astPass.span,
                             "Raster pass '" + astPass.name.name + "' exceeds maximum color attachment count ("
                                 + std::to_string(maxSlots) + ")",
                             passPath);
        }

        HeapVector<uint32_t> seenSlots;
        bool                 haveFirstStaticExtent = false;
        uint32_t             firstStaticW          = 0u;
        uint32_t             firstStaticH          = 0u;

        for (const AstColorAttachStmt& att : astPass.colorAttachments)
        {
            if (att.slot >= maxSlots)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5054", att.slotSpan,
                                 "Color attachment slot " + std::to_string(att.slot)
                                     + " exceeds maximum supported color attachment slot (" + std::to_string(maxSlots) + ")",
                                 passPath, att.target.name.name);
            }
            bool dupSlot = false;
            for (const uint32_t prevSlot : seenSlots)
            {
                if (prevSlot == att.slot)
                {
                    dupSlot = true;
                    break;
                }
            }
            if (dupSlot)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5054", att.slotSpan,
                                 "Duplicate color_attachment slot " + std::to_string(att.slot) + " in raster pass '"
                                     + astPass.name.name + "'",
                                 passPath, att.target.name.name);
            }
            else
            {
                seenSlots.push_back(att.slot);
            }

            RHIRenderTargetLoadOp  loadOp  = RHIRenderTargetLoadOp::eClear;
            RHIRenderTargetStoreOp storeOp = RHIRenderTargetStoreOp::eStore;
            const bool             loadOk  = ParseRenderTargetLoadOp(att.loadOp.name, loadOp);
            const bool             storeOk = ParseRenderTargetStoreOp(att.storeOp.name, storeOp);
            if (!loadOk)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5053", att.loadOp.span,
                                 "Unknown color_attachment load operation '" + att.loadOp.name
                                     + "'; expected 'clear', 'load', or 'none'",
                                 passPath, att.target.name.name);
            }
            if (!storeOk)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5053", att.storeOp.span,
                                 "Unknown color_attachment store operation '" + att.storeOp.name
                                     + "'; expected 'store' or 'none'",
                                 passPath, att.target.name.name);
            }
            if (loadOk && att.fullWrite && loadOp == RHIRenderTargetLoadOp::eLoad)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5031", att.fullWriteSpan,
                                 "'full_write' cannot be combined with 'load: load' on color_attachment '"
                                     + att.target.name.name + "'",
                                 passPath, att.target.name.name);
            }

            const size_t verIdx = ResolveResourceRefVersion(att.target, passPath, att.target.name.name, "color_attachment");
            if (verIdx == kInvalidAstIndex)
            {
                continue;
            }

            CompiledVersion&        ver   = m_desc->versions[verIdx];
            const CompiledResource& alloc = m_desc->resources[ver.allocIndex];
            if (alloc.origin == ResourceOrigin::eHistoryPrev)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5065", att.target.span,
                                 "color_attachment cannot target read-only history input '" + std::string(alloc.name.CStr())
                                     + "'",
                                 passPath, att.target.name.name);
                continue;
            }
            if (!alloc.isTexture)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", att.target.span,
                                 "color_attachment target '" + att.target.name.name + "' must be a texture resource", passPath,
                                 att.target.name.name);
                continue;
            }
            if (ver.versionNumber == 0u)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5021", att.target.span,
                                 "color_attachment target must be an explicit 'version', not base texture '"
                                     + att.target.name.name + "'",
                                 passPath, att.target.name.name);
                continue;
            }
            if (ver.producerPassIndex != kInvalidAstIndex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5023", att.target.span,
                                 "Texture version '" + att.target.name.name + "' already has a producing pass", passPath,
                                 att.target.name.name);
                continue;
            }

            for (size_t a = 0u; a < boundAllocs.size(); ++a)
            {
                if (boundAllocs[a] == ver.allocIndex)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5029", att.target.span,
                                     "Incompatible alias: raster pass '" + astPass.name.name
                                         + "' accesses the same texture allocation as both attachment and binding/attachment",
                                     passPath, att.target.name.name);
                    break;
                }
            }
            boundAllocs.push_back(ver.allocIndex);
            boundAllocWritable.push_back(true);

            if ((alloc.origin == ResourceOrigin::eTransient || alloc.origin == ResourceOrigin::eHistoryNext)
                && !alloc.texUsage.HasFlag(RHITextureUsageFlagBits::eColorAttachment))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", att.target.span,
                                 "Texture '" + std::string(alloc.name.CStr()) + "' lacks ColorAttachment usage", passPath,
                                 att.target.name.name);
            }

            const DataFormat staticFmt = ResolveStaticTextureFormat(ver.allocIndex);
            if (staticFmt != DataFormat::eUndefined && !IsSupportedV1ColorFormat(staticFmt))
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5055", att.target.span,
                                 "color_attachment target '" + att.target.name.name
                                     + "' does not have a supported v1 color format",
                                 passPath, att.target.name.name);
            }

            if (contract != nullptr && contract->hasColorOutputInfo)
            {
                const ProgramColorOutputContract* fragOut = contract->FindColorOutput(att.slot);
                if (fragOut == nullptr)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5055", att.slotSpan,
                                     "color_attachment slot " + std::to_string(att.slot)
                                         + " has no matching fragment output in program '" + contract->name + "'",
                                     passPath, att.target.name.name);
                }
                else if (staticFmt != DataFormat::eUndefined && !FormatMatchesFragmentOutputType(staticFmt, fragOut->type))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5055", att.target.span,
                                     "color_attachment '" + att.target.name.name
                                         + "' format disagrees with fragment shader output type at location "
                                         + std::to_string(att.slot),
                                     passPath, att.target.name.name);
                }
            }

            bool staticFullCoverage  = false;
            bool staticCoverageKnown = false;
            if (m_staticTexKnown[ver.allocIndex])
            {
                const uint32_t attW = m_staticTexW[ver.allocIndex];
                const uint32_t attH = m_staticTexH[ver.allocIndex];
                if (!haveFirstStaticExtent)
                {
                    haveFirstStaticExtent = true;
                    firstStaticW          = attW;
                    firstStaticH          = attH;
                }
                else if (attW != firstStaticW || attH != firstStaticH)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5056", att.target.span,
                                     "All color attachments in raster pass '" + astPass.name.name
                                         + "' must have identical extents",
                                     passPath, att.target.name.name);
                }

                if (staticVpKnown)
                {
                    std::string vpErr;
                    if (!ValidateRasterViewportAgainstAttachment(staticVpX, staticVpY, staticVpW, staticVpH, attW, attH,
                                                                 staticFullCoverage, vpErr))
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5056", astPass.viewports[0].span, vpErr, passPath,
                                         att.target.name.name);
                    }
                    else
                    {
                        staticCoverageKnown = true;
                    }
                }
            }

            if (loadOk && storeOk)
            {
                const bool prevDefined = m_desc->versions[ver.prevVersionIndex].guaranteedDefined;
                if (att.fullWrite && (contract == nullptr || !contract->guaranteesFullRasterCoverage))
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5037", att.fullWriteSpan,
                                     "'full_write' on color_attachment '" + att.target.name.name
                                         + "' requires an explicit host ProgramContract guaranteeing full raster coverage "
                                           "(reflection cannot prove shader does not discard)",
                                     passPath, att.target.name.name);
                }

                if (loadOp == RHIRenderTargetLoadOp::eLoad && !prevDefined)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5025", att.loadOp.span,
                                     "Invalid 'load: load' on color_attachment '" + att.target.name.name
                                         + "' with undefined prior contents",
                                     passPath, att.target.name.name);
                }
                else if (loadOp == RHIRenderTargetLoadOp::eNone && storeOp == RHIRenderTargetStoreOp::eStore)
                {
                    if (!att.fullWrite)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5026", att.loadOp.span,
                                         "color_attachment '" + att.target.name.name
                                             + "' uses 'load: none' with 'store: store' without 'full_write' (discard load "
                                               "invalidates prior contents inside render area)",
                                         passPath, att.target.name.name);
                    }
                    else if (staticCoverageKnown && !staticFullCoverage)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5026", astPass.viewports[0].span,
                                         "Partial-viewport 'load: none' with 'store: store' on color_attachment '"
                                             + att.target.name.name + "' does not cover full attachment extent",
                                         passPath, att.target.name.name);
                    }
                }
                else if (loadOp == RHIRenderTargetLoadOp::eClear && staticCoverageKnown && !staticFullCoverage && !prevDefined)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5026", astPass.viewports[0].span,
                                     "Partial-viewport 'load: clear' on undefined color_attachment '" + att.target.name.name
                                         + "' leaves outer pixels undefined",
                                     passPath, att.target.name.name);
                }

                ver.producerPassIndex = passIdx;
                ver.guaranteedDefined = (storeOp == RHIRenderTargetStoreOp::eStore);

                if (alloc.origin == ResourceOrigin::eHostImport || alloc.origin == ResourceOrigin::eHistoryNext)
                {
                    if (alloc.origin == ResourceOrigin::eHostImport)
                    {
                        m_writesImportedResource = true;
                    }
                    else
                    {
                        m_writesPersistentHistory = true;
                    }
                    if (astPass.allowCulling)
                    {
                        m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5028", astPass.allowCullingSpan,
                                         "Raster pass '" + astPass.name.name + "' writes persistent/imported texture '"
                                             + std::string(alloc.name.CStr()) + "' and cannot declare 'allow_culling'",
                                         passPath);
                    }
                }

                CompiledColorAttachment compiledAtt;
                compiledAtt.slot         = att.slot;
                compiledAtt.versionIndex = verIdx;
                compiledAtt.loadOp       = loadOp;
                compiledAtt.storeOp      = storeOp;
                compiledAtt.fullWrite    = att.fullWrite;
                outPass.colorAttachments.push_back(compiledAtt);
            }
        }

        // Verify color attachment slots are contiguous 0..N-1 and sort ascending by slot.
        for (size_t expectedSlot = 0u; expectedSlot < outPass.colorAttachments.size(); ++expectedSlot)
        {
            bool foundSlot = false;
            for (const CompiledColorAttachment& att : outPass.colorAttachments)
            {
                if (att.slot == static_cast<uint32_t>(expectedSlot))
                {
                    foundSlot = true;
                    break;
                }
            }
            if (!foundSlot)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5054", astPass.span,
                                 "Raster pass '" + astPass.name.name
                                     + "' color_attachment slots must be contiguous starting at slot 0 (missing slot "
                                     + std::to_string(expectedSlot) + ")",
                                 passPath);
            }
        }

        for (size_t i = 0u; i < outPass.colorAttachments.size(); ++i)
        {
            for (size_t j = i + 1u; j < outPass.colorAttachments.size(); ++j)
            {
                if (outPass.colorAttachments[j].slot < outPass.colorAttachments[i].slot)
                {
                    std::swap(outPass.colorAttachments[i], outPass.colorAttachments[j]);
                }
            }
        }

        // Verify every fragment shader output location has a bound color attachment.
        if (contract != nullptr && contract->hasColorOutputInfo)
        {
            for (const ProgramColorOutputContract& fragOut : contract->colorOutputs)
            {
                bool bound = false;
                for (const CompiledColorAttachment& att : outPass.colorAttachments)
                {
                    if (att.slot == fragOut.location)
                    {
                        bound = true;
                        break;
                    }
                }
                if (!bound)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5055", astPass.span,
                                     "Fragment shader '" + contract->name + "' output location "
                                         + std::to_string(fragOut.location) + " has no bound color_attachment",
                                     passPath);
                }
            }
        }
    }

    void CompileOutputsAndFinalChecks(CompiledAuthoredFeature& outCompiled)
    {
        if (m_feat.allowCulling && (m_writesImportedResource || m_writesPersistentHistory || !m_desc->histories.empty()))
        {
            m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5028", m_feat.allowCullingSpan,
                             "Feature '" + m_feat.name.name
                                 + "' writes imported host or persistent history resources and cannot declare feature-level "
                                   "'allow_culling'",
                             m_feat.name.name);
        }

        for (size_t hIdx = 0u; hIdx < m_desc->histories.size(); ++hIdx)
        {
            CompiledHistoryResource& hist = m_desc->histories[hIdx];
            const SourceSpan         histSpan =
                (hIdx < m_feat.historyResources.size()) ? m_feat.historyResources[hIdx].span : m_feat.name.span;
            size_t curVer = hist.nextBaseVersionIndex;
            while (curVer != kInvalidAstIndex && m_desc->versions[curVer].nextVersionIndex != kInvalidAstIndex)
            {
                curVer = m_desc->versions[curVer].nextVersionIndex;
            }
            if (curVer == kInvalidAstIndex || m_desc->versions[curVer].versionNumber == 0u
                || m_desc->versions[curVer].producerPassIndex == kInvalidAstIndex
                || !m_desc->versions[curVer].guaranteedDefined)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5064", histSpan,
                                 "History resource '" + std::string(hist.name.CStr())
                                     + "' must write a defined explicit version of '" + std::string(hist.name.CStr())
                                     + ".next'",
                                 m_feat.name.name, hist.name.CStr());
            }
            else
            {
                hist.finalNextVersionIndex = curVer;
            }

            if (hist.readsPrev && !hist.usesValidityExpr)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5063", histSpan,
                                 "Feature reads history '" + std::string(hist.name.CStr())
                                     + ".prev' without an explicit invalid-history path referencing '"
                                     + std::string(hist.name.CStr()) + ".valid' or '" + std::string(hist.name.CStr())
                                     + ".invalid'",
                                 m_feat.name.name, hist.name.CStr());
            }
        }

        for (const AstVersionDecl& verDecl : m_feat.versions)
        {
            const size_t verIdx = FindVersionByName(verDecl.name.name);
            if (verIdx != kInvalidAstIndex && m_desc->versions[verIdx].producerPassIndex == kInvalidAstIndex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5022", verDecl.span,
                                 "Explicit resource version '" + verDecl.name.name + "' has no producing pass",
                                 m_feat.name.name, verDecl.name.name);
            }
        }

        for (const AstPassOutput& outBind : m_feat.passOutputs)
        {
            const size_t portIdx = FindOutputPortIndex(outBind.outputName.name);
            if (portIdx == kInvalidAstIndex)
            {
                continue;
            }
            const size_t verIdx = ResolveResourceRefVersion(outBind.resourceRef, m_feat.name.name, outBind.outputName.name,
                                                            "Output '" + outBind.outputName.name + "'");
            if (verIdx == kInvalidAstIndex)
            {
                continue;
            }

            const rc::RenderPort&   port      = outCompiled.featureType.outputs[portIdx];
            const CompiledVersion&  ver       = m_desc->versions[verIdx];
            const CompiledResource& alloc     = m_desc->resources[ver.allocIndex];
            const bool              portIsTex = (port.type == std::type_index(typeid(rc::RDGTexture)));

            if (alloc.origin == ResourceOrigin::eHistoryPrev)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5065", outBind.resourceRef.span,
                                 "Output '" + outBind.outputName.name + "' cannot directly publish read-only history input '"
                                     + std::string(alloc.name.CStr()) + "'",
                                 m_feat.name.name, outBind.outputName.name);
                continue;
            }
            if (alloc.isTexture != portIsTex)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", outBind.resourceRef.span,
                                 "Output '" + outBind.outputName.name + "' expects a " + (portIsTex ? "texture" : "buffer")
                                     + ", but '" + outBind.resourceRef.name.name + "' is a "
                                     + (alloc.isTexture ? "texture" : "buffer"),
                                 m_feat.name.name, outBind.outputName.name);
                continue;
            }
            if (!ver.guaranteedDefined)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5025", outBind.resourceRef.span,
                                 "Output '" + outBind.outputName.name + "' publishes unwritten/undefined resource '"
                                     + outBind.resourceRef.name.name + "'",
                                 m_feat.name.name, outBind.outputName.name);
            }
            if (ver.nextVersionIndex != kInvalidAstIndex)
            {
                const CompiledVersion& newer = m_desc->versions[ver.nextVersionIndex];
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5024", outBind.resourceRef.span,
                                 "Output '" + outBind.outputName.name + "' binds stale resource version '"
                                     + outBind.resourceRef.name.name + "'; newer version '" + std::string(newer.name.CStr())
                                     + "' exists",
                                 m_feat.name.name, outBind.outputName.name);
            }
            if ((alloc.origin == ResourceOrigin::eHostImport || alloc.origin == ResourceOrigin::eHistoryNext)
                && ver.versionNumber == 0u)
            {
                m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5024", outBind.resourceRef.span,
                                 "Output '" + outBind.outputName.name + "' binds unwritten imported/history base resource '"
                                     + outBind.resourceRef.name.name + "' without an explicit write version",
                                 m_feat.name.name, outBind.outputName.name);
            }

            if (portIsTex && port.format != DataFormat::eUndefined)
            {
                const DataFormat staticOutFmt = ResolveStaticTextureFormat(ver.allocIndex);
                if (staticOutFmt != DataFormat::eUndefined && staticOutFmt != port.format)
                {
                    m_sink.EmitError(DiagnosticPhase::eLower, "ZRL5034", outBind.resourceRef.span,
                                     "Output '" + outBind.outputName.name
                                         + "' resource format disagrees with declared output "
                                           "port texture format",
                                     m_feat.name.name, outBind.outputName.name);
                }
            }

            CompiledOutputBinding compiledOut;
            compiledOut.portName       = port.name;
            compiledOut.isTexture      = portIsTex;
            compiledOut.expectedFormat = port.format;
            compiledOut.versionIndex   = verIdx;
            m_desc->outputs.push_back(compiledOut);

            AuthoredOutputProvenance prov;
            prov.portName     = outBind.outputName.name;
            prov.resourceName = alloc.name.CStr();
            if (alloc.origin == ResourceOrigin::eHostImport || alloc.origin == ResourceOrigin::eHistoryNext)
            {
                prov.kind = OutputProvenanceKind::eImported;
            }
            else if (alloc.origin == ResourceOrigin::eTransient)
            {
                prov.kind = OutputProvenanceKind::eTransient;
            }
            else
            {
                prov.kind           = OutputProvenanceKind::eInputPin;
                prov.inputPortIndex = alloc.inputSlot;
            }
            outCompiled.outputProvenance.push_back(std::move(prov));
        }
    }

    const AstFeatureDecl&                                   m_feat;
    std::string                                             m_registeredName;
    const rc::RenderFeatureRegistry&                        m_hostRegistry;
    const HostContract&                                     m_host;
    DiagnosticSink&                                         m_sink;
    std::shared_ptr<AuthoredFeatureDesc>                    m_desc;
    HeapVector<std::variant<bool, uint32_t, float, NameID>> m_defaultSettings;
    HeapVector<bool>                                        m_staticBufKnown;
    HeapVector<uint64_t>                                    m_staticBufSize;
    HeapVector<bool>                                        m_staticTexKnown;
    HeapVector<uint32_t>                                    m_staticTexW;
    HeapVector<uint32_t>                                    m_staticTexH;
    bool                                                    m_writesImportedResource{false};
    bool                                                    m_writesPersistentHistory{false};
};
} // namespace

bool CompileAuthoredFeature(const AstFeatureDecl&            feature,
                            std::string_view                 registeredName,
                            const rc::RenderFeatureRegistry& hostRegistry,
                            const HostContract&              hostContract,
                            DiagnosticSink&                  sink,
                            CompiledAuthoredFeature&         outCompiled)
{
    AuthoredCompilerState compiler(feature, registeredName, hostRegistry, hostContract, sink);
    return compiler.Compile(outCompiled);
}
} // namespace zen::zrl::detail
