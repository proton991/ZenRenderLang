#include "StockExternalAuthoredFixture.h"
#include "ZenRenderLang/Compiler.h"
#include <ZenRender/Features/DeferredLightingRenderer.h>
#include <ZenRender/Features/GI/VoxelGIRenderer.h>
#include <ZenRender/Features/SkyboxRenderer.h>
#include <ZenRender/RDG/RDGDebugSnapshot.h>
#include <ZenRender/Renderer/RendererServer.h>
#include <ZenRender/Renderer/ScenePipeline.h>
#include <ZenRender/Renderer/ShaderPrograms.h>
#include <ZenRender/Runtime/RenderDevice.h>
#include <ZenRender/Scene/SceneResources.h>
#include <ZenRHI/RHICommandListExecutor.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace
{
using namespace zen;
using namespace zen::rc;

constexpr uint32_t kSide   = 128u;
constexpr uint32_t kPixels = kSide * kSide;
constexpr uint64_t kView   = 1u;

bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
}

uint64_t HashFnv1a64(std::string_view data)
{
    uint64_t hash = 14695981039346656037ULL;
    for (const char ch : data)
    {
        hash ^= static_cast<uint8_t>(ch);
        hash *= 1099511628211ULL;
    }
    return hash;
}

const char* AsyncStatusName(AsyncComputeStatus status)
{
    const char* name = "unknown";
    switch (status)
    {
        case AsyncComputeStatus::eAvailable: name = "available"; break;
        case AsyncComputeStatus::eDisabled: name = "disabled"; break;
        case AsyncComputeStatus::eComputeUnavailable: name = "compute_unavailable"; break;
        case AsyncComputeStatus::eSharedGraphicsQueue: name = "shared_graphics_queue"; break;
        case AsyncComputeStatus::eDependenciesUnavailable: name = "dependencies_unavailable"; break;
    }
    return name;
}

const char* ValidationModeName(RHIValidationMode mode)
{
    const char* name = "off";
    switch (mode)
    {
        case RHIValidationMode::eOff: name = "off"; break;
        case RHIValidationMode::eRequested: name = "requested"; break;
        case RHIValidationMode::eRequired: name = "required"; break;
    }
    return name;
}

bool ReadTextFile(const std::string& path, std::string& outText)
{
    bool          ok = false;
    std::ifstream in(path, std::ios::binary);
    outText.clear();
    if (in.is_open())
    {
        std::ostringstream oss;
        oss << in.rdbuf();
        outText = oss.str();
        ok      = true;
    }
    return ok;
}

// Self-contained offscreen triangle scene matching ZenRender/Example/TriangleScene.h via public APIs only.
class StockTriangleScene final : public SceneResources
{
public:
    explicit StockTriangleScene(RenderDevice& device) : m_device(device) {}
    StockTriangleScene(const StockTriangleScene&)            = delete;
    StockTriangleScene& operator=(const StockTriangleScene&) = delete;

    ~StockTriangleScene() override
    {
        m_device.DestroyTexture(m_environment.pSkybox);
        m_device.DestroyTexture(m_environment.pLutBRDF);
        for (RHIBuffer* buffer : {m_vertexBuffer, m_indexBuffer, m_uvBuffer, m_nodeBuffer, m_materialBuffer, m_triangleBuffer})
        {
            m_device.DestroyBuffer(buffer);
        }
    }

    bool Init(SkyboxRenderer& skybox)
    {
        const Vec3 eye(0.0f, 0.0f, 2.0f);
        m_camera.view            = glm::lookAt(eye, Vec3(0.0f), Vec3(0.0f, 1.0f, 0.0f));
        m_camera.proj            = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 10.0f);
        m_camera.proj[1][1]     *= -1.0f;
        m_camera.projViewMatrix  = m_camera.proj * m_camera.view;

        SceneLight sun;
        sun.type         = SceneLightType::eDirectional;
        sun.direction    = Vec3(-0.25f, -0.5f, -1.0f);
        sun.intensity    = 2.0f;
        const LightId id = m_lights.Add(sun);
        m_lights.WriteUniforms(m_uniforms);
        m_uniforms.viewPos     = Vec4(eye, 1.0f);
        m_uniforms.lightInfo.w = 1.0f;
        return id != 0u && UploadTriangle() && CreateEnvironment(skybox);
    }

    uint32_t GetInstanceCount() const override
    {
        return 1u;
    }
    uint32_t GetRenderableIndex(uint32_t) const override
    {
        return 0u;
    }
    const sg::NodeData& GetInstanceData(uint32_t) const override
    {
        return m_node;
    }
    const Mat4& GetInstanceTransform(uint32_t) const override
    {
        return m_node.modelMatrix;
    }
    float GetInstanceOrientation(uint32_t) const override
    {
        return m_node.surfaceScale.w;
    }
    const void* GetMeshIdentity(uint32_t) const override
    {
        return m_vertices.data();
    }
    uint32_t GetPrimitiveCount(uint32_t) const override
    {
        return 1u;
    }
    ScenePrimitive GetPrimitive(uint32_t, uint32_t) const override
    {
        return {sg::MeshTopology::Triangles, 0u, 3u, 0u, &m_materials[0], true, GetAABB().GetCenter()};
    }
    const sg::AABB& GetAABB() const override
    {
        return m_casters[0].bounds;
    }
    sg::AABB GetSubMeshWorldBounds(uint32_t, uint32_t) const override
    {
        return GetAABB();
    }
    const sg::AABB& GetVoxelSceneBounds() const override
    {
        return m_volume;
    }
    uint32_t GetInstanceMask(uint32_t) const override
    {
        return GI_STATIC;
    }
    const HeapVector<ShadowCaster>& GetShadowCasters() const override
    {
        return m_casters;
    }
    const HeapVector<InstanceTriangleRange>& GetInstanceTriangleRanges() const override
    {
        return m_ranges;
    }
    const HeapVector<uint32_t>& GetMaterialTriangleCounts() const override
    {
        return m_materialCounts;
    }
    const HeapVector<asset::Vertex>& GetVertices() const override
    {
        return m_vertices;
    }
    const HeapVector<uint32_t>& GetIndices() const override
    {
        return m_indices;
    }
    const HeapVector<sg::MaterialData>& GetMaterialsData() const override
    {
        return m_materials;
    }
    uint32_t GetUVSetCount() const override
    {
        return 2u;
    }
    Vec2 GetVertexUV(uint32_t, uint32_t) const override
    {
        return Vec2(0.0f);
    }
    const HeapVector<RHITextureView*>& GetSceneTextureViews() const override
    {
        return m_views;
    }
    const HeapVector<RHISampler*>& GetSceneSamplers() const override
    {
        return m_samplers;
    }
    bool GetTextureContentHash(uint32_t, uint64_t&) override
    {
        return false;
    }
    RayTransmissionMode GetRayTransmissionMode() const override
    {
        return RayTransmissionMode::Binary;
    }
    bool IsGIEnclosureDisabled(uint32_t, uint32_t) const override
    {
        return false;
    }
    bool IsRestingDecal(uint32_t, uint32_t) const override
    {
        return false;
    }
    bool IsLightFixture(uint32_t, uint32_t) const override
    {
        return false;
    }
    uint32_t GetRayMeshVariant(uint32_t) const override
    {
        return UINT32_MAX;
    }
    uint64_t GetIdentity() const override
    {
        return 1u;
    }
    uint64_t GetGeometryRevision(uint32_t) const override
    {
        return 1u;
    }
    uint64_t GetSurfaceRevision(uint32_t) const override
    {
        return 1u;
    }
    uint64_t GetEnvironmentTextureRevision() const override
    {
        return 1u;
    }
    uint64_t GetEnvironmentRevision() const override
    {
        return 1u;
    }
    uint64_t GetLightingRevision() const override
    {
        return m_lights.GetRevision();
    }
    bool HasUncommittedVertices() const override
    {
        return false;
    }
    bool HasUncommittedMaterials() const override
    {
        return false;
    }
    uint64_t GetVertexGeneration() const override
    {
        return 1u;
    }
    bool HasVertexGeneration(const RHIBuffer* buffer, uint64_t generation) const override
    {
        return buffer == m_vertexBuffer && generation == GetVertexGeneration();
    }
    RHIBuffer* GetVertexBuffer() const override
    {
        return m_vertexBuffer;
    }
    RHIBuffer* GetIndexBuffer() const override
    {
        return m_indexBuffer;
    }
    RHIBuffer* GetUVBuffer() const override
    {
        return m_uvBuffer;
    }
    RHIBuffer* GetVoxelTriangleBuffer() const override
    {
        return m_triangleBuffer;
    }
    uint32_t GetVoxelTriangleCount() const override
    {
        return m_ranges[0].triangleCount;
    }
    RHIBuffer* GetNodesDataSSBO() const override
    {
        return m_nodeBuffer;
    }
    RHIBuffer* GetMaterialsDataSSBO() const override
    {
        return m_materialBuffer;
    }
    const EnvTexture& GetEnvTexture() const override
    {
        return m_environment;
    }
    const CameraLightSettings& GetCameraLight() const override
    {
        return m_cameraLight;
    }
    const SceneLights& GetLights() const override
    {
        return m_lights;
    }
    const uint8_t* GetCameraUniformData() const override
    {
        return Bytes(&m_camera);
    }
    const uint8_t* GetSceneUniformData() const override
    {
        return Bytes(&m_uniforms);
    }
    const uint8_t* GetIndirectSceneUniformData() const override
    {
        return GetSceneUniformData();
    }

