#pragma once

#include "AuthoredFeature.h"
#include <ZenRender/RDG/RenderGraph.h>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace zen::zrl::detail
{
inline constexpr uint32_t kMaxCompiledExprDepth = 64u;

enum class ScalarKind : uint8_t
{
    eBool = 0,
    eUInt32,
    eFloat,
    eName
};

enum class InputSlotKind : uint8_t
{
    eBool = 0,
    eUInt32,
    eFloat,
    eName,
    eLogicalTexture,
    eLogicalBuffer,
    eHostTexturePtr,
    eHostTextureRefPtr,
    eHostBufferPtr,
    eHostBufferRefPtr,
    eOpaqueHost
};

enum class ResourceOrigin : uint8_t
{
    eLogicalPin = 0,
    eHostImport,
    eTransient,
    eHistoryPrev,
    eHistoryNext
};

enum class ImportContentsKind : uint8_t
{
    ePreserve = 0,
    eDefined,
    eUndefined,
    eUnknown,
    eHostWritten
};

enum class ExprValueType : uint8_t
{
    eInvalid = 0,
    eUInt,
    eFloat,
    eBool,
    eName
};

enum class CompiledExprKind : uint8_t
{
    eConstUInt = 0,
    eConstFloat,
    eConstBool,
    eConstName,
    eSetting,
    eInputScalar,
    eTexWidth,
    eTexHeight,
    eBufSize,
    eHistoryValid,
    eHistoryInvalid,
    eUnaryNeg,
    eAdd,
    eSub,
    eMul,
    eDiv,
    eCeilDiv,
    eMin,
    eMax
};

struct CompiledInputSlot
{
    NameID        name;
    InputSlotKind kind{InputSlotKind::eOpaqueHost};
    DataFormat    expectedFormat{DataFormat::eUndefined};
};

struct CompiledSettingSlot
{
    NameID                                      name;
    ScalarKind                                  kind{ScalarKind::eUInt32};
    std::variant<bool, uint32_t, float, NameID> defaultValue;
};

struct CompiledResource
{
    NameID                            name;
    bool                              isTexture{false};
    ResourceOrigin                    origin{ResourceOrigin::eTransient};
    size_t                            inputSlot{kInvalidAstIndex};
    size_t                            historyIndex{kInvalidAstIndex};
    ImportContentsKind                importContents{ImportContentsKind::eUndefined};
    bool                              formatFromResource{false};
    DataFormat                        format{DataFormat::eUndefined};
    size_t                            formatSourceAlloc{kInvalidAstIndex};
    size_t                            extentXExpr{kInvalidAstIndex};
    size_t                            extentYExpr{kInvalidAstIndex};
    size_t                            sizeExpr{kInvalidAstIndex};
    RHIFlags<RHITextureUsageFlagBits> texUsage;
    RHIFlags<RHIBufferUsageFlagBits>  bufUsage;
    bool                              initialDefined{false};
};

struct CompiledVersion
{
    NameID   name;
    size_t   allocIndex{kInvalidAstIndex};
    size_t   prevVersionIndex{kInvalidAstIndex};
    size_t   nextVersionIndex{kInvalidAstIndex};
    uint32_t versionNumber{0u};
    size_t   producerPassIndex{kInvalidAstIndex};
    bool     guaranteedDefined{false};
};

struct CompiledExprNode
{
    ExprValueType    type{ExprValueType::eInvalid};
    CompiledExprKind kind{CompiledExprKind::eConstUInt};
    uint64_t         uintVal{0u};
    float            floatVal{0.0f};
    bool             boolVal{false};
    NameID           nameVal;
    size_t           slotIndex{kInvalidAstIndex};
    size_t           left{kInvalidAstIndex};
    size_t           right{kInvalidAstIndex};
};

struct CompiledComputeBind
{
    NameID                 glslName;
    ProgramBindingKind     kind{ProgramBindingKind::eStorageBuffer};
    size_t                 versionIndex{kInvalidAstIndex};
    NameID                 samplerName;
    bool                   hasSampler{false};
    size_t                 valueExpr{kInvalidAstIndex};
    ExprValueType          valueType{ExprValueType::eUInt};
    uint32_t               valueByteSize{4u};
    ProgramValueScalarKind requiredScalarKind{ProgramValueScalarKind::eAny};
    bool                   fullWrite{false};
    bool                   readable{true};
    bool                   writable{false};
    bool                   accessKnownOffline{false};
    uint32_t               elementByteSize{4u};
    DataFormat             requiredImageFormat{DataFormat::eUndefined};
};

struct CompiledCopyBuffer
{
    size_t srcVersion{kInvalidAstIndex};
    size_t dstVersion{kInvalidAstIndex};
    size_t srcOffsetExpr{kInvalidAstIndex};
    size_t dstOffsetExpr{kInvalidAstIndex};
    size_t sizeExpr{kInvalidAstIndex};
};

struct CompiledCopyTexture
{
    size_t srcVersion{kInvalidAstIndex};
    size_t dstVersion{kInvalidAstIndex};
};

enum class CompiledPassKind : uint8_t
{
    eCompute = 0,
    eTransfer,
    eRaster
};

struct CompiledColorAttachment
{
    uint32_t               slot{0u};
    size_t                 versionIndex{kInvalidAstIndex};
    RHIRenderTargetLoadOp  loadOp{RHIRenderTargetLoadOp::eClear};
    RHIRenderTargetStoreOp storeOp{RHIRenderTargetStoreOp::eStore};
    bool                   fullWrite{false};
};

struct CompiledPass
{
    NameID                              name;
    CompiledPassKind                    kind{CompiledPassKind::eCompute};
    bool                                allowCulling{false};
    bool                                neverCull{false};
    NameID                              programName;
    bool                                hasOfflineContract{false};
    ProgramContract                     offlineContract;
    size_t                              elementCountBindIndex{kInvalidAstIndex};
    HeapVector<CompiledComputeBind>     binds;
    size_t                              dispatchX{kInvalidAstIndex};
    size_t                              dispatchY{kInvalidAstIndex};
    size_t                              dispatchZ{kInvalidAstIndex};
    bool                                hasWorkgroup{false};
    size_t                              workgroupX{kInvalidAstIndex};
    size_t                              workgroupY{kInvalidAstIndex};
    size_t                              workgroupZ{kInvalidAstIndex};
    HeapVector<CompiledCopyBuffer>      copyBuffers;
    HeapVector<CompiledCopyTexture>     copyTextures;
    HeapVector<CompiledColorAttachment> colorAttachments;
    bool                                hasViewport{false};
    size_t                              viewportX{kInvalidAstIndex};
    size_t                              viewportY{kInvalidAstIndex};
    size_t                              viewportW{kInvalidAstIndex};
    size_t                              viewportH{kInvalidAstIndex};
};

struct CompiledOutputBinding
{
    NameID     portName;
    bool       isTexture{false};
    DataFormat expectedFormat{DataFormat::eUndefined};
    size_t     versionIndex{kInvalidAstIndex};
};

struct CompiledHistoryResource
{
    NameID name;
    size_t prevAllocIndex{kInvalidAstIndex};
    size_t nextAllocIndex{kInvalidAstIndex};
    size_t prevBaseVersionIndex{kInvalidAstIndex};
    size_t nextBaseVersionIndex{kInvalidAstIndex};
    size_t invalidInputSlot{kInvalidAstIndex};
    size_t finalNextVersionIndex{kInvalidAstIndex};
    bool   readsPrev{false};
    bool   usesValidityExpr{false};
};

struct AuthoredFeatureDesc
{
    std::string                         featureName;
    bool                                allowCulling{false};
    HeapVector<CompiledInputSlot>       inputs;
    HeapVector<CompiledSettingSlot>     settings;
    HeapVector<CompiledResource>        resources;
    HeapVector<CompiledHistoryResource> histories;
    HeapVector<CompiledVersion>         versions;
    HeapVector<CompiledExprNode>        exprNodes;
    HeapVector<CompiledPass>            passes;
    HeapVector<CompiledOutputBinding>   outputs;
    std::optional<DeviceLimits>         staticDeviceLimits;
    uint64_t                            contractRevision{1u};
    uint32_t                            maxExprDepth{kMaxCompiledExprDepth};
    HistoryExecutionMode                historyMode{HistoryExecutionMode::eStandalone};
    HistoryStoragePolicy                historyPolicy;
    std::function<RHIShader*(NameID)>   resolveShader;
    std::function<RHISampler*(NameID)>  resolveSampler;
    std::function<const RHIGPUInfo*()>  queryGpuInfo;
};

struct EvalValue
{
    ExprValueType type{ExprValueType::eInvalid};
    uint64_t      uintVal{0u};
    float         floatVal{0.0f};
    bool          boolVal{false};
    NameID        nameVal;
};

struct EvalContext
{
    const AuthoredFeatureDesc&                                   desc;
    std::span<const std::variant<bool, uint32_t, float, NameID>> settings;
    const rc::RenderBuild*                                       build{nullptr};
    const HeapVector<uint32_t>*                                  texWidths{nullptr};
    const HeapVector<uint32_t>*                                  texHeights{nullptr};
    const HeapVector<uint64_t>*                                  bufSizes{nullptr};
    const HeapVector<bool>*                                      historyValid{nullptr};
    bool                                                         allowDynamic{false};
};

// Private named callable stored in RenderFeatureType::create so IsAuthoredFeatureType can
// identify authored factories cleanly via std::function::target without overloading historyKey.
struct AuthoredFeatureFactory
{
    std::shared_ptr<const AuthoredFeatureDesc> desc;

    UniquePtr<rc::RenderFeature> operator()(std::span<const rc::RenderParameter> params) const;
};

// Expression evaluation & contract helpers (AuthoredFeatureEval.cpp)
bool EvalExprNode(const EvalContext& ctx, size_t nodeIdx, EvalValue& outVal, bool& outIsDynamic, std::string& outError);
bool EvalUInt64Runtime(const EvalContext& ctx, size_t exprIdx, uint64_t& outVal, std::string& outError);
bool EvalUInt32Runtime(const EvalContext& ctx, size_t exprIdx, uint32_t& outVal, std::string& outError);

bool ParseImportContentsMode(std::string_view name, bool isTexture, ImportContentsKind& outKind, std::string& outError);
bool ParseBufferUsageFlag(std::string_view name, RHIBufferUsageFlagBits& outFlag);
bool ParseTextureUsageFlag(std::string_view name, RHITextureUsageFlagBits& outFlag);
bool ParseRenderTargetLoadOp(std::string_view name, RHIRenderTargetLoadOp& outOp);
bool ParseRenderTargetStoreOp(std::string_view name, RHIRenderTargetStoreOp& outOp);
bool IsSupportedV1ColorFormat(DataFormat format);
bool FormatMatchesFragmentOutputType(DataFormat format, FragmentOutputType outputType);

bool ValidateRasterViewportAgainstAttachment(uint64_t     vpX,
                                             uint64_t     vpY,
                                             uint64_t     vpW,
                                             uint64_t     vpH,
                                             uint32_t     attW,
                                             uint32_t     attH,
                                             bool&        outFullCoverage,
                                             std::string& outError);

bool ScalarKindMatchesExprType(ProgramValueScalarKind requiredKind, ExprValueType actualType);
bool ScalarValueMatchesBlockSize(uint32_t blockSize, uint32_t scalarByteSize);
bool BindingKindMatchesContract(ProgramBindingKind            bindKind,
                                bool                          hasSampler,
                                const ProgramBindingContract& contract,
                                ExprValueType                 valueType,
                                uint32_t                      valueByteSize);
bool BindingKindMatchesSrd(ProgramBindingKind                 bindKind,
                           bool                               hasSampler,
                           uint32_t                           valueByteSize,
                           const RHIShaderResourceDescriptor& srd);

bool ValidateDispatchDimensionsAndLimits(uint32_t            gx,
                                         uint32_t            gy,
                                         uint32_t            gz,
                                         uint32_t            wx,
                                         uint32_t            wy,
                                         uint32_t            wz,
                                         DispatchDomain      domain,
                                         const DeviceLimits& limits,
                                         bool                enforceDeviceLimits,
                                         std::string&        outError);

bool ValidateLinearBufferBounds(uint32_t       gx,
                                uint32_t       wx,
                                DispatchDomain domain,
                                bool           boundsChecked,
                                bool           hasElementCount,
                                uint64_t       elementCount,
                                uint64_t       bufBytes,
                                uint32_t       elemBytes,
                                bool           writable,
                                bool           fullWrite,
                                std::string&   outError,
                                bool&          outIsOverrun);

bool ValidateStorageImageCoverage(uint32_t       gx,
                                  uint32_t       gy,
                                  uint32_t       wx,
                                  uint32_t       wy,
                                  DispatchDomain domain,
                                  bool           boundsChecked,
                                  uint32_t       targetWidth,
                                  uint32_t       targetHeight,
                                  bool           writable,
                                  bool           fullWrite,
                                  std::string&   outError,
                                  bool&          outIsOverrun);

bool ValidateResolvedSettings(const AuthoredFeatureDesc&                                   desc,
                              std::span<const std::variant<bool, uint32_t, float, NameID>> settings);
} // namespace zen::zrl::detail