private:
    static const uint8_t* Bytes(const void* data)
    {
        return static_cast<const uint8_t*>(data);
    }

    bool UploadTriangle()
    {
        const Vec3 a(-0.75f, -0.75f, 0.0f);
        const Vec3 b(0.75f, -0.75f, 0.0f);
        const Vec3 c(0.0f, 0.75f, 0.0f);
        for (const Vec3 point : {a, b, c})
        {
            asset::Vertex vertex{};
            vertex.pos     = Vec4(point, 1.0f);
            vertex.normal  = Vec4(0.0f, 0.0f, 1.0f, 0.0f);
            vertex.tangent = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
            vertex.color   = Vec4(1.0f);
            m_vertices.push_back(vertex);
        }
        m_materials[0].baseColorFactor = Vec4(0.9f, 0.08f, 0.02f, 1.0f);
        m_materials[0].roughnessFactor = 0.25f;

        m_casters.push_back({sg::AABB(a, glm::max(b, c))});
        const float d    = GetAABB().GetScale();
        const float area = 0.5f * glm::length(glm::cross(b - a, c - a));
        m_ranges.push_back({0u, 1u, GI_STATIC, Vec4(d, d * d, d * d * d, area)});
        const glm::uvec4 triangle(0u, 0u, 0u, GI_STATIC);
        const Vec2       uv[1 + 3 * 2]{Vec2(2.0f, 0.0f)};
        m_vertexBuffer   = m_device.CreateVertexBuffer(3u * sizeof(asset::Vertex), Bytes(m_vertices.data()));
        m_indexBuffer    = m_device.CreateIndexBuffer(3u * sizeof(uint32_t), Bytes(m_indices.data()));
        m_uvBuffer       = m_device.CreateStorageBuffer(sizeof(uv), Bytes(uv), "UV");
        m_nodeBuffer     = m_device.CreateStorageBuffer(sizeof(m_node), Bytes(&m_node), "Nodes");
        m_materialBuffer = m_device.CreateStorageBuffer(sizeof(sg::MaterialData), Bytes(m_materials.data()), "Materials");
        m_triangleBuffer = m_device.CreateStorageBuffer(sizeof(triangle), Bytes(&triangle), "Triangle");
        return m_vertexBuffer != nullptr && m_indexBuffer != nullptr && m_uvBuffer != nullptr && m_nodeBuffer != nullptr
            && m_materialBuffer != nullptr && m_triangleBuffer != nullptr;
    }

    bool CreateEnvironment(SkyboxRenderer& skybox)
    {
        TextureFormat format;
        format.dimension = TextureDimension::eCube;
        format.format    = DataFormat::eR32G32B32A32SFloat;
        format.width = format.height = format.depth = 1u;
        format.arrayLayers                          = 6u;
        m_environment.authoredCubemaps              = true;
        m_environment.pSkybox                       = m_device.CreateTextureSampled(format, {.copyUsage = true}, "UniformSky");
        m_environment.pPrefiltered = m_environment.pIrradiance = m_environment.pSkybox;
        m_environment.pPrefilteredSampler                      = m_environment.pIrradianceSampler =
            m_device.CreateSampler(RHISamplerCreateInfo::CreateLinearRepeat());

        RenderGraph graph(m_device.GetRDGContext(), "PrepareSky");
        bool        ready = m_environment.pSkybox != nullptr && m_environment.pPrefilteredSampler != nullptr && graph.Begin();
        if (ready)
        {
            graph.AddTransferPass("ClearSky").ClearTexture(m_environment.pSkybox, Color(0.08f, 0.16f, 0.25f, 1.0f));
            ready = graph.End() && m_device.ExecuteRenderGraph(graph);
        }
        if (ready)
        {
            skybox.PreprocessEnvTexture(&m_environment);
        }
        return ready && m_environment.IsComplete();
    }

    RenderDevice&                     m_device;
    sg::CameraUniformData             m_camera;
    SceneUniformData                  m_uniforms;
    SceneLights                       m_lights;
    CameraLightSettings               m_cameraLight;
    EnvTexture                        m_environment;
    sg::NodeData                      m_node;
    sg::AABB                          m_volume{Vec3(-1.0f), Vec3(1.0f)};
    HeapVector<asset::Vertex>         m_vertices;
    HeapVector<uint32_t>              m_indices{0u, 1u, 2u};
    HeapVector<sg::MaterialData>      m_materials{sg::MaterialData{}};
    HeapVector<uint32_t>              m_materialCounts{1u};
    HeapVector<ShadowCaster>          m_casters;
    HeapVector<InstanceTriangleRange> m_ranges;
    HeapVector<RHITextureView*>       m_views;
    HeapVector<RHISampler*>           m_samplers;
    RHIBuffer*                        m_vertexBuffer{nullptr};
    RHIBuffer*                        m_indexBuffer{nullptr};
    RHIBuffer*                        m_uvBuffer{nullptr};
    RHIBuffer*                        m_nodeBuffer{nullptr};
    RHIBuffer*                        m_materialBuffer{nullptr};
    RHIBuffer*                        m_triangleBuffer{nullptr};
};

// Post-frame test-only readback of the 128x128 RGBA8 SDR color target.
bool ReadbackColorTarget128(RenderDevice& device, RHITexture* colorTex, HeapVector<uint8_t>& outRgba)
{
    bool ok = false;
    outRgba.clear();
    outRgba.resize(static_cast<size_t>(kPixels) * 4u);

    RHIBufferCreateInfo stagingDesc{};
    stagingDesc.allocateType = RHIBufferAllocateType::eCPURead;
    stagingDesc.size         = static_cast<uint64_t>(kPixels) * 4u;
    stagingDesc.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);
    const RHIResourcePtr<RHIBuffer> staging = RHIResourcePtr<RHIBuffer>::Adopt(device.CreateBuffer(stagingDesc));

    if (colorTex != nullptr && staging)
    {
        RHICommandListExecutor& executor = device.GetRHI();
        IRHICommandContext*     cmdCtx   = executor.GetCommandContext(RHICommandContextType::eGraphics);
        RHICommandListPtr       list(RHICommandList::Create(cmdCtx));
        if (list)
        {
            RHITextureTransition toSrc{};
            toSrc.pTexture         = colorTex;
            toSrc.oldUsage         = RHITextureUsage::eColorAttachment;
            toSrc.newUsage         = RHITextureUsage::eTransferSrc;
            toSrc.oldAccessMode    = RHIAccessMode::eReadWrite;
            toSrc.newAccessMode    = RHIAccessMode::eRead;
            toSrc.subResourceRange = RHITextureSubresourceRange::Color();
            list->AddTransitions(RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eColorAttachmentOutput),
                                 RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTransfer), {}, {},
                                 std::span<RHITextureTransition>(&toSrc, 1u));

            RHIBufferTextureCopyRegion region{};
            region.bufferOffset = 0u;
            region.textureSubresources.aspect.SetFlag(RHITextureAspectFlagBits::eColor);
            region.textureOffset = {0, 0, 0};
            region.textureSize   = {static_cast<int32_t>(kSide), static_cast<int32_t>(kSide), 1};
            list->CopyTextureToBuffer(colorTex, staging.Get(), std::span<RHIBufferTextureCopyRegion>(&region, 1u));

            const RHICommandContextType queue = RHICommandContextType::eGraphics;
            RHISubmissionStatePtr       state =
                MakeRefCountPtr<RHISubmissionState>(std::span<const RHICommandContextType>(&queue, 1u));
            RHISubmissionGroup group{};
            group.commands              = list.get();
            const RHIBatchResult batch  = executor.SubmitGroups(std::span<const RHISubmissionGroup>(&group, 1u), state);
            const uint64_t       serial = batch.requiredSerials.Get(RHICommandContextType::eGraphics);
            if (batch.submission == RHISubmissionResult::eSuccess
                && static_cast<bool>(executor.WaitForCompletion(RHICommandContextType::eGraphics, serial)))
            {
                const uint8_t* mapped = staging->Map();
                if (mapped != nullptr)
                {
                    std::memcpy(outRgba.data(), mapped, outRgba.size());
                    staging->Unmap();
                    ok = true;
                }
            }
            device.InvalidateExternalTextureState(colorTex);
        }
    }
    return ok;
}

struct CapturedRun
{
    RDGDebugSnapshot    snapshot;
    HeapVector<float>   packedCapture; // 5 * kPixels floats: lum[kPixels], age[kPixels], rgb[3*kPixels]
    HeapVector<uint8_t> sdrRgba;       // 4 * kPixels bytes
    uint32_t            framesDispatched{0u};
    uint32_t            settledFrames{0u};
    bool                hardwareRT{false};
    RenderAlgorithm     effectiveAlgorithm{RenderAlgorithm::ePBR};
    uint32_t            livePasses{0u};
    uint32_t            submissionGroups{0u};
};

std::string NormalizeFeatureNameForCompare(std::string_view name, bool stripGiPrefix, uint32_t& outGiPrefixedHits)
{
    std::string out(name);
    if (stripGiPrefix
        && (name == "GI/ScreenProbe" || name == "GI/GlossyReflections" || name == "GI/ScreenProbeGather"
            || name == "GI/PixelGather"))
    {
        out.assign(name.substr(3u));
        ++outGiPrefixedHits;
    }
    return out;
}

bool VerifyExpectedStockPasses(const RDGDebugSnapshot& snap, bool isGI, bool hardwareRT, bool expectGiPrefix)
{
    bool valid = snap.accepted;
    if (isGI)
    {
        struct ExpectedPass
        {
            const char* feature;
            const char* pass;
        };
        const ExpectedPass expected[]{
            {"GBuffer", "OffScreen"},
            {"WorldRadianceCache", "WorldCacheResolve"},
            {expectGiPrefix ? "GI/ScreenProbe" : "ScreenProbe", hardwareRT ? "ScreenProbeTraceHits" : "ScreenProbeTrace"},
            {expectGiPrefix ? "GI/GlossyReflections" : "GlossyReflections", "GlossyTemporal"},
            {expectGiPrefix ? "GI/ScreenProbeGather" : "ScreenProbeGather", "ScreenProbeGather"},
            {"Lighting", "SceneLighting"},
            {"ToneMapping", "CaptureLinearLuminance"},
        };
        for (const ExpectedPass& stage : expected)
        {
            bool found = false;
            for (const RDGDebugPass& pass : snap.passes)
            {
                if (pass.live && pass.view == kView && pass.featureInstance == stage.feature && pass.name == stage.pass)
                {
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                std::fprintf(stderr, "FAILED: Missing expected GI live pass %s from %s\n", stage.pass, stage.feature);
                valid = false;
            }
        }
    }
    else
    {
        struct ExpectedPass
        {
            const char* feature;
            const char* pass;
        };
        const ExpectedPass expected[]{
            {"GBuffer", "OffScreen"},          {"Lighting", "ForwardBackground"},
            {"Lighting", "SceneLighting"},     {"ToneMapping", "CaptureLinearLuminance"},
            {"ToneMapping", "ForwardToneMap"},
        };
        for (const ExpectedPass& stage : expected)
        {
            bool found = false;
            for (const RDGDebugPass& pass : snap.passes)
            {
                if (pass.live && pass.view == kView && pass.featureInstance == stage.feature && pass.name == stage.pass)
                {
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                std::fprintf(stderr, "FAILED: Missing expected PBR live pass %s from %s\n", stage.pass, stage.feature);
                valid = false;
            }
        }
    }
    return valid;
}

int32_t FindOrAssignCanonicalId(HeapVector<int32_t>& mapping, int32_t rawId)
{
    int32_t canonical = -1;
    if (rawId >= 0)
    {
        for (size_t i = 0u; i < mapping.size(); ++i)
        {
            if (mapping[i] == rawId)
            {
                canonical = static_cast<int32_t>(i);
                break;
            }
        }
        if (canonical < 0)
        {
            canonical = static_cast<int32_t>(mapping.size());
            mapping.push_back(rawId);
        }
    }
    return canonical;
}

struct CanonicalResourceKey
{
    int32_t              rawId{-1};
    int32_t              firstPassOrder{INT32_MAX};
    std::string          name;
    RDGResourceType      type{RDGResourceType::eNone};
    RDGResourceLifeCycle lifecycle{RDGResourceLifeCycle::eTransient};
    DataFormat           texFormat{DataFormat::eUndefined};
    uint32_t             texWidth{0u};
    uint32_t             texHeight{0u};
    uint64_t             bufferSize{0u};
    uint32_t             usageFlags{0u};

    bool SameDescriptor(const CanonicalResourceKey& o) const
    {
        return firstPassOrder == o.firstPassOrder && name == o.name && type == o.type && lifecycle == o.lifecycle
            && texFormat == o.texFormat && texWidth == o.texWidth && texHeight == o.texHeight && bufferSize == o.bufferSize
            && usageFlags == o.usageFlags;
    }

    bool operator<(const CanonicalResourceKey& o) const
    {
        bool less = false;
        if (firstPassOrder != o.firstPassOrder)
        {
            less = firstPassOrder < o.firstPassOrder;
        }
        else if (name != o.name)
        {
            less = name < o.name;
        }
        else if (type != o.type)
        {
            less = static_cast<uint32_t>(type) < static_cast<uint32_t>(o.type);
        }
        else if (lifecycle != o.lifecycle)
        {
            less = static_cast<uint32_t>(lifecycle) < static_cast<uint32_t>(o.lifecycle);
        }
        else if (texFormat != o.texFormat)
        {
            less = static_cast<uint32_t>(texFormat) < static_cast<uint32_t>(o.texFormat);
        }
        else if (texWidth != o.texWidth)
        {
            less = texWidth < o.texWidth;
        }
        else if (texHeight != o.texHeight)
        {
            less = texHeight < o.texHeight;
        }
        else if (bufferSize != o.bufferSize)
        {
            less = bufferSize < o.bufferSize;
        }
        else if (usageFlags != o.usageFlags)
        {
            less = usageFlags < o.usageFlags;
        }
        else
        {
            less = rawId < o.rawId;
        }
        return less;
    }
};

struct ResourceCanonicalTable
{
    HeapVector<CanonicalResourceKey> sortedKeys;

    int32_t CanonicalId(int32_t rawId) const
    {
        int32_t found = -1;
        for (size_t i = 0u; i < sortedKeys.size(); ++i)
        {
            if (sortedKeys[i].rawId == rawId)
            {
                found = static_cast<int32_t>(i);
                break;
            }
        }
        return found;
    }
};

ResourceCanonicalTable BuildResourceCanonicalTable(const RDGDebugSnapshot& snap)
{
    ResourceCanonicalTable table;
    table.sortedKeys.reserve(snap.resources.size());
    for (const RDGDebugResource& res : snap.resources)
    {
        CanonicalResourceKey key;
        key.rawId      = res.id;
        key.name       = res.name;
        key.type       = res.type;
        key.lifecycle  = res.lifecycle;
        key.texFormat  = res.texture.format;
        key.texWidth   = res.texture.width;
        key.texHeight  = res.texture.height;
        key.bufferSize = res.bufferSize;
        key.usageFlags = res.usageFlags;
        table.sortedKeys.push_back(std::move(key));
    }

    for (size_t pIdx = 0u; pIdx < snap.passes.size(); ++pIdx)
    {
        const RDGDebugPass& pass = snap.passes[pIdx];
        for (const RDGAccess& acc : pass.accesses)
        {
            const int32_t rid = static_cast<int32_t>(acc.resourceId);
            for (CanonicalResourceKey& key : table.sortedKeys)
            {
                if (key.rawId == rid && static_cast<int32_t>(pIdx) < key.firstPassOrder)
                {
                    key.firstPassOrder = static_cast<int32_t>(pIdx);
                    break;
                }
            }
        }
    }

    std::sort(table.sortedKeys.begin(), table.sortedKeys.end());
    return table;
}

uint32_t FindVersionNumber(const RDGDebugSnapshot& snap, int32_t versionIdx)
{
    uint32_t number = UINT32_MAX;
    if (versionIdx >= 0 && static_cast<size_t>(versionIdx) < snap.versions.size())
    {
        number = snap.versions[static_cast<size_t>(versionIdx)].number;
    }
    return number;
}

struct NormDep
{
    int32_t             src{-1};
    int32_t             dst{-1};
    int32_t             res{-1};
    uint32_t            verNum{UINT32_MAX};
    RDGDependencyReason reason{};

    bool operator<(const NormDep& o) const
    {
        bool less = false;
        if (src != o.src)
        {
            less = src < o.src;
        }
        else if (dst != o.dst)
        {
            less = dst < o.dst;
        }
        else if (res != o.res)
        {
            less = res < o.res;
        }
        else if (verNum != o.verNum)
        {
            less = verNum < o.verNum;
        }
        else
        {
            less = static_cast<uint8_t>(reason) < static_cast<uint8_t>(o.reason);
        }
        return less;
    }

    bool operator==(const NormDep& o) const
    {
        return src == o.src && dst == o.dst && res == o.res && verNum == o.verNum && reason == o.reason;
    }
};

HeapVector<NormDep> BuildNormalizedDependencies(const RDGDebugSnapshot&       snap,
                                                HeapVector<int32_t>&          passMap,
                                                const ResourceCanonicalTable& resTable)
{
    HeapVector<NormDep> out;
    out.reserve(snap.dependencies.size());
    for (const RDGDependency& d : snap.dependencies)
    {
        NormDep nd;
        nd.src    = FindOrAssignCanonicalId(passMap, static_cast<int32_t>(d.source));
        nd.dst    = FindOrAssignCanonicalId(passMap, static_cast<int32_t>(d.destination));
        nd.res    = resTable.CanonicalId(static_cast<int32_t>(d.resourceId));
        nd.verNum = d.version >= 0 ? FindVersionNumber(snap, d.version) : UINT32_MAX;
        nd.reason = d.reason;
        out.push_back(nd);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool CompareRdgSnapshots(const RDGDebugSnapshot& ref,
                         const RDGDebugSnapshot& cand,
                         bool                    stripGiPrefix,
                         bool                    expectGiPrefix,
                         const char*             label)
{
    bool ok = Expect(ref.accepted && cand.accepted, "Both RDG snapshots accepted")
           && Expect(ref.queued == cand.queued, "RDG snapshot queued flag matches reference")
           && Expect(ref.mode == cand.mode, "RDG snapshot execution mode matches reference")
           && Expect(ref.passes.size() == cand.passes.size(), "RDG total pass count matches reference exactly")
           && Expect(ref.groups.size() == cand.groups.size(), "RDG submission group count matches reference exactly");

    // Submission groups
    for (size_t g = 0u; ok && g < ref.groups.size(); ++g)
    {
        const RDGSubmissionGroup& rg = ref.groups[g];
        const RDGSubmissionGroup& cg = cand.groups[g];
        if (rg.id != cg.id || rg.queue != cg.queue || rg.passes.size() != cg.passes.size()
            || rg.predecessors.size() != cg.predecessors.size())
        {
            std::fprintf(stderr, "FAILED [%s]: Submission group[%zu] mismatch\n", label, g);
            ok = false;
        }
        for (size_t p = 0u; ok && p < rg.predecessors.size(); ++p)
        {
            if (rg.predecessors[p] != cg.predecessors[p])
            {
                std::fprintf(stderr, "FAILED [%s]: Submission group[%zu] predecessor[%zu] mismatch\n", label, g, p);
                ok = false;
            }
        }
    }

    // Build pointer-order-independent canonical resource tables and verify all resource descriptors match.
    const ResourceCanonicalTable refResTable  = BuildResourceCanonicalTable(ref);
    const ResourceCanonicalTable candResTable = BuildResourceCanonicalTable(cand);
    if (ok && refResTable.sortedKeys.size() != candResTable.sortedKeys.size())
    {
        std::fprintf(stderr, "FAILED [%s]: Resource count mismatch (%zu vs %zu)\n", label, refResTable.sortedKeys.size(),
                     candResTable.sortedKeys.size());
        ok = false;
    }
    for (size_t r = 0u; ok && r < refResTable.sortedKeys.size(); ++r)
    {
        if (!refResTable.sortedKeys[r].SameDescriptor(candResTable.sortedKeys[r]))
        {
            const CanonicalResourceKey& rk = refResTable.sortedKeys[r];
            const CanonicalResourceKey& ck = candResTable.sortedKeys[r];
            std::fprintf(stderr,
                         "FAILED [%s]: Canonical resource[%zu] mismatch: ref=(%s,p=%d,t=%u,lc=%u,fmt=%u,%ux%u,buf=%llu,u=0x%x) "
                         "cand=(%s,p=%d,t=%u,lc=%u,fmt=%u,%ux%u,buf=%llu,u=0x%x)\n",
                         label, r, rk.name.c_str(), rk.firstPassOrder, static_cast<unsigned>(rk.type),
                         static_cast<unsigned>(rk.lifecycle), static_cast<unsigned>(rk.texFormat), rk.texWidth, rk.texHeight,
                         static_cast<unsigned long long>(rk.bufferSize), rk.usageFlags, ck.name.c_str(), ck.firstPassOrder,
                         static_cast<unsigned>(ck.type), static_cast<unsigned>(ck.lifecycle),
                         static_cast<unsigned>(ck.texFormat), ck.texWidth, ck.texHeight,
                         static_cast<unsigned long long>(ck.bufferSize), ck.usageFlags);
            ok = false;
        }
    }

    struct NormAccess
    {
        int32_t         res{-1};
        RHIAccessMode   mode{};
        bool            explicitVersion{false};
        RHITextureUsage texUsage{RHITextureUsage::eMax};
        uint32_t        bufUsage{0u};

        bool operator<(const NormAccess& o) const
        {
            bool less = false;
            if (res != o.res)
            {
                less = res < o.res;
            }
            else if (mode != o.mode)
            {
                less = static_cast<uint32_t>(mode) < static_cast<uint32_t>(o.mode);
            }
            else if (explicitVersion != o.explicitVersion)
            {
                less = explicitVersion < o.explicitVersion;
            }
            else if (texUsage != o.texUsage)
            {
                less = static_cast<uint32_t>(texUsage) < static_cast<uint32_t>(o.texUsage);
            }
            else
            {
                less = bufUsage < o.bufUsage;
            }
            return less;
        }

        bool operator==(const NormAccess& o) const
        {
            return res == o.res && mode == o.mode && explicitVersion == o.explicitVersion && texUsage == o.texUsage
                && bufUsage == o.bufUsage;
        }
    };

    struct NormVersion
    {
        int32_t  res{-1};
        uint32_t verNum{UINT32_MAX};
        bool     writes{false};

        bool operator<(const NormVersion& o) const
        {
            bool less = false;
            if (res != o.res)
            {
                less = res < o.res;
            }
            else if (verNum != o.verNum)
            {
                less = verNum < o.verNum;
            }
            else
            {
                less = writes < o.writes;
            }
            return less;
        }

        bool operator==(const NormVersion& o) const
        {
            return res == o.res && verNum == o.verNum && writes == o.writes;
        }
    };

    // Live passes, feature path, view, accesses, versions
    HeapVector<int32_t> refPassMap;
    HeapVector<int32_t> candPassMap;
    uint32_t            giPrefixedHits = 0u;

    for (size_t i = 0u; ok && i < ref.passes.size(); ++i)
    {
        const RDGDebugPass& rp        = ref.passes[i];
        const RDGDebugPass& cp        = cand.passes[i];
        const std::string   cpFeature = NormalizeFeatureNameForCompare(cp.featureInstance, stripGiPrefix, giPrefixedHits);

        if (rp.live != cp.live || rp.name != cp.name || rp.type != cp.type || rp.view != cp.view || rp.queue != cp.queue
            || rp.group != cp.group || rp.retention != cp.retention || rp.featureInstance != cpFeature)
        {
            std::fprintf(stderr,
                         "FAILED [%s]: Pass[%zu] mismatch ref=(%s,%s,live=%d,view=%llu,grp=%u) "
                         "cand=(%s,%s,live=%d,view=%llu,grp=%u)\n",
                         label, i, rp.featureInstance.c_str(), rp.name.c_str(), rp.live ? 1 : 0,
                         static_cast<unsigned long long>(rp.view), rp.group, cp.featureInstance.c_str(), cp.name.c_str(),
                         cp.live ? 1 : 0, static_cast<unsigned long long>(cp.view), cp.group);
            ok = false;
            break;
        }

        FindOrAssignCanonicalId(refPassMap, rp.id);
        FindOrAssignCanonicalId(candPassMap, cp.id);

        if (rp.accesses.size() != cp.accesses.size() || rp.versions.size() != cp.versions.size())
        {
            std::fprintf(stderr, "FAILED [%s]: Pass[%zu] '%s' access/version count mismatch (%zu/%zu vs %zu/%zu)\n", label, i,
                         rp.name.c_str(), rp.accesses.size(), rp.versions.size(), cp.accesses.size(), cp.versions.size());
            ok = false;
            break;
        }

        HeapVector<NormAccess> refAcc;
        HeapVector<NormAccess> candAcc;
        refAcc.reserve(rp.accesses.size());
        candAcc.reserve(cp.accesses.size());
        for (const RDGAccess& ra : rp.accesses)
        {
            refAcc.push_back({refResTable.CanonicalId(static_cast<int32_t>(ra.resourceId)), ra.accessMode, ra.explicitVersion,
                              ra.textureUsage, static_cast<uint32_t>(int64_t(ra.bufferUsage))});
        }
        for (const RDGAccess& ca : cp.accesses)
        {
            candAcc.push_back({candResTable.CanonicalId(static_cast<int32_t>(ca.resourceId)), ca.accessMode, ca.explicitVersion,
                               ca.textureUsage, static_cast<uint32_t>(int64_t(ca.bufferUsage))});
        }
        std::sort(refAcc.begin(), refAcc.end());
        std::sort(candAcc.begin(), candAcc.end());
        for (size_t a = 0u; ok && a < refAcc.size(); ++a)
        {
            if (!(refAcc[a] == candAcc[a]))
            {
                std::fprintf(stderr, "FAILED [%s]: Pass[%zu] '%s' normalized access[%zu] mismatch\n", label, i, rp.name.c_str(),
                             a);
                ok = false;
                break;
            }
        }

        HeapVector<NormVersion> refVer;
        HeapVector<NormVersion> candVer;
        refVer.reserve(rp.versions.size());
        candVer.reserve(cp.versions.size());
        for (const RDGVersionAccess& rv : rp.versions)
        {
            refVer.push_back(
                {refResTable.CanonicalId(static_cast<int32_t>(rv.resourceId)), FindVersionNumber(ref, rv.version), rv.writes});
        }
        for (const RDGVersionAccess& cv : cp.versions)
        {
            candVer.push_back({candResTable.CanonicalId(static_cast<int32_t>(cv.resourceId)),
                               FindVersionNumber(cand, cv.version), cv.writes});
        }
        std::sort(refVer.begin(), refVer.end());
        std::sort(candVer.begin(), candVer.end());
        for (size_t v = 0u; ok && v < refVer.size(); ++v)
        {
            if (!(refVer[v] == candVer[v]))
            {
                std::fprintf(stderr, "FAILED [%s]: Pass[%zu] '%s' normalized version[%zu] mismatch\n", label, i,
                             rp.name.c_str(), v);
                ok = false;
                break;
            }
        }
    }

    if (ok && expectGiPrefix)
    {
        ok = Expect(giPrefixedHits > 0u, "GI-grouped RDG snapshot contains GI/* nested feature paths");
    }

    // Normalized dependencies comparison
    if (ok)
    {
        const HeapVector<NormDep> refDeps  = BuildNormalizedDependencies(ref, refPassMap, refResTable);
        const HeapVector<NormDep> candDeps = BuildNormalizedDependencies(cand, candPassMap, candResTable);
        if (refDeps.size() != candDeps.size())
        {
            std::fprintf(stderr, "FAILED [%s]: Dependency edge count mismatch (%zu vs %zu)\n", label, refDeps.size(),
                         candDeps.size());
            ok = false;
        }
        else
        {
            for (size_t d = 0u; d < refDeps.size(); ++d)
            {
                if (!(refDeps[d] == candDeps[d]))
                {
                    std::fprintf(stderr, "FAILED [%s]: Dependency edge[%zu] mismatch\n", label, d);
                    ok = false;
                    break;
                }
            }
        }
    }

    return ok;
}

struct BufferDiffStats
{
    float    lumMaxDiff{0.0f};
    uint32_t lumAffected{0u};
    float    ageMaxDiff{0.0f};
    uint32_t ageAffected{0u};
    float    rgbMaxDiff{0.0f};
    uint32_t rgbAffected{0u};
    uint32_t rgbaMaxDiff{0u};
    uint32_t rgbaAffected{0u};
};

BufferDiffStats CompareCapturedBuffers(const CapturedRun& a, const CapturedRun& b)
{
    BufferDiffStats stats;
    for (uint32_t p = 0u; p < kPixels; ++p)
    {
        const float lumDiff = std::fabs(a.packedCapture[p] - b.packedCapture[p]);
        if (lumDiff > 0.0f)
        {
            ++stats.lumAffected;
            if (lumDiff > stats.lumMaxDiff)
            {
                stats.lumMaxDiff = lumDiff;
            }
        }

        const float ageDiff = std::fabs(a.packedCapture[kPixels + p] - b.packedCapture[kPixels + p]);
        if (ageDiff > 0.0f)
        {
            ++stats.ageAffected;
            if (ageDiff > stats.ageMaxDiff)
            {
                stats.ageMaxDiff = ageDiff;
            }
        }

        const uint32_t rgbBase = 2u * kPixels + 3u * p;
        float          pixMax  = 0.0f;
        for (uint32_t c = 0u; c < 3u; ++c)
        {
            const float d = std::fabs(a.packedCapture[rgbBase + c] - b.packedCapture[rgbBase + c]);
            if (d > pixMax)
            {
                pixMax = d;
            }
        }
        if (pixMax > 0.0f)
        {
            ++stats.rgbAffected;
            if (pixMax > stats.rgbMaxDiff)
            {
                stats.rgbMaxDiff = pixMax;
            }
        }

        const uint32_t rgbaBase = 4u * p;
        uint32_t       chMax    = 0u;
        for (uint32_t c = 0u; c < 4u; ++c)
        {
            const int      diff = static_cast<int>(a.sdrRgba[rgbaBase + c]) - static_cast<int>(b.sdrRgba[rgbaBase + c]);
            const uint32_t ad   = static_cast<uint32_t>(diff < 0 ? -diff : diff);
            if (ad > chMax)
            {
                chMax = ad;
            }
        }
        if (chMax > 0u)
        {
            ++stats.rgbaAffected;
            if (chMax > stats.rgbaMaxDiff)
            {
                stats.rgbaMaxDiff = chMax;
            }
        }
    }
    return stats;
}

bool VerifySingleRunOracle(const CapturedRun& run, bool isGI, bool skyOn, bool expectGiPrefix, const char* label)
{
    bool ok = Expect(run.packedCapture.size() == static_cast<size_t>(kPixels) * 5u, "Packed capture has 5*128*128 floats")
           && Expect(run.sdrRgba.size() == static_cast<size_t>(kPixels) * 4u, "SDR RGBA capture has 4*128*128 bytes")
           && Expect(VerifyExpectedStockPasses(run.snapshot, isGI, run.hardwareRT, expectGiPrefix),
                     "Expected stock passes present in RDG snapshot");

    bool allFinite = true;
    for (uint32_t i = 0u; ok && i < kPixels * 5u; ++i)
    {
        const float v = run.packedCapture[i];
        if (!std::isfinite(v) || (i >= 2u * kPixels && v < 0.0f))
        {
            allFinite = false;
            break;
        }
    }
    ok = ok && Expect(allFinite, "All 5*128*128 captured floats are finite and linear RGB >= 0");

    if (ok)
    {
        constexpr uint32_t center = (kSide / 2u) * kSide + (kSide / 2u);
        const float        age    = run.packedCapture[kPixels + center];
        const float        triR   = run.packedCapture[2u * kPixels + 3u * center + 0u];
        const float        triG   = run.packedCapture[2u * kPixels + 3u * center + 1u];
        const float        triB   = run.packedCapture[2u * kPixels + 3u * center + 2u];
        const float        skyR   = run.packedCapture[2u * kPixels + 0u];
        const float        skyG   = run.packedCapture[2u * kPixels + 1u];
        const float        skyB   = run.packedCapture[2u * kPixels + 2u];

        const bool triOk          = triR > triG && triR > triB && triR > 0.0f;
        const bool skyOk = skyOn ? (skyB > skyG && skyG > skyR && skyB > 0.0f) : (skyR == 0.0f && skyG == 0.0f && skyB == 0.0f);
        const bool ageOk = !isGI || (std::isfinite(age) && age > 0.0f);

        std::printf("  [%s] frames=%u settled=%u path=%s livePasses=%u groups=%u tri=(%.4f,%.4f,%.4f) "
                    "sky=(%.4f,%.4f,%.4f) age=%.2f\n",
                    label, run.framesDispatched, run.settledFrames, isGI ? (run.hardwareRT ? "GI_HW_RT" : "GI_Compute") : "PBR",
                    run.livePasses, run.submissionGroups, triR, triG, triB, skyR, skyG, skyB, age);

        ok = Expect(triOk, "Center pixel shows red triangle") && Expect(skyOk, "Corner pixel matches sky on/off state")
          && Expect(ageOk, "Center probe age is positive for settled GI");
    }
    return ok;
}

bool ExecuteStockRun(RenderDevice& device, const RenderPipeline& pipeline, bool isGI, CapturedRun& outRun)
{
    bool ok = false;
    outRun  = CapturedRun{};

    TextureFormat format;
    format.width = format.height = kSide;
    format.depth                 = 1u;
    format.format                = DataFormat::eR8G8B8A8UNORM;
    const RHIResourcePtr<RHITexture> color =
        RHIResourcePtr<RHITexture>::Adopt(device.CreateTextureColorRT(format, {.copyUsage = true}, "StockColor"));
    format.format = DataFormat::eD32SFloat;
    const RHIResourcePtr<RHITexture> depth =
        RHIResourcePtr<RHITexture>::Adopt(device.CreateTextureDepthStencilRT(format, {}, "StockDepth"));
    const RenderView view{color.Get(), depth.Get(), kSide, kSide, kView};

    RHIBufferCreateInfo info;
    info.size         = static_cast<uint64_t>(kPixels) * 5u * sizeof(float);
    info.allocateType = RHIBufferAllocateType::eCPURead;
    info.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);
    const RHIResourcePtr<RHIBuffer> readback = RHIResourcePtr<RHIBuffer>::Adopt(device.CreateBuffer(info));

    StockTriangleScene scene(device);
    RendererSettings   settings;
    settings.algorithm = isGI ? RenderAlgorithm::eVoxelGI : RenderAlgorithm::ePBR;
    if (isGI)
    {
        ApplyVoxelGIPreset(VoxelGIPreset::Optimal, settings.gi);
    }

    RendererServer   server(device, settings);
    RenderDiagnostic configDiag;
    ok = Expect(color && depth && readback && scene.Init(*server.RequestSkyboxRenderer()),
                "Initialized offscreen stock targets and triangle scene")
      && Expect(server.ConfigureScenePipeline(pipeline, configDiag), "Configured RendererServer with candidate pipeline");

    if (ok)
    {
        server.SetRenderScene(&scene);
        DeferredLightingRenderer& lighting = *server.RequestDeferredLightingRenderer();
        ok                                 = Expect(server.PrecacheSceneView(view), "Precached stock scene view");

        if (isGI)
        {
            uint32_t settled = 0u;
            uint32_t frames  = 0u;
            for (uint32_t i = 0u; ok && settled < 4u && i < 256u; ++i)
            {
                const bool capture = (settled == 3u);
                lighting.SetLuminanceCapture(capture ? readback.Get() : nullptr, true);
                const RenderFrameResult result =
                    server.DispatchRenderWorkloads(view, nullptr, true, nullptr, capture ? &outRun.snapshot : nullptr);
                const bool gi = server.GetRenderingStatus().effective == RenderAlgorithm::eVoxelGI;
                ok            = (result == RenderFrameResult::eSubmitted) && (gi || server.IsPreparingGI());
                settled       = (gi && !server.IsRefiningGI()) ? (settled + 1u) : 0u;
                ++frames;
                device.NextFrame();
            }
            device.WaitForPreviousFrames();
            outRun.framesDispatched   = frames;
            outRun.settledFrames      = settled;
            outRun.hardwareRT         = server.RequestVoxelGI()->UsesRayTracingPipeline();
            outRun.effectiveAlgorithm = server.GetRenderingStatus().effective;
            ok                        = ok
                                     && Expect(settled == 4u && !device.AreSubmissionsBlocked() && lighting.WasLuminanceRecorded(),
                                               "Completed 4 settled GI frames with luminance capture");
        }
        else
        {
            lighting.SetLuminanceCapture(readback.Get(), true);
            const RenderFrameResult result = server.DispatchRenderWorkloads(view, nullptr, true, nullptr, &outRun.snapshot);
            device.NextFrame();
            device.WaitForPreviousFrames();
            outRun.framesDispatched   = 1u;
            outRun.settledFrames      = 1u;
            outRun.hardwareRT         = false;
            outRun.effectiveAlgorithm = server.GetRenderingStatus().effective;
            ok = Expect(result == RenderFrameResult::eSubmitted && outRun.effectiveAlgorithm == RenderAlgorithm::ePBR
                            && !device.AreSubmissionsBlocked() && lighting.WasLuminanceRecorded(),
                        "Completed PBR frame with luminance capture");
        }

        if (ok)
        {
            for (const RDGDebugPass& p : outRun.snapshot.passes)
            {
                if (p.live)
                {
                    ++outRun.livePasses;
                }
            }
            outRun.submissionGroups = static_cast<uint32_t>(outRun.snapshot.groups.size());

            const uint8_t* mapped   = readback->Map();
            ok                      = Expect(mapped != nullptr, "Mapped 128x128 linear/probe capture buffer");
            if (ok)
            {
                outRun.packedCapture.resize(static_cast<size_t>(kPixels) * 5u);
                std::memcpy(outRun.packedCapture.data(), mapped, outRun.packedCapture.size() * sizeof(float));
                readback->Unmap();
            }
            ok = ok
              && Expect(ReadbackColorTarget128(device, color.Get(), outRun.sdrRgba), "Read back 128x128 RGBA8 color target");
        }
    }

    device.WaitForPreviousFrames();
    device.PrepareForResourceReconfiguration();
    return ok;
}

class UntrustedExternalFeature final : public RenderFeature
{
public:
    static RenderFeatureType Type()
    {
        return {"UntrustedExternal",
                {RenderPort::Texture("color")},
                {RenderPort::Texture("color")},
                {},
                {},
                [](std::span<const RenderParameter>) -> UniquePtr<RenderFeature> {
                    return MakeUnique<UntrustedExternalFeature>();
                }};
    }
    bool Build(RenderBuild& build) override
    {
        return build.Output("color", build.Texture("color"));
    }
};

bool TestActualRendererServerPolicyNegatives(RenderDevice&                device,
                                             const RenderFeatureRegistry& stockRegistry,
                                             const std::string&           flatZrlText,
                                             const RenderPipeline&        validFlatZrl)
{
    TextureFormat format;
    format.width = format.height = kSide;
    format.depth                 = 1u;
    format.format                = DataFormat::eR8G8B8A8UNORM;
    const RHIResourcePtr<RHITexture> color =
        RHIResourcePtr<RHITexture>::Adopt(device.CreateTextureColorRT(format, {.copyUsage = true}, "PolicyColor"));
    format.format = DataFormat::eD32SFloat;
    const RHIResourcePtr<RHITexture> depth =
        RHIResourcePtr<RHITexture>::Adopt(device.CreateTextureDepthStencilRT(format, {}, "PolicyDepth"));
    const RenderView   view{color.Get(), depth.Get(), kSide, kSide, kView};
    StockTriangleScene scene(device);
    RendererSettings   settings;
    settings.algorithm = RenderAlgorithm::ePBR;
    RendererServer server(device, settings);

    RenderDiagnostic diag;
    bool             ok = Expect(color && depth && scene.Init(*server.RequestSkyboxRenderer()), "Initialized policy test scene")
                       && Expect(server.ConfigureScenePipeline(validFlatZrl, diag),
                                 "Configured live RendererServer with valid ZRL stock pipeline");
    server.SetRenderScene(&scene);

    zen::zrl::Compiler compiler;

    // 1. Trusted registry reconstruction: external feature compiles on extended candidate registry, rejected by server.
    if (ok)
    {
        RenderFeatureRegistry extendedReg = stockRegistry;
        ok                                = Expect(extendedReg.Register(UntrustedExternalFeature::Type()),
                                                   "Registered UntrustedExternal on candidate registry");
        std::string       src             = flatZrlText;
        const std::string needle =
            "step Presentation: Presentation\n    {\n        presentation = presentation;\n        color        = Debug.color;\n    }";
        const size_t pos = src.find(needle);
        ok               = ok && Expect(pos != std::string::npos, "Found Presentation step for untrusted feature test");
        if (ok)
        {
            src.replace(pos, needle.size(),
                        "step Inject: UntrustedExternal { color = Debug.color; }\n"
                        "    step Presentation: Presentation { presentation = presentation; color = Inject.color; }");
            const zen::zrl::CompileResult extRes = compiler.Compile({"untrusted.zrl", src}, extendedReg);
            ok = Expect(extRes.Succeeded(), "Extended candidate registry compiles UntrustedExternal")
              && Expect(!server.ConfigureScenePipeline(extRes.candidate, diag)
                            && diag.message.find("Unknown feature") != std::string::npos,
                        "RendererServer rejects untrusted external feature via trusted registry reconstruction");
        }
    }

    // 2. Missing scene input (9 instead of 10)
    if (ok)
    {
        RenderPipeline missingInput = validFlatZrl;
        missingInput.inputs.pop_back();
        ok = Expect(!server.ConfigureScenePipeline(missingInput, diag) && !diag.message.empty(),
                    "RendererServer rejects missing scene input");
    }

    // 3. Duplicate scene service (two Debug instances)
    if (ok)
    {
        std::string       src = flatZrlText;
        const std::string needle =
            "step Presentation: Presentation\n    {\n        presentation = presentation;\n        color        = Debug.color;\n    }";
        const size_t pos = src.find(needle);
        ok               = Expect(pos != std::string::npos, "Found Presentation for duplicate service test");
        if (ok)
        {
            src.replace(pos, needle.size(),
                        "step Debug2: Debug\n"
                        "    {\n"
                        "        selection = selection; view = view; lighting = lighting; surfaces = GBuffer.surfaces;\n"
                        "        sources = PixelGather.sources; voxelizer = voxelizer; shadows = Shadows.shadows;\n"
                        "        description = description; color = Debug.color;\n"
                        "    }\n"
                        "    step Presentation: Presentation { presentation = presentation; color = Debug2.color; }");
            const zen::zrl::CompileResult dupRes = compiler.Compile({"dup_service.zrl", src}, stockRegistry);
            ok                                   = Expect(dupRes.Succeeded(), "Duplicate Debug compiles as generic graph")
                                                && Expect(!server.ConfigureScenePipeline(dupRes.candidate, diag)
                                                              && diag.message.find("already has an instance") != std::string::npos,
                                                          "RendererServer rejects duplicate scene service");
        }
    }

    // 4. Conditional gate on non-Skybox service (ToneMapping when drawSkybox)
    if (ok)
    {
        std::string       src    = flatZrlText;
        const std::string needle = "step ToneMapping: ToneMapping\n    {\n"
                                   "        selection    = selection;\n"
                                   "        lighting     = lighting;\n"
                                   "        view         = view;\n"
                                   "        sources      = PixelGather.sources;\n"
                                   "        forwardColor = Forward.forwardColor;\n"
                                   "        color        = Lighting.color;\n"
                                   "    }";
        const size_t      pos    = src.find(needle);
        ok                       = Expect(pos != std::string::npos, "Found ToneMapping for conditional gate policy negative");
        if (ok)
        {
            src.replace(pos, needle.size(),
                        "step ToneMapping: ToneMapping when drawSkybox\n"
                        "    {\n"
                        "        selection = selection; lighting = lighting; view = view;\n"
                        "        sources = PixelGather.sources; forwardColor = Forward.forwardColor;\n"
                        "        color = Lighting.color;\n"
                        "        bypass { color = Lighting.color; }\n"
                        "    }");
            const zen::zrl::CompileResult condRes = compiler.Compile({"cond_tm.zrl", src}, stockRegistry);
            ok = Expect(condRes.Succeeded(), "Conditional ToneMapping compiles as generic graph")
              && Expect(!server.ConfigureScenePipeline(condRes.candidate, diag)
                            && diag.message.find("Cannot bypass a required scene service") != std::string::npos,
                        "RendererServer rejects conditional non-Skybox service");
        }
    }

    // 5. Result bypassing Presentation (`result Debug.color;` with Presentation removed)
    if (ok)
    {
        std::string       src    = flatZrlText;
        const std::string needle = "    step Presentation: Presentation\n    {\n"
                                   "        presentation = presentation;\n"
                                   "        color        = Debug.color;\n"
                                   "    }\n\n"
                                   "    result Presentation.color;";
        const size_t      pos    = src.find(needle);
        ok = Expect(pos != std::string::npos, "Found Presentation step+result for bypass-presentation negative");
        if (ok)
        {
            src.replace(pos, needle.size(), "    result Debug.color;");
            const zen::zrl::CompileResult bypRes = compiler.Compile({"bypass_pres.zrl", src}, stockRegistry);
            ok                                   = Expect(bypRes.Succeeded(), "Result Debug.color compiles as generic graph")
                                                && Expect(!server.ConfigureScenePipeline(bypRes.candidate, diag)
                                                              && diag.message.find("cannot bypass Presentation") != std::string::npos,
                                                          "RendererServer rejects result bypassing Presentation");
        }
    }

    // 6. Missing required writer: Debug omitted (ToneMapping.color -> Presentation.color)
    if (ok)
    {
        std::string       src    = flatZrlText;
        const std::string needle = "step Debug: Debug\n    {\n"
                                   "        selection   = selection;\n"
                                   "        view        = view;\n"
                                   "        lighting    = lighting;\n"
                                   "        surfaces    = GBuffer.surfaces;\n"
                                   "        sources     = PixelGather.sources;\n"
                                   "        voxelizer   = voxelizer;\n"
                                   "        shadows     = Shadows.shadows;\n"
                                   "        description = description;\n"
                                   "        color       = ToneMapping.color;\n"
                                   "    }\n\n"
                                   "    step Presentation: Presentation\n    {\n"
                                   "        presentation = presentation;\n"
                                   "        color        = Debug.color;\n"
                                   "    }";
        const size_t      pos    = src.find(needle);
        ok = Expect(pos != std::string::npos, "Found Debug+Presentation for missing Debug writer negative");
        if (ok)
        {
            src.replace(pos, needle.size(),
                        "step Presentation: Presentation { presentation = presentation; color = ToneMapping.color; }");
            const zen::zrl::CompileResult noDbgRes = compiler.Compile({"no_debug.zrl", src}, stockRegistry);
            ok                                     = Expect(noDbgRes.Succeeded(), "Missing Debug compiles as generic graph")
                                                  && Expect(!server.ConfigureScenePipeline(noDbgRes.candidate, diag)
                                                                && diag.message.find("Debug") != std::string::npos,
                                                            "RendererServer rejects missing required writer Debug");
        }
    }

    // 7. Missing required writer: ToneMapping omitted (remove Forward + ToneMapping so all remaining steps feed result)
    if (ok)
    {
        std::string       src    = flatZrlText;
        const std::string needle = "step Forward: Forward\n    {\n"
                                   "        selection = selection;\n"
                                   "        lighting  = lighting;\n"
                                   "        view      = view;\n"
                                   "        surfaces  = GBuffer.surfaces;\n"
                                   "        path      = Lighting.path;\n"
                                   "    }\n\n"
                                   "    step ToneMapping: ToneMapping\n    {\n"
                                   "        selection    = selection;\n"
                                   "        lighting     = lighting;\n"
                                   "        view         = view;\n"
                                   "        sources      = PixelGather.sources;\n"
                                   "        forwardColor = Forward.forwardColor;\n"
                                   "        color        = Lighting.color;\n"
                                   "    }\n\n"
                                   "    step Debug: Debug\n    {\n"
                                   "        selection   = selection;\n"
                                   "        view        = view;\n"
                                   "        lighting    = lighting;\n"
                                   "        surfaces    = GBuffer.surfaces;\n"
                                   "        sources     = PixelGather.sources;\n"
                                   "        voxelizer   = voxelizer;\n"
                                   "        shadows     = Shadows.shadows;\n"
                                   "        description = description;\n"
                                   "        color       = ToneMapping.color;\n"
                                   "    }";
        const size_t      pos    = src.find(needle);
        ok = Expect(pos != std::string::npos, "Found Forward+ToneMapping+Debug for missing ToneMapping negative");
        if (ok)
        {
            src.replace(pos, needle.size(),
                        "step Debug: Debug\n"
                        "    {\n"
                        "        selection = selection; view = view; lighting = lighting; surfaces = GBuffer.surfaces;\n"
                        "        sources = PixelGather.sources; voxelizer = voxelizer; shadows = Shadows.shadows;\n"
                        "        description = description; color = Lighting.color;\n"
                        "    }");
            const zen::zrl::CompileResult noTmRes = compiler.Compile({"no_tm.zrl", src}, stockRegistry);
            ok                                    = Expect(noTmRes.Succeeded(), "Missing ToneMapping compiles as generic graph")
                                                 && Expect(!server.ConfigureScenePipeline(noTmRes.candidate, diag)
                                                               && diag.message.find("ToneMapping") != std::string::npos,
                                                           "RendererServer rejects missing required writer ToneMapping");
        }
    }

    // 7b. Disconnected scene service not feeding Presentation (keep Forward unconsumed while Debug reads Lighting.color)
    if (ok)
    {
        std::string       src    = flatZrlText;
        const std::string needle = "step ToneMapping: ToneMapping\n    {\n"
                                   "        selection    = selection;\n"
                                   "        lighting     = lighting;\n"
                                   "        view         = view;\n"
                                   "        sources      = PixelGather.sources;\n"
                                   "        forwardColor = Forward.forwardColor;\n"
                                   "        color        = Lighting.color;\n"
                                   "    }\n\n"
                                   "    step Debug: Debug\n    {\n"
                                   "        selection   = selection;\n"
                                   "        view        = view;\n"
                                   "        lighting    = lighting;\n"
                                   "        surfaces    = GBuffer.surfaces;\n"
                                   "        sources     = PixelGather.sources;\n"
                                   "        voxelizer   = voxelizer;\n"
                                   "        shadows     = Shadows.shadows;\n"
                                   "        description = description;\n"
                                   "        color       = ToneMapping.color;\n"
                                   "    }";
        const size_t      pos    = src.find(needle);
        ok = Expect(pos != std::string::npos, "Found ToneMapping+Debug for disconnected Forward negative");
        if (ok)
        {
            src.replace(pos, needle.size(),
                        "step Debug: Debug\n"
                        "    {\n"
                        "        selection = selection; view = view; lighting = lighting; surfaces = GBuffer.surfaces;\n"
                        "        sources = PixelGather.sources; voxelizer = voxelizer; shadows = Shadows.shadows;\n"
                        "        description = description; color = Lighting.color;\n"
                        "    }");
            const zen::zrl::CompileResult discRes = compiler.Compile({"disconnected.zrl", src}, stockRegistry);
            ok = Expect(discRes.Succeeded(), "Disconnected Forward compiles as generic graph")
              && Expect(!server.ConfigureScenePipeline(discRes.candidate, diag)
                            && diag.message.find("presentation path") != std::string::npos,
                        "RendererServer rejects disconnected scene service not feeding Presentation");
        }
    }

    // 8. Missing required writer: Skybox omitted
    if (ok)
    {
        std::string       src     = flatZrlText;
        const std::string skyStep = "    step Skybox: Skybox when drawSkybox\n    {\n"
                                    "        selection = selection;\n"
                                    "        skybox    = skybox;\n"
                                    "        view      = view;\n"
                                    "        color     = Workspace.color;\n\n"
                                    "        bypass\n        {\n"
                                    "            color      = Workspace.color;\n"
                                    "            skyVisible = drawSkybox;\n"
                                    "        }\n    }\n\n";
        const size_t      sPos    = src.find(skyStep);
        const size_t      cPos    = src.find("color      = Skybox.color;");
        const size_t      vPos    = src.find("skyVisible = Skybox.skyVisible;");
        ok                        = Expect(sPos != std::string::npos && cPos != std::string::npos && vPos != std::string::npos,
                                           "Found Skybox step and bindings for missing Skybox negative");
        if (ok)
        {
            src.replace(vPos, std::string_view("skyVisible = Skybox.skyVisible;").size(), "skyVisible = drawSkybox;");
            src.replace(cPos, std::string_view("color      = Skybox.color;").size(), "color      = Workspace.color;");
            src.erase(sPos, skyStep.size());
            const zen::zrl::CompileResult noSkyRes = compiler.Compile({"no_skybox.zrl", src}, stockRegistry);
            ok                                     = Expect(noSkyRes.Succeeded(), "Missing Skybox compiles as generic graph")
                                                  && Expect(!server.ConfigureScenePipeline(noSkyRes.candidate, diag)
                                                                && diag.message.find("Skybox") != std::string::npos,
                                                            "RendererServer rejects missing required writer Skybox");
        }
    }

    // 8b. M7: External ZRL pass-defined authored feature MUST be rejected safely as an unknown feature type by
    //     RendererServer::ConfigureScenePipeline while retaining the live stock pipeline (verified by rendering a frame
    //     BEFORE any recovery), and then a valid .zenpipeline asset loaded via the native registry alone MUST install
    //     and preview cleanly through the public editor preview path.
    if (ok)
    {
        std::string authoredStockSrc;
        ok = ok
          && Expect(zen::zrl::test::BuildStockWithExternalAuthoredFeature(flatZrlText, authoredStockSrc),
                    "Built stock ZRL candidate with external authored feature for GPU policy check");
        if (ok)
        {
            const zen::zrl::CompileResult authoredRes =
                compiler.Compile({"m7_stock_external_authored.zrl", authoredStockSrc}, stockRegistry);
            ok = ok
              && Expect(authoredRes.Succeeded() && authoredRes.hasAuthoredFeatures && authoredRes.authoredFeatures.size() == 1u
                            && authoredRes.authoredFeatures[0] == "ExternalStockOverlay",
                        "M7 external authored stock candidate compiles validly for generic Renderer")
              && Expect(!server.ConfigureScenePipeline(authoredRes.candidate, diag)
                            && diag.message.find("Unknown feature 'ExternalStockOverlay'") != std::string::npos,
                        "M7 RendererServer::ConfigureScenePipeline rejects external authored pass feature as unknown type");
        }

        // Render a frame IMMEDIATELY after external authored rejection (before configuring recovery or preview)
        // to prove the previously active pipeline survived rejection intact.
        if (ok)
        {
            ok                                  = ok
                                               && Expect(server.PrecacheSceneView(view),
                                                         "M7 precached preserved live stock pipeline immediately after external authored rejection");
            const RenderFrameResult retainedRes = server.DispatchRenderWorkloads(view, nullptr, true, nullptr, nullptr);
            device.NextFrame();
            device.WaitForPreviousFrames();
            ok = ok
              && Expect(retainedRes == RenderFrameResult::eSubmitted && !device.AreSubmissionsBlocked(),
                        "M7 preserved live stock pipeline rendered cleanly BEFORE recovery after external authored rejection");
        }

        // Now exercise public editor preview path & valid recovery:
        // Save (.zenpipeline) -> Load with fresh native registry alone -> Save byte parity -> ConfigureScenePipeline -> Render.
        if (ok)
        {
            const std::filesystem::path assetDir = std::filesystem::path(ZRL_TEST_TMP_DIR) / "m7_stock_gpu_preview";
            std::error_code             ec;
            std::filesystem::remove_all(assetDir, ec);
            std::filesystem::create_directories(assetDir, ec);

            const std::string    assetPath1 = (assetDir / "StockPreview.zenpipeline").generic_string();
            const std::string    assetPath2 = (assetDir / "StockPreview.resaved.zenpipeline").generic_string();
            const std::string    editPath   = (assetDir / "StockPreview.sky_off.zenpipeline").generic_string();
            zen::zrl::Diagnostic ioErr;
            RenderPipeline       nativeOnly;
            RenderPipeline       loadedAsset;
            std::string          bytes1;
            std::string          bytes2;

            ok = Expect(CreateScenePipeline(nativeOnly), "M7 created fresh native registry for preview asset load")
              && Expect(zen::zrl::SavePipelineAtomic(validFlatZrl, assetPath1, ioErr),
                        "M7 exported valid stock ZRL composition to .zenpipeline asset")
              && Expect(zen::zrl::LoadPipelineBinary(assetPath1, nativeOnly.registry, loadedAsset, ioErr),
                        "M7 loaded .zenpipeline asset with native registry alone")
              && Expect(zen::zrl::SavePipelineAtomic(loadedAsset, assetPath2, ioErr) && ReadTextFile(assetPath1, bytes1)
                            && ReadTextFile(assetPath2, bytes2) && !bytes1.empty() && bytes1 == bytes2,
                        "M7 stock .zenpipeline Save->Load->Save is byte-identical")
              && Expect(server.ConfigureScenePipeline(loadedAsset, diag),
                        "M7 public editor preview path ConfigureScenePipeline accepts reloaded native .zenpipeline asset");

            if (ok)
            {
                RDGDebugSnapshot previewCapture;
                ok = Expect(server.PrecacheSceneView(view), "M7 precached reloaded .zenpipeline preview");
                const RenderFrameResult previewRes =
                    server.DispatchRenderWorkloads(view, nullptr, true, nullptr, &previewCapture);
                device.NextFrame();
                device.WaitForPreviousFrames();
                ok = ok
                  && Expect(previewRes == RenderFrameResult::eSubmitted && !device.AreSubmissionsBlocked()
                                && !previewCapture.passes.empty(),
                            "M7 reloaded .zenpipeline preview renders cleanly with captured RDG passes");
            }

            // Visual edit exported to separate .zenpipeline asset (Skybox.visible = false) previews and recovers to validFlatZrl.
            if (ok)
            {
                RenderPipeline skyOffAsset = loadedAsset;
                for (RenderStep& step : skyOffAsset.steps)
                {
                    if (step.name == NameID("Skybox"))
                    {
                        step.parameters.push_back({NameID("visible"), false});
                    }
                }
                RenderPipeline reloadedEdit;
                ok = Expect(zen::zrl::SavePipelineAtomic(skyOffAsset, editPath, ioErr)
                                && zen::zrl::LoadPipelineBinary(editPath, nativeOnly.registry, reloadedEdit, ioErr)
                                && server.ConfigureScenePipeline(reloadedEdit, diag) && server.PrecacheSceneView(view),
                            "M7 separate visual-edit .zenpipeline asset loads and previews via ConfigureScenePipeline");
                if (ok)
                {
                    const RenderFrameResult editRes = server.DispatchRenderWorkloads(view, nullptr, true, nullptr, nullptr);
                    device.NextFrame();
                    device.WaitForPreviousFrames();
                    ok = Expect(editRes == RenderFrameResult::eSubmitted && !device.AreSubmissionsBlocked(),
                                "M7 separate visual-edit .zenpipeline renders cleanly")
                      && Expect(server.ConfigureScenePipeline(validFlatZrl, diag),
                                "M7 valid stock ZRL recovers cleanly after visual-edit preview");
                }
            }

            std::filesystem::remove_all(assetDir, ec);
        }
    }

    // 9. Verify the live ZRL pipeline survived all policy rejections and still renders cleanly!
    if (ok)
    {
        ok = Expect(server.PrecacheSceneView(view), "Precached preserved live ZRL pipeline after policy rejections");
        const RenderFrameResult res = server.DispatchRenderWorkloads(view, nullptr, true, nullptr, nullptr);
        device.NextFrame();
        device.WaitForPreviousFrames();
        ok = ok
          && Expect(res == RenderFrameResult::eSubmitted && !device.AreSubmissionsBlocked(),
                    "Live RendererServer still renders cleanly after policy rejections");
    }

    device.PrepareForResourceReconfiguration();
    return ok;
}

bool InjectSkyOffSetting(std::string& zrlText)
{
    const std::string needle = "color     = Workspace.color;";
    const size_t      pos    = zrlText.find(needle);
    bool              ok     = pos != std::string::npos;
    if (ok)
    {
        zrlText.replace(pos, needle.size(), "color     = Workspace.color;\n        setting visible = false;");
    }
    return ok;
}

bool RunStockParitySuite(RHIExecutionMode requestedMode, bool requestedAsync)
{
    bool ok = false;

    RHIDeviceDesc deviceDesc;
    deviceDesc.SetValidationMode(RHIValidationMode::eRequired);
    RHIResult<DynamicRHI*> backend = CreateRHIChecked(deviceDesc);
    if (!backend)
    {
        const RHIError& err = backend.GetError();
        std::fprintf(stderr, "FAILED: CreateRHIChecked (validation=required) failed at %s (%lld)\n",
                     err.operation != nullptr ? err.operation : "unknown", static_cast<long long>(err.nativeCode));
    }
    else
    {
        UniquePtr<RHICommandListExecutor> executor     = MakeUnique<RHICommandListExecutor>(backend.GetValue(), requestedMode);
        const bool                        wantThreaded = requestedMode == RHIExecutionMode::eThreaded;
        const bool                        actualThreaded = executor->GetRuntime().thread.IsThreaded();

        RenderDevice device(std::move(executor), requestedAsync, ZRL_STOCK_SHADER_DIR);
        device.Init();

        const RHIGPUInfo&           gpuInfo     = device.GetGPUInfo();
        const RHIQueueCapabilities& queueCaps   = device.GetQueueCapabilities();
        const AsyncComputeStatus    asyncStatus = device.GetAsyncComputeStatus();

        std::printf("[StockGPU] backend=%.*s device=%s vendor=0x%04x deviceId=0x%04x api=0x%x driver=0x%x\n"
                    "[StockGPU] validationRequested=%s validationActual=%s requestedMode=%s actualMode=%s "
                    "requestedAsync=%s actualAsync=%s (compute=%s sharedGfxCompute=%s asyncDeps=%s) extent=%ux%u view=%llu\n",
                    static_cast<int>(device.GetRHI().GetName().size()), device.GetRHI().GetName().data(),
                    gpuInfo.deviceName.data(), gpuInfo.vendorID, gpuInfo.deviceID, gpuInfo.apiVersion, gpuInfo.driverVersionRaw,
                    ValidationModeName(deviceDesc.ValidationMode()),
                    ValidationModeName(device.GetRHI().GetDeviceDesc().ValidationMode()), wantThreaded ? "threaded" : "inline",
                    actualThreaded ? "threaded" : "inline", requestedAsync ? "on" : "off", AsyncStatusName(asyncStatus),
                    queueCaps.computeSupported ? "true" : "false",
                    queueCaps.AreQueuesShared(RHICommandContextType::eGraphics, RHICommandContextType::eAsyncCompute) ? "true"
                                                                                                                      : "false",
                    queueCaps.asyncSubmissionDependencies ? "true" : "false", kSide, kSide,
                    static_cast<unsigned long long>(kView));

        ok = Expect(actualThreaded == wantThreaded, "Actual executor.GetRuntime().thread.IsThreaded() matches requested mode")
          && Expect(device.GetRHI().GetDeviceDesc().ValidationMode() == RHIValidationMode::eRequired,
                    "Explicit Vulkan validation mode is active")
          && Expect(device.GetGPUMemoryStats().budgetAvailable, "GPU memory budget reporting available for world cache")
          && Expect(BuildShaderPrograms(device), "Built stock shader programs from read-only inputs into build/ SpvShaders");

        // Build C++ reference pipelines (sky on & sky off) and obtain trusted registry ONLY from CreateScenePipeline.
        RenderPipeline cppSkyOn;
        RenderPipeline cppSkyOff;
        ok = ok
          && Expect(CreateScenePipeline(cppSkyOn) && CreateScenePipeline(cppSkyOff), "Created C++ reference stock pipelines");
        if (ok)
        {
            for (RenderStep& step : cppSkyOff.steps)
            {
                if (step.name == NameID("Skybox"))
                {
                    step.parameters.push_back({NameID("visible"), false});
                }
            }
        }
        const RenderFeatureRegistry stockRegistry = cppSkyOn.registry;

        // Read & compile genuinely handwritten ZRL sources (flat + GI-grouped, sky on & off) and discard source buffers.
        const std::string flatPath    = std::string(ZRL_SOURCE_DIR) + "/Examples/Stock/StockScene.zrl";
        const std::string groupedPath = std::string(ZRL_SOURCE_DIR) + "/Examples/Stock/StockSceneGroupedGI.zrl";
        const std::string giLibPath   = std::string(ZRL_SOURCE_DIR) + "/Examples/Stock/ScreenProbeGI.zrl";
        std::string       flatText;
        std::string       groupedText;
        std::string       giLibText;
        ok = ok
          && Expect(ReadTextFile(flatPath, flatText) && ReadTextFile(groupedPath, groupedText)
                        && ReadTextFile(giLibPath, giLibText),
                    "Read handwritten StockScene.zrl, StockSceneGroupedGI.zrl, ScreenProbeGI.zrl");

        zen::zrl::CompileResult zrlFlatOn;
        zen::zrl::CompileResult zrlFlatOff;
        zen::zrl::CompileResult zrlGroupedOn;
        zen::zrl::CompileResult zrlGroupedOff;

        if (ok)
        {
            std::printf("[StockGPU] sourceHashes flat=0x%016llx grouped=0x%016llx giLib=0x%016llx shaderDir=%s\n",
                        static_cast<unsigned long long>(HashFnv1a64(flatText)),
                        static_cast<unsigned long long>(HashFnv1a64(groupedText)),
                        static_cast<unsigned long long>(HashFnv1a64(giLibText)), ZRL_STOCK_SHADER_DIR);

            zen::zrl::Compiler compiler;
            zrlFlatOn    = compiler.CompileFile(flatPath, stockRegistry);
            zrlGroupedOn = compiler.CompileFile(groupedPath, stockRegistry);

            {
                std::string flatOffSrc = flatText;
                ok                     = Expect(InjectSkyOffSetting(flatOffSrc), "Prepared flat sky-off ZRL source");
                if (ok)
                {
                    zrlFlatOff = compiler.Compile({flatPath, flatOffSrc}, stockRegistry);
                    flatOffSrc.assign(flatOffSrc.size(), ' ');
                }
            }
            {
                std::string groupedOffSrc = groupedText;
                ok = ok && Expect(InjectSkyOffSetting(groupedOffSrc), "Prepared grouped sky-off ZRL source");
                if (ok)
                {
                    zen::zrl::MemorySourceResolver mem;
                    mem.AddFile("ScreenProbeGI.zrl", giLibText);
                    mem.AddFile("StockSceneGroupedGI.zrl", groupedOffSrc);
                    zen::zrl::CompileOptions opts;
                    opts.resolver = &mem;
                    zrlGroupedOff = compiler.CompileFile("StockSceneGroupedGI.zrl", stockRegistry, {}, opts);
                    groupedOffSrc.assign(groupedOffSrc.size(), ' ');
                }
            }

            ok = ok
              && Expect(zrlFlatOn.Succeeded() && zrlFlatOff.Succeeded() && zrlGroupedOn.Succeeded()
                            && zrlGroupedOff.Succeeded(),
                        "Compiled all 4 handwritten stock ZRL variants (flat/grouped x sky on/off)");
        }

        // 1. Exercise actual RendererServer policy negatives before workload parity runs.
        if (ok)
        {
            ok = Expect(TestActualRendererServerPolicyNegatives(device, stockRegistry, flatText, zrlFlatOn.candidate),
                        "Actual RendererServer policy negatives passed");
        }

        // 2. Execute matched offscreen parity matrix: {PBR, GI_4thSettled} x {sky=on, sky=off}.
        struct WorkloadCase
        {
            const char* name;
            bool        isGI;
            bool        skyOn;
        };
        const WorkloadCase cases[]{
            {"PBR_SkyOn", false, true},
            {"PBR_SkyOff", false, false},
            {"GI_Settled4_SkyOn", true, true},
            {"GI_Settled4_SkyOff", true, false},
        };

        for (const WorkloadCase& wc : cases)
        {
            if (!ok)
            {
                break;
            }
            std::printf("[Workload:%s]\n", wc.name);
            const RenderPipeline& cppPipe     = wc.skyOn ? cppSkyOn : cppSkyOff;
            const RenderPipeline& flatPipe    = wc.skyOn ? zrlFlatOn.candidate : zrlFlatOff.candidate;
            const RenderPipeline& groupedPipe = wc.skyOn ? zrlGroupedOn.candidate : zrlGroupedOff.candidate;

            CapturedRun native1;
            CapturedRun native2;
            CapturedRun zrlFlat;
            CapturedRun zrlGrouped;

            ok = ExecuteStockRun(device, cppPipe, wc.isGI, native1)
              && VerifySingleRunOracle(native1, wc.isGI, wc.skyOn, false, "Native1")
              && ExecuteStockRun(device, cppPipe, wc.isGI, native2)
              && VerifySingleRunOracle(native2, wc.isGI, wc.skyOn, false, "Native2")
              && ExecuteStockRun(device, flatPipe, wc.isGI, zrlFlat)
              && VerifySingleRunOracle(zrlFlat, wc.isGI, wc.skyOn, false, "ZrlFlat")
              && ExecuteStockRun(device, groupedPipe, wc.isGI, zrlGrouped)
              && VerifySingleRunOracle(zrlGrouped, wc.isGI, wc.skyOn, wc.isGI, "ZrlGrouped");

            if (ok)
            {
                // Establish native repeatability FIRST, then verify ZRL flat and GI-grouped against Native1.
                const BufferDiffStats nativeRepeat = CompareCapturedBuffers(native1, native2);
                const BufferDiffStats flatVsNative = CompareCapturedBuffers(native1, zrlFlat);
                const BufferDiffStats grpVsNative  = CompareCapturedBuffers(native1, zrlGrouped);

                std::printf(
                    "  [Diff:NativeRepeat] lumMax=%.6g(%u) ageMax=%.6g(%u) rgbMax=%.6g(%u) rgbaMax=%u(%u)\n"
                    "  [Diff:ZrlFlat]      lumMax=%.6g(%u) ageMax=%.6g(%u) rgbMax=%.6g(%u) rgbaMax=%u(%u)\n"
                    "  [Diff:ZrlGrouped]   lumMax=%.6g(%u) ageMax=%.6g(%u) rgbMax=%.6g(%u) rgbaMax=%u(%u)\n",
                    nativeRepeat.lumMaxDiff, nativeRepeat.lumAffected, nativeRepeat.ageMaxDiff, nativeRepeat.ageAffected,
                    nativeRepeat.rgbMaxDiff, nativeRepeat.rgbAffected, nativeRepeat.rgbaMaxDiff, nativeRepeat.rgbaAffected,
                    flatVsNative.lumMaxDiff, flatVsNative.lumAffected, flatVsNative.ageMaxDiff, flatVsNative.ageAffected,
                    flatVsNative.rgbMaxDiff, flatVsNative.rgbAffected, flatVsNative.rgbaMaxDiff, flatVsNative.rgbaAffected,
                    grpVsNative.lumMaxDiff, grpVsNative.lumAffected, grpVsNative.ageMaxDiff, grpVsNative.ageAffected,
                    grpVsNative.rgbMaxDiff, grpVsNative.rgbAffected, grpVsNative.rgbaMaxDiff, grpVsNative.rgbaAffected);

                // Strict repeatability-anchored pass criteria (exact zero when native is exact zero).
                const float lumLimit = nativeRepeat.lumMaxDiff == 0.0f ? 0.0f : std::max(nativeRepeat.lumMaxDiff * 2.0f, 1e-5f);
                const float ageLimit = nativeRepeat.ageMaxDiff == 0.0f ? 0.0f : std::max(nativeRepeat.ageMaxDiff * 2.0f, 1e-5f);
                const float rgbLimit = nativeRepeat.rgbMaxDiff == 0.0f ? 0.0f : std::max(nativeRepeat.rgbMaxDiff * 2.0f, 1e-5f);
                const uint32_t rgbaLimit = nativeRepeat.rgbaMaxDiff == 0u ? 0u : nativeRepeat.rgbaMaxDiff;

                ok = Expect(native1.settledFrames == zrlFlat.settledFrames && native1.settledFrames == zrlGrouped.settledFrames
                                && native1.hardwareRT == zrlFlat.hardwareRT && native1.hardwareRT == zrlGrouped.hardwareRT,
                            "Matched GI path and settled frame counts across Native/ZrlFlat/ZrlGrouped")
                  && Expect(nativeRepeat.rgbMaxDiff <= 1e-3f && nativeRepeat.ageMaxDiff <= 1e-3f,
                            "Native stock scene repeatability is tight")
                  && Expect(flatVsNative.lumMaxDiff <= lumLimit && flatVsNative.ageMaxDiff <= ageLimit
                                && flatVsNative.rgbMaxDiff <= rgbLimit && flatVsNative.rgbaMaxDiff <= rgbaLimit,
                            "ZRL flat 128x128 full buffer matches native within repeatability bound")
                  && Expect(grpVsNative.lumMaxDiff <= lumLimit && grpVsNative.ageMaxDiff <= ageLimit
                                && grpVsNative.rgbMaxDiff <= rgbLimit && grpVsNative.rgbaMaxDiff <= rgbaLimit,
                            "ZRL GI-grouped 128x128 full buffer matches native within repeatability bound")
                  && Expect(CompareRdgSnapshots(native1.snapshot, native2.snapshot, false, false, "NativeRepeat"),
                            "Native repeat RDG snapshots match structurally")
                  && Expect(CompareRdgSnapshots(native1.snapshot, zrlFlat.snapshot, false, false, "ZrlFlat"),
                            "ZRL flat RDG snapshot matches native exactly (passes/deps/versions/groups/accesses/view)")
                  && Expect(CompareRdgSnapshots(native1.snapshot, zrlGrouped.snapshot, true, wc.isGI, "ZrlGrouped"),
                            "ZRL GI-grouped RDG snapshot matches native after normalizing GI/* subgraph paths");
            }
        }

        device.WaitForIdle();
    }

    return ok;
}
} // namespace

int main(int argc, char** argv)
{
    RHIExecutionMode mode      = RHIExecutionMode::eThreaded;
    bool             asyncOn   = true;
    bool             argsValid = true;

    for (int i = 1; argsValid && i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--inline")
        {
            mode = RHIExecutionMode::eInline;
        }
        else if (arg == "--threaded")
        {
            mode = RHIExecutionMode::eThreaded;
        }
        else if (arg == "--async" && i + 1 < argc)
        {
            ++i;
            const std::string_view val(argv[i]);
            if (val == "on")
            {
                asyncOn = true;
            }
            else if (val == "off")
            {
                asyncOn = false;
            }
            else
            {
                argsValid = false;
            }
        }
        else
        {
            argsValid = false;
        }
    }

    bool passed = false;
    if (!argsValid)
    {
        std::fprintf(stderr, "Usage: ZenRenderLangStockSceneGpuTests [--inline | --threaded] [--async on | off]\n");
    }
    else
    {
        passed = RunStockParitySuite(mode, asyncOn);
    }
    return passed ? 0 : 1;
}
