#include "AuthoredFeatureIR.h"
#include <cmath>
#include <limits>

namespace zen::zrl::detail
{
namespace
{
bool EvalExprNodeDepth(const EvalContext& ctx,
                       size_t             nodeIdx,
                       uint32_t           depth,
                       EvalValue&         outVal,
                       bool&              outIsDynamic,
                       std::string&       outError)
{
    bool ok      = false;
    outVal       = EvalValue{};
    outIsDynamic = false;

    if (depth > ctx.desc.maxExprDepth)
    {
        outError = "Expression evaluation depth exceeds configured limit";
    }
    else if (nodeIdx >= ctx.desc.exprNodes.size())
    {
        outError = "Internal invalid expression node index";
    }
    else
    {
        const CompiledExprNode& node = ctx.desc.exprNodes[nodeIdx];
        switch (node.kind)
        {
            case CompiledExprKind::eConstUInt:
                outVal.type    = ExprValueType::eUInt;
                outVal.uintVal = node.uintVal;
                ok             = true;
                break;
            case CompiledExprKind::eConstFloat:
                if (std::isfinite(node.floatVal))
                {
                    outVal.type     = ExprValueType::eFloat;
                    outVal.floatVal = node.floatVal;
                    ok              = true;
                }
                else
                {
                    outError = "Non-finite float constant in expression";
                }
                break;
            case CompiledExprKind::eConstBool:
                outVal.type    = ExprValueType::eBool;
                outVal.boolVal = node.boolVal;
                ok             = true;
                break;
            case CompiledExprKind::eConstName:
                outVal.type    = ExprValueType::eName;
                outVal.nameVal = node.nameVal;
                ok             = true;
                break;
            case CompiledExprKind::eSetting:
                if (node.slotIndex < ctx.settings.size())
                {
                    const std::variant<bool, uint32_t, float, NameID>& sv = ctx.settings[node.slotIndex];
                    if (const uint32_t* u = std::get_if<uint32_t>(&sv))
                    {
                        outVal.type    = ExprValueType::eUInt;
                        outVal.uintVal = *u;
                        ok             = true;
                    }
                    else if (const float* f = std::get_if<float>(&sv))
                    {
                        if (std::isfinite(*f))
                        {
                            outVal.type     = ExprValueType::eFloat;
                            outVal.floatVal = *f;
                            ok              = true;
                        }
                        else
                        {
                            outError = "Non-finite float setting value";
                        }
                    }
                    else if (const bool* b = std::get_if<bool>(&sv))
                    {
                        outVal.type    = ExprValueType::eBool;
                        outVal.boolVal = *b;
                        ok             = true;
                    }
                    else if (const NameID* n = std::get_if<NameID>(&sv))
                    {
                        outVal.type    = ExprValueType::eName;
                        outVal.nameVal = *n;
                        ok             = true;
                    }
                }
                else
                {
                    outError = "Setting slot index out of range";
                }
                break;
            case CompiledExprKind::eInputScalar:
                if (!ctx.allowDynamic || ctx.build == nullptr || node.slotIndex >= ctx.desc.inputs.size())
                {
                    outIsDynamic = true;
                    ok           = !ctx.allowDynamic;
                    if (ctx.allowDynamic)
                    {
                        outError = "Missing runtime build context for input scalar";
                    }
                }
                else
                {
                    const CompiledInputSlot& slot = ctx.desc.inputs[node.slotIndex];
                    if (slot.kind == InputSlotKind::eUInt32)
                    {
                        const uint32_t* v = ctx.build->Input<uint32_t>(slot.name);
                        if (v != nullptr)
                        {
                            outVal.type    = ExprValueType::eUInt;
                            outVal.uintVal = *v;
                            ok             = true;
                        }
                        else
                        {
                            outError = "Missing uint32 frame input '" + std::string(slot.name.CStr()) + "'";
                        }
                    }
                    else if (slot.kind == InputSlotKind::eFloat)
                    {
                        const float* v = ctx.build->Input<float>(slot.name);
                        if (v != nullptr && std::isfinite(*v))
                        {
                            outVal.type     = ExprValueType::eFloat;
                            outVal.floatVal = *v;
                            ok              = true;
                        }
                        else
                        {
                            outError = "Missing or non-finite float frame input '" + std::string(slot.name.CStr()) + "'";
                        }
                    }
                    else if (slot.kind == InputSlotKind::eBool)
                    {
                        const bool* v = ctx.build->Input<bool>(slot.name);
                        if (v != nullptr)
                        {
                            outVal.type    = ExprValueType::eBool;
                            outVal.boolVal = *v;
                            ok             = true;
                        }
                        else
                        {
                            outError = "Missing bool frame input '" + std::string(slot.name.CStr()) + "'";
                        }
                    }
                    else if (slot.kind == InputSlotKind::eName)
                    {
                        const NameID* v = ctx.build->Input<NameID>(slot.name);
                        if (v != nullptr)
                        {
                            outVal.type    = ExprValueType::eName;
                            outVal.nameVal = *v;
                            ok             = true;
                        }
                        else
                        {
                            outError = "Missing name frame input '" + std::string(slot.name.CStr()) + "'";
                        }
                    }
                }
                break;
            case CompiledExprKind::eTexWidth:
                if (!ctx.allowDynamic || ctx.texWidths == nullptr || node.slotIndex >= ctx.texWidths->size())
                {
                    outIsDynamic = true;
                    ok           = !ctx.allowDynamic;
                    if (ctx.allowDynamic)
                    {
                        outError = "Texture width unavailable at evaluation time";
                    }
                }
                else
                {
                    outVal.type    = ExprValueType::eUInt;
                    outVal.uintVal = (*ctx.texWidths)[node.slotIndex];
                    ok             = true;
                }
                break;
            case CompiledExprKind::eTexHeight:
                if (!ctx.allowDynamic || ctx.texHeights == nullptr || node.slotIndex >= ctx.texHeights->size())
                {
                    outIsDynamic = true;
                    ok           = !ctx.allowDynamic;
                    if (ctx.allowDynamic)
                    {
                        outError = "Texture height unavailable at evaluation time";
                    }
                }
                else
                {
                    outVal.type    = ExprValueType::eUInt;
                    outVal.uintVal = (*ctx.texHeights)[node.slotIndex];
                    ok             = true;
                }
                break;
            case CompiledExprKind::eBufSize:
                if (!ctx.allowDynamic || ctx.bufSizes == nullptr || node.slotIndex >= ctx.bufSizes->size())
                {
                    outIsDynamic = true;
                    ok           = !ctx.allowDynamic;
                    if (ctx.allowDynamic)
                    {
                        outError = "Buffer size unavailable at evaluation time";
                    }
                }
                else
                {
                    outVal.type    = ExprValueType::eUInt;
                    outVal.uintVal = (*ctx.bufSizes)[node.slotIndex];
                    ok             = true;
                }
                break;
            case CompiledExprKind::eHistoryValid:
            case CompiledExprKind::eHistoryInvalid:
                if (!ctx.allowDynamic || ctx.historyValid == nullptr || node.slotIndex >= ctx.historyValid->size())
                {
                    outIsDynamic = true;
                    ok           = !ctx.allowDynamic;
                    if (ctx.allowDynamic)
                    {
                        outError = "History validity unavailable at evaluation time";
                    }
                }
                else
                {
                    const bool valid = (*ctx.historyValid)[node.slotIndex];
                    outVal.type      = ExprValueType::eBool;
                    outVal.boolVal   = (node.kind == CompiledExprKind::eHistoryValid) ? valid : !valid;
                    ok               = true;
                }
                break;
            case CompiledExprKind::eUnaryNeg:
            {
                EvalValue operand;
                bool      opDyn = false;
                if (EvalExprNodeDepth(ctx, node.left, depth + 1u, operand, opDyn, outError))
                {
                    if (opDyn)
                    {
                        outIsDynamic = true;
                        ok           = true;
                    }
                    else if (operand.type == ExprValueType::eFloat)
                    {
                        outVal.type     = ExprValueType::eFloat;
                        outVal.floatVal = -operand.floatVal;
                        ok              = std::isfinite(outVal.floatVal);
                    }
                    else
                    {
                        outError = "Unary '-' is only valid on float expressions";
                    }
                }
                break;
            }
            case CompiledExprKind::eAdd:
            case CompiledExprKind::eSub:
            case CompiledExprKind::eMul:
            case CompiledExprKind::eDiv:
            case CompiledExprKind::eCeilDiv:
            case CompiledExprKind::eMin:
            case CompiledExprKind::eMax:
            {
                EvalValue lhs;
                EvalValue rhs;
                bool      lDyn = false;
                bool      rDyn = false;
                if (EvalExprNodeDepth(ctx, node.left, depth + 1u, lhs, lDyn, outError)
                    && EvalExprNodeDepth(ctx, node.right, depth + 1u, rhs, rDyn, outError))
                {
                    if (lDyn || rDyn)
                    {
                        if (!rDyn && (node.kind == CompiledExprKind::eDiv || node.kind == CompiledExprKind::eCeilDiv))
                        {
                            if ((rhs.type == ExprValueType::eUInt && rhs.uintVal == 0u)
                                || (rhs.type == ExprValueType::eFloat && rhs.floatVal == 0.0f))
                            {
                                outError = "Division by zero in expression";
                            }
                            else
                            {
                                outIsDynamic = true;
                                ok           = true;
                            }
                        }
                        else
                        {
                            outIsDynamic = true;
                            ok           = true;
                        }
                    }
                    else if (node.type == ExprValueType::eUInt)
                    {
                        const uint64_t a = lhs.uintVal;
                        const uint64_t b = rhs.uintVal;
                        outVal.type      = ExprValueType::eUInt;
                        if (node.kind == CompiledExprKind::eAdd)
                        {
                            if (a > (std::numeric_limits<uint64_t>::max)() - b)
                            {
                                outError = "Integer addition overflow in expression";
                            }
                            else
                            {
                                outVal.uintVal = a + b;
                                ok             = true;
                            }
                        }
                        else if (node.kind == CompiledExprKind::eSub)
                        {
                            if (a < b)
                            {
                                outError = "Unsigned integer subtraction underflow in expression";
                            }
                            else
                            {
                                outVal.uintVal = a - b;
                                ok             = true;
                            }
                        }
                        else if (node.kind == CompiledExprKind::eMul)
                        {
                            if (b != 0u && a > (std::numeric_limits<uint64_t>::max)() / b)
                            {
                                outError = "Integer multiplication overflow in expression";
                            }
                            else
                            {
                                outVal.uintVal = a * b;
                                ok             = true;
                            }
                        }
                        else if (node.kind == CompiledExprKind::eDiv)
                        {
                            if (b == 0u)
                            {
                                outError = "Division by zero in expression";
                            }
                            else
                            {
                                outVal.uintVal = a / b;
                                ok             = true;
                            }
                        }
                        else if (node.kind == CompiledExprKind::eCeilDiv)
                        {
                            if (b == 0u)
                            {
                                outError = "Division by zero in ceil_div";
                            }
                            else
                            {
                                outVal.uintVal = (a == 0u) ? 0u : (1u + (a - 1u) / b);
                                ok             = true;
                            }
                        }
                        else if (node.kind == CompiledExprKind::eMin)
                        {
                            outVal.uintVal = (a < b) ? a : b;
                            ok             = true;
                        }
                        else if (node.kind == CompiledExprKind::eMax)
                        {
                            outVal.uintVal = (a > b) ? a : b;
                            ok             = true;
                        }
                    }
                    else if (node.type == ExprValueType::eFloat)
                    {
                        const double a    = (lhs.type == ExprValueType::eFloat) ? static_cast<double>(lhs.floatVal)
                                                                                : static_cast<double>(lhs.uintVal);
                        const double b    = (rhs.type == ExprValueType::eFloat) ? static_cast<double>(rhs.floatVal)
                                                                                : static_cast<double>(rhs.uintVal);
                        double       r    = 0.0;
                        bool         opOk = true;
                        if (node.kind == CompiledExprKind::eAdd)
                        {
                            r = a + b;
                        }
                        else if (node.kind == CompiledExprKind::eSub)
                        {
                            r = a - b;
                        }
                        else if (node.kind == CompiledExprKind::eMul)
                        {
                            r = a * b;
                        }
                        else if (node.kind == CompiledExprKind::eDiv)
                        {
                            if (b == 0.0)
                            {
                                outError = "Division by zero in float expression";
                                opOk     = false;
                            }
                            else
                            {
                                r = a / b;
                            }
                        }
                        else if (node.kind == CompiledExprKind::eMin)
                        {
                            r = (a < b) ? a : b;
                        }
                        else if (node.kind == CompiledExprKind::eMax)
                        {
                            r = (a > b) ? a : b;
                        }
                        else
                        {
                            outError = "Unsupported operator on float expression";
                            opOk     = false;
                        }

                        if (opOk)
                        {
                            const float rf = static_cast<float>(r);
                            if (std::isfinite(rf))
                            {
                                outVal.type     = ExprValueType::eFloat;
                                outVal.floatVal = rf;
                                ok              = true;
                            }
                            else
                            {
                                outError = "Float expression overflowed to non-finite value";
                            }
                        }
                    }
                }
                break;
            }
        }
    }
    return ok;
}
} // namespace

bool EvalExprNode(const EvalContext& ctx, size_t nodeIdx, EvalValue& outVal, bool& outIsDynamic, std::string& outError)
{
    return EvalExprNodeDepth(ctx, nodeIdx, 1u, outVal, outIsDynamic, outError);
}

bool EvalUInt64Runtime(const EvalContext& ctx, size_t exprIdx, uint64_t& outVal, std::string& outError)
{
    EvalValue val;
    bool      isDyn = false;
    bool      ok    = EvalExprNode(ctx, exprIdx, val, isDyn, outError) && !isDyn && val.type == ExprValueType::eUInt;
    if (ok)
    {
        outVal = val.uintVal;
    }
    return ok;
}

bool EvalUInt32Runtime(const EvalContext& ctx, size_t exprIdx, uint32_t& outVal, std::string& outError)
{
    uint64_t val64 = 0u;
    bool     ok    = EvalUInt64Runtime(ctx, exprIdx, val64, outError);
    if (ok)
    {
        if (val64 > static_cast<uint64_t>((std::numeric_limits<uint32_t>::max)()))
        {
            outError = "Expression value exceeds uint32 range";
            ok       = false;
        }
        else
        {
            outVal = static_cast<uint32_t>(val64);
        }
    }
    return ok;
}

bool ParseImportContentsMode(std::string_view name, bool isTexture, ImportContentsKind& outKind, std::string& outError)
{
    bool ok = true;
    if (name == "preserve")
    {
        outKind = ImportContentsKind::ePreserve;
    }
    else if (name == "defined")
    {
        outKind = ImportContentsKind::eDefined;
    }
    else if (name == "undefined")
    {
        outKind = ImportContentsKind::eUndefined;
    }
    else if (name == "unknown")
    {
        outKind = ImportContentsKind::eUnknown;
    }
    else if (name == "host_written")
    {
        if (isTexture)
        {
            outError = "'host_written' import contents mode is only supported for buffers, not textures";
            ok       = false;
        }
        else
        {
            outKind = ImportContentsKind::eHostWritten;
        }
    }
    else
    {
        outError = "Unknown import contents mode '" + std::string(name)
                 + "'; expected 'preserve', 'defined', 'undefined', 'unknown'" + (isTexture ? "" : ", or 'host_written'");
        ok       = false;
    }
    return ok;
}

bool ParseBufferUsageFlag(std::string_view name, RHIBufferUsageFlagBits& outFlag)
{
    bool ok = true;
    if (name == "TransferSrcBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eTransferSrcBuffer;
    }
    else if (name == "TransferDstBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eTransferDstBuffer;
    }
    else if (name == "TextureBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eTextureBuffer;
    }
    else if (name == "ImageBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eImageBuffer;
    }
    else if (name == "UniformBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eUniformBuffer;
    }
    else if (name == "StorageBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eStorageBuffer;
    }
    else if (name == "IndexBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eIndexBuffer;
    }
    else if (name == "VertexBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eVertexBuffer;
    }
    else if (name == "IndirectBuffer")
    {
        outFlag = RHIBufferUsageFlagBits::eIndirectBuffer;
    }
    else
    {
        ok = false;
    }
    return ok;
}

bool ParseTextureUsageFlag(std::string_view name, RHITextureUsageFlagBits& outFlag)
{
    bool ok = true;
    if (name == "TransferSrc")
    {
        outFlag = RHITextureUsageFlagBits::eTransferSrc;
    }
    else if (name == "TransferDst")
    {
        outFlag = RHITextureUsageFlagBits::eTransferDst;
    }
    else if (name == "Sampled")
    {
        outFlag = RHITextureUsageFlagBits::eSampled;
    }
    else if (name == "Storage")
    {
        outFlag = RHITextureUsageFlagBits::eStorage;
    }
    else if (name == "ColorAttachment")
    {
        outFlag = RHITextureUsageFlagBits::eColorAttachment;
    }
    else if (name == "DepthStencilAttachment")
    {
        outFlag = RHITextureUsageFlagBits::eDepthStencilAttachment;
    }
    else if (name == "TransientAttachment")
    {
        outFlag = RHITextureUsageFlagBits::eTransientAttachment;
    }
    else if (name == "InputAttachment")
    {
        outFlag = RHITextureUsageFlagBits::eInputAttachment;
    }
    else
    {
        ok = false;
    }
    return ok;
}

bool ParseRenderTargetLoadOp(std::string_view name, RHIRenderTargetLoadOp& outOp)
{
    bool ok = true;
    if (name == "clear")
    {
        outOp = RHIRenderTargetLoadOp::eClear;
    }
    else if (name == "load")
    {
        outOp = RHIRenderTargetLoadOp::eLoad;
    }
    else if (name == "none")
    {
        outOp = RHIRenderTargetLoadOp::eNone;
    }
    else
    {
        ok = false;
    }
    return ok;
}

bool ParseRenderTargetStoreOp(std::string_view name, RHIRenderTargetStoreOp& outOp)
{
    bool ok = true;
    if (name == "store")
    {
        outOp = RHIRenderTargetStoreOp::eStore;
    }
    else if (name == "none")
    {
        outOp = RHIRenderTargetStoreOp::eNone;
    }
    else
    {
        ok = false;
    }
    return ok;
}

bool IsSupportedV1ColorFormat(DataFormat format)
{
    const TextureFormatBlockInfo block = GetTextureFormatBlockInfo(format);
    return format != DataFormat::eUndefined && !FormatIsDepthOnly(format) && !FormatIsStencilOnly(format)
        && !FormatIsDepthStencil(format) && block.bytes != 0u && block.width == 1u && block.height == 1u;
}

bool FormatMatchesFragmentOutputType(DataFormat format, FragmentOutputType outputType)
{
    bool ok = false;
    if (IsSupportedV1ColorFormat(format))
    {
        bool isUInt = false;
        bool isSInt = false;
        switch (format)
        {
            case DataFormat::eR8UInt:
            case DataFormat::eR8G8B8A8UInt:
            case DataFormat::eR16UInt:
            case DataFormat::eR16G16UInt:
            case DataFormat::eR16G16B16UInt:
            case DataFormat::eR16G16B16A16UInt:
            case DataFormat::eR32UInt:
            case DataFormat::eR32G32UInt:
            case DataFormat::eR32G32B32UInt:
            case DataFormat::eR32G32B32A32UInt:
            case DataFormat::eR64UInt:
            case DataFormat::eR64G64UInt:
            case DataFormat::eR64G64B64UInt:
            case DataFormat::eR64G64B64A64UInt: isUInt = true; break;
            case DataFormat::eR16SInt:
            case DataFormat::eR16G16SInt:
            case DataFormat::eR16G16B16SInt:
            case DataFormat::eR16G16B16A16SInt:
            case DataFormat::eR32SInt:
            case DataFormat::eR32G32SInt:
            case DataFormat::eR32G32B32SInt:
            case DataFormat::eR32G32B32A32SInt:
            case DataFormat::eR64SInt:
            case DataFormat::eR64G64SInt:
            case DataFormat::eR64G64B64SInt:
            case DataFormat::eR64G64B64A64SInt: isSInt = true; break;
            default: break;
        }
        switch (outputType)
        {
            case FragmentOutputType::eFloat: ok = !isUInt && !isSInt; break;
            case FragmentOutputType::eUInt: ok = isUInt; break;
            case FragmentOutputType::eSInt: ok = isSInt; break;
        }
    }
    return ok;
}

bool ValidateRasterViewportAgainstAttachment(uint64_t     vpX,
                                             uint64_t     vpY,
                                             uint64_t     vpW,
                                             uint64_t     vpH,
                                             uint32_t     attW,
                                             uint32_t     attH,
                                             bool&        outFullCoverage,
                                             std::string& outError)
{
    bool ok                    = false;
    outFullCoverage            = false;
    constexpr uint64_t kMaxI32 = static_cast<uint64_t>((std::numeric_limits<int32_t>::max)());

    if (vpW == 0u || vpH == 0u)
    {
        outError = "Raster viewport width and height must be greater than zero";
    }
    else if (vpX > kMaxI32 || vpY > kMaxI32 || vpW > kMaxI32 || vpH > kMaxI32 || vpX + vpW > kMaxI32 || vpY + vpH > kMaxI32)
    {
        outError = "Raster viewport coordinates exceed signed 32-bit RHI coordinate range";
    }
    else if (vpX > static_cast<uint64_t>(attW) || vpW > static_cast<uint64_t>(attW) - vpX || vpY > static_cast<uint64_t>(attH)
             || vpH > static_cast<uint64_t>(attH) - vpY)
    {
        outError = "Raster viewport (" + std::to_string(vpX) + ", " + std::to_string(vpY) + ", " + std::to_string(vpW) + ", "
                 + std::to_string(vpH) + ") exceeds color attachment extent (" + std::to_string(attW) + ", "
                 + std::to_string(attH) + ")";
    }
    else
    {
        outFullCoverage = (vpX == 0u && vpY == 0u && vpW == static_cast<uint64_t>(attW) && vpH == static_cast<uint64_t>(attH));
        ok              = true;
    }
    return ok;
}

bool ScalarKindMatchesExprType(ProgramValueScalarKind requiredKind, ExprValueType actualType)
{
    bool ok = false;
    switch (requiredKind)
    {
        case ProgramValueScalarKind::eAny:
            ok = (actualType == ExprValueType::eUInt || actualType == ExprValueType::eFloat
                  || actualType == ExprValueType::eBool);
            break;
        case ProgramValueScalarKind::eBool: ok = (actualType == ExprValueType::eBool); break;
        case ProgramValueScalarKind::eUInt32: ok = (actualType == ExprValueType::eUInt); break;
        case ProgramValueScalarKind::eFloat: ok = (actualType == ExprValueType::eFloat); break;
    }
    return ok;
}

bool ScalarValueMatchesBlockSize(uint32_t blockSize, uint32_t scalarByteSize)
{
    return blockSize == 0u || blockSize == scalarByteSize || (scalarByteSize == 4u && blockSize == 16u);
}

bool BindingKindMatchesContract(ProgramBindingKind            bindKind,
                                bool                          hasSampler,
                                const ProgramBindingContract& contract,
                                ExprValueType                 valueType,
                                uint32_t                      valueByteSize)
{
    bool matches = false;
    if (bindKind == contract.kind)
    {
        if (bindKind == ProgramBindingKind::eValue)
        {
            matches = ScalarValueMatchesBlockSize(contract.valueByteSize, valueByteSize)
                   && ScalarKindMatchesExprType(contract.valueScalarKind, valueType);
        }
        else if (bindKind == ProgramBindingKind::eSampledTexture)
        {
            matches = (hasSampler == contract.combinedSampler);
        }
        else
        {
            matches = true;
        }
    }
    else if (bindKind == ProgramBindingKind::eValue && contract.kind == ProgramBindingKind::eUniformBuffer)
    {
        matches = ScalarValueMatchesBlockSize(contract.valueByteSize, valueByteSize)
               && ScalarKindMatchesExprType(contract.valueScalarKind, valueType);
    }
    return matches;
}

bool BindingKindMatchesSrd(ProgramBindingKind                 bindKind,
                           bool                               hasSampler,
                           uint32_t                           valueByteSize,
                           const RHIShaderResourceDescriptor& srd)
{
    bool matches = false;
    switch (bindKind)
    {
        case ProgramBindingKind::eStorageBuffer: matches = (srd.type == RHIShaderResourceType::eStorageBuffer); break;
        case ProgramBindingKind::eUniformBuffer: matches = (srd.type == RHIShaderResourceType::eUniformBuffer); break;
        case ProgramBindingKind::eStorageImage: matches = (srd.type == RHIShaderResourceType::eImage); break;
        case ProgramBindingKind::eSampledTexture:
            matches = hasSampler ? (srd.type == RHIShaderResourceType::eSamplerWithTexture)
                                 : (srd.type == RHIShaderResourceType::eTexture);
            break;
        case ProgramBindingKind::eSampler: matches = (srd.type == RHIShaderResourceType::eSampler); break;
        case ProgramBindingKind::eValue:
            matches = (srd.type == RHIShaderResourceType::eUniformBuffer)
                   && ScalarValueMatchesBlockSize(srd.blockSize, valueByteSize);
            break;
    }
    return matches;
}

bool ValidateDispatchDimensionsAndLimits(uint32_t            gx,
                                         uint32_t            gy,
                                         uint32_t            gz,
                                         uint32_t            wx,
                                         uint32_t            wy,
                                         uint32_t            wz,
                                         DispatchDomain      domain,
                                         const DeviceLimits& limits,
                                         bool                enforceDeviceLimits,
                                         std::string&        outError)
{
    bool ok = false;
    if (gx == 0u || gy == 0u || gz == 0u)
    {
        outError = "Compute dispatch group counts must all be positive";
    }
    else if (wx == 0u || wy == 0u || wz == 0u)
    {
        outError = "Compute workgroup dimensions must all be positive";
    }
    else if (domain == DispatchDomain::e1D && (gy != 1u || gz != 1u || wy != 1u || wz != 1u))
    {
        outError = "1D compute shader requires dispatch(..., 1, 1) and workgroup(..., 1, 1); non-unit Y/Z dispatch rejected";
    }
    else if (domain == DispatchDomain::e2D && (gz != 1u || wz != 1u))
    {
        outError = "2D compute shader requires dispatch(..., ..., 1) and workgroup(..., ..., 1); non-unit Z dispatch rejected";
    }
    else if (enforceDeviceLimits
             && (gx > limits.maxComputeWorkGroupCount[0] || gy > limits.maxComputeWorkGroupCount[1]
                 || gz > limits.maxComputeWorkGroupCount[2]))
    {
        outError = "Compute dispatch group count exceeds device maxComputeWorkGroupCount";
    }
    else if (enforceDeviceLimits
             && (wx > limits.maxComputeWorkGroupSize[0] || wy > limits.maxComputeWorkGroupSize[1]
                 || wz > limits.maxComputeWorkGroupSize[2]))
    {
        outError = "Compute workgroup size exceeds device maxComputeWorkGroupSize";
    }
    else
    {
        const uint64_t wgInv = static_cast<uint64_t>(wx) * static_cast<uint64_t>(wy) * static_cast<uint64_t>(wz);
        if (enforceDeviceLimits && wgInv > limits.maxComputeWorkGroupInvocations)
        {
            outError = "Compute workgroup invocation count exceeds device maxComputeWorkGroupInvocations";
        }
        else
        {
            ok = true;
        }
    }
    return ok;
}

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
                                bool&          outIsOverrun)
{
    bool ok                 = false;
    outIsOverrun            = false;

    const uint64_t stride   = elemBytes > 0u ? static_cast<uint64_t>(elemBytes) : 4u;
    const uint64_t threadsX = static_cast<uint64_t>(gx) * static_cast<uint64_t>(wx);

    if (domain != DispatchDomain::e1D)
    {
        if (!boundsChecked)
        {
            outError     = "Unguarded multidimensional compute shader cannot safely bind a linear storage buffer";
            outIsOverrun = true;
        }
        else if (writable && fullWrite)
        {
            outError = "Multidimensional compute pass cannot claim 'full_write' on storage buffer without a 1D linear "
                       "coverage guarantee";
        }
        else if (hasElementCount)
        {
            outError = "1D element count binding is unsupported on multidimensional storage-buffer compute shaders";
        }
        else
        {
            ok = true;
        }
    }
    else if (!boundsChecked)
    {
        if (threadsX > (std::numeric_limits<uint64_t>::max)() / stride)
        {
            outError     = "Compute buffer coverage byte count overflow";
            outIsOverrun = true;
        }
        else
        {
            const uint64_t accessedBytes = threadsX * stride;
            if (accessedBytes > bufBytes)
            {
                outError     = "Over-dispatch of unguarded 1D compute shader: X threads (" + std::to_string(threadsX) + " * "
                             + std::to_string(stride) + "B = " + std::to_string(accessedBytes) + "B) exceed buffer size "
                             + std::to_string(bufBytes) + "B";
                outIsOverrun = true;
            }
            else if (writable && fullWrite && accessedBytes != bufBytes)
            {
                outError = "Compute pass claims 'full_write' but X threads cover only " + std::to_string(accessedBytes) + " of "
                         + std::to_string(bufBytes) + " bytes";
            }
            else
            {
                ok = true;
            }
        }
    }
    else if (hasElementCount)
    {
        if (elementCount == 0u)
        {
            outError = "Guarded compute element count binding must be greater than zero";
        }
        else if (elementCount > (std::numeric_limits<uint64_t>::max)() / stride)
        {
            outError     = "Guarded compute element count byte span overflow";
            outIsOverrun = true;
        }
        else
        {
            const uint64_t activeBytes = elementCount * stride;
            if (activeBytes > bufBytes)
            {
                outError     = "Guarded compute element count (" + std::to_string(elementCount) + " * " + std::to_string(stride)
                             + "B = " + std::to_string(activeBytes) + "B) exceeds bound buffer size " + std::to_string(bufBytes)
                             + "B";
                outIsOverrun = true;
            }
            else if (threadsX < elementCount)
            {
                outError = "Compute X threads (" + std::to_string(threadsX) + ") are fewer than guarded element count ("
                         + std::to_string(elementCount) + ")";
            }
            else if (writable && fullWrite && activeBytes != bufBytes)
            {
                outError = "Compute pass claims 'full_write' but guarded element count covers only "
                         + std::to_string(activeBytes) + " of " + std::to_string(bufBytes) + " bytes";
            }
            else
            {
                ok = true;
            }
        }
    }
    else
    {
        if (threadsX > (std::numeric_limits<uint64_t>::max)() / stride)
        {
            outError     = "Compute buffer coverage byte count overflow";
            outIsOverrun = true;
        }
        else if (writable && fullWrite && (threadsX * stride < bufBytes))
        {
            outError = "Compute pass claims 'full_write' but launched X threads cover fewer bytes than target buffer";
        }
        else
        {
            ok = true;
        }
    }

    return ok;
}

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
                                  bool&          outIsOverrun)
{
    bool ok                 = false;
    outIsOverrun            = false;
    const uint64_t threadsX = static_cast<uint64_t>(gx) * static_cast<uint64_t>(wx);
    const uint64_t threadsY = static_cast<uint64_t>(gy) * static_cast<uint64_t>(wy);

    if (domain == DispatchDomain::e1D)
    {
        outError = "2D storage image requires a 2D/3D compute shader dispatch domain";
    }
    else if (!boundsChecked && (threadsX > targetWidth || threadsY > targetHeight))
    {
        outError     = "Over-dispatch of unguarded 2D compute shader exceeds target storage image extent";
        outIsOverrun = true;
    }
    else if (writable && fullWrite && (threadsX < targetWidth || threadsY < targetHeight))
    {
        outError = "Compute pass claims 'full_write' but launched XY threads do not cover full storage image extent";
    }
    else
    {
        ok = true;
    }
    return ok;
}

bool ValidateResolvedSettings(const AuthoredFeatureDesc&                                   desc,
                              std::span<const std::variant<bool, uint32_t, float, NameID>> settings)
{
    bool ok = (settings.size() == desc.settings.size());
    if (ok)
    {
        const DeviceLimits   limits = desc.staticDeviceLimits.has_value() ? *desc.staticDeviceLimits : DeviceLimits{};
        HeapVector<bool>     staticBufKnown(desc.resources.size(), false);
        HeapVector<uint64_t> staticBufSize(desc.resources.size(), 0u);
        HeapVector<bool>     staticTexKnown(desc.resources.size(), false);
        HeapVector<uint32_t> staticTexW(desc.resources.size(), 0u);
        HeapVector<uint32_t> staticTexH(desc.resources.size(), 0u);
        EvalContext          ctx{desc, settings, nullptr, &staticTexW, &staticTexH, &staticBufSize, nullptr, false};
        std::string          err;

        for (size_t i = 0u; ok && i < desc.resources.size(); ++i)
        {
            const CompiledResource& res = desc.resources[i];
            if (res.origin == ResourceOrigin::eTransient)
            {
                if (!res.isTexture)
                {
                    EvalValue ev;
                    bool      isDyn = false;
                    if (!EvalExprNode(ctx, res.sizeExpr, ev, isDyn, err))
                    {
                        ok = false;
                    }
                    else if (!isDyn)
                    {
                        if (ev.uintVal == 0u
                            || (desc.staticDeviceLimits.has_value()
                                && res.bufUsage.HasFlag(RHIBufferUsageFlagBits::eStorageBuffer)
                                && ev.uintVal > limits.maxStorageBufferRange))
                        {
                            ok = false;
                        }
                        else
                        {
                            staticBufKnown[i] = true;
                            staticBufSize[i]  = ev.uintVal;
                        }
                    }
                }
                else
                {
                    EvalValue ex;
                    EvalValue ey;
                    bool      dx = false;
                    bool      dy = false;
                    if (!EvalExprNode(ctx, res.extentXExpr, ex, dx, err) || !EvalExprNode(ctx, res.extentYExpr, ey, dy, err))
                    {
                        ok = false;
                    }
                    else if (!dx && !dy)
                    {
                        if (ex.uintVal == 0u || ey.uintVal == 0u || ex.uintVal > limits.maxTextureDimension2D
                            || ey.uintVal > limits.maxTextureDimension2D)
                        {
                            ok = false;
                        }
                        else
                        {
                            staticTexKnown[i] = true;
                            staticTexW[i]     = static_cast<uint32_t>(ex.uintVal);
                            staticTexH[i]     = static_cast<uint32_t>(ey.uintVal);
                        }
                    }
                }
            }
        }

        for (size_t pIdx = 0u; ok && pIdx < desc.passes.size(); ++pIdx)
        {
            const CompiledPass& pass = desc.passes[pIdx];
            if (pass.kind == CompiledPassKind::eCompute)
            {
                EvalValue gx;
                EvalValue gy;
                EvalValue gz;
                bool      dx = false;
                bool      dy = false;
                bool      dz = false;
                if (!EvalExprNode(ctx, pass.dispatchX, gx, dx, err) || !EvalExprNode(ctx, pass.dispatchY, gy, dy, err)
                    || !EvalExprNode(ctx, pass.dispatchZ, gz, dz, err))
                {
                    ok = false;
                }
                else if (!dx && !dy && !dz)
                {
                    uint32_t wx      = pass.hasOfflineContract ? pass.offlineContract.workgroupSize[0] : 0u;
                    uint32_t wy      = pass.hasOfflineContract ? pass.offlineContract.workgroupSize[1] : 0u;
                    uint32_t wz      = pass.hasOfflineContract ? pass.offlineContract.workgroupSize[2] : 0u;
                    bool     wgKnown = (wx > 0u && wy > 0u && wz > 0u);
                    if (pass.hasWorkgroup)
                    {
                        EvalValue ewx;
                        EvalValue ewy;
                        EvalValue ewz;
                        bool      dwx = false;
                        bool      dwy = false;
                        bool      dwz = false;
                        if (!EvalExprNode(ctx, pass.workgroupX, ewx, dwx, err)
                            || !EvalExprNode(ctx, pass.workgroupY, ewy, dwy, err)
                            || !EvalExprNode(ctx, pass.workgroupZ, ewz, dwz, err))
                        {
                            ok = false;
                        }
                        else if (!dwx && !dwy && !dwz)
                        {
                            if (ewx.uintVal > UINT32_MAX || ewy.uintVal > UINT32_MAX || ewz.uintVal > UINT32_MAX)
                            {
                                ok = false;
                            }
                            else
                            {
                                wx      = static_cast<uint32_t>(ewx.uintVal);
                                wy      = static_cast<uint32_t>(ewy.uintVal);
                                wz      = static_cast<uint32_t>(ewz.uintVal);
                                wgKnown = true;
                            }
                        }
                    }

                    if (ok && gx.uintVal <= UINT32_MAX && gy.uintVal <= UINT32_MAX && gz.uintVal <= UINT32_MAX)
                    {
                        const uint32_t       gxu = static_cast<uint32_t>(gx.uintVal);
                        const uint32_t       gyu = static_cast<uint32_t>(gy.uintVal);
                        const uint32_t       gzu = static_cast<uint32_t>(gz.uintVal);
                        const DispatchDomain domain =
                            pass.hasOfflineContract ? pass.offlineContract.dispatchDomain : DispatchDomain::e1D;
                        const bool boundsChecked = pass.hasOfflineContract ? pass.offlineContract.boundsChecked : false;

                        if (wgKnown)
                        {
                            ok = ValidateDispatchDimensionsAndLimits(gxu, gyu, gzu, wx, wy, wz, domain, limits,
                                                                     desc.staticDeviceLimits.has_value(), err);

                            bool     hasElemCount = false;
                            uint64_t elemCount    = 0u;
                            if (ok && pass.elementCountBindIndex != kInvalidAstIndex)
                            {
                                EvalValue ecVal;
                                bool      ecDyn = false;
                                if (!EvalExprNode(ctx, pass.binds[pass.elementCountBindIndex].valueExpr, ecVal, ecDyn, err))
                                {
                                    ok = false;
                                }
                                else if (!ecDyn && ecVal.type == ExprValueType::eUInt)
                                {
                                    hasElemCount = true;
                                    elemCount    = ecVal.uintVal;
                                }
                            }

                            for (const CompiledComputeBind& b : pass.binds)
                            {
                                if (!ok)
                                {
                                    break;
                                }
                                if (b.versionIndex != kInvalidAstIndex)
                                {
                                    const size_t allocIdx = desc.versions[b.versionIndex].allocIndex;
                                    bool         overrun  = false;
                                    if (b.kind == ProgramBindingKind::eStorageBuffer && staticBufKnown[allocIdx])
                                    {
                                        ok = ValidateLinearBufferBounds(gxu, wx, domain, boundsChecked, hasElemCount, elemCount,
                                                                        staticBufSize[allocIdx], b.elementByteSize, b.writable,
                                                                        b.fullWrite, err, overrun);
                                    }
                                    else if (b.kind == ProgramBindingKind::eStorageImage && staticTexKnown[allocIdx])
                                    {
                                        ok = ValidateStorageImageCoverage(gxu, gyu, wx, wy, domain, boundsChecked,
                                                                          staticTexW[allocIdx], staticTexH[allocIdx],
                                                                          b.writable, b.fullWrite, err, overrun);
                                    }
                                }
                            }
                        }
                    }
                    else
                    {
                        ok = false;
                    }
                }
            }
            else if (pass.kind == CompiledPassKind::eRaster && pass.hasViewport)
            {
                EvalValue vx;
                EvalValue vy;
                EvalValue vw;
                EvalValue vh;
                bool      dx = false;
                bool      dy = false;
                bool      dw = false;
                bool      dh = false;
                if (!EvalExprNode(ctx, pass.viewportX, vx, dx, err) || !EvalExprNode(ctx, pass.viewportY, vy, dy, err)
                    || !EvalExprNode(ctx, pass.viewportW, vw, dw, err) || !EvalExprNode(ctx, pass.viewportH, vh, dh, err))
                {
                    ok = false;
                }
                else
                {
                    constexpr uint64_t kMaxI32 = static_cast<uint64_t>((std::numeric_limits<int32_t>::max)());
                    if ((!dw && (vw.uintVal == 0u || vw.uintVal > kMaxI32))
                        || (!dh && (vh.uintVal == 0u || vh.uintVal > kMaxI32)) || (!dx && vx.uintVal > kMaxI32)
                        || (!dy && vy.uintVal > kMaxI32))
                    {
                        ok = false;
                    }
                    if (ok)
                    {
                        for (const CompiledColorAttachment& att : pass.colorAttachments)
                        {
                            if (att.fullWrite
                                && (!pass.hasOfflineContract || !pass.offlineContract.guaranteesFullRasterCoverage))
                            {
                                ok = false;
                                break;
                            }
                            if (att.loadOp == RHIRenderTargetLoadOp::eNone && att.storeOp == RHIRenderTargetStoreOp::eStore
                                && !att.fullWrite)
                            {
                                ok = false;
                                break;
                            }
                        }
                    }
                    if (ok && !dx && !dy && !dw && !dh)
                    {
                        for (const CompiledColorAttachment& att : pass.colorAttachments)
                        {
                            const CompiledVersion& ver = desc.versions[att.versionIndex];
                            if (!staticTexKnown[ver.allocIndex])
                            {
                                continue;
                            }
                            bool fullCoverage = false;
                            if (!ValidateRasterViewportAgainstAttachment(vx.uintVal, vy.uintVal, vw.uintVal, vh.uintVal,
                                                                         staticTexW[ver.allocIndex], staticTexH[ver.allocIndex],
                                                                         fullCoverage, err))
                            {
                                ok = false;
                                break;
                            }
                            const bool prevDefined = desc.versions[ver.prevVersionIndex].guaranteedDefined;
                            if (att.loadOp == RHIRenderTargetLoadOp::eNone && att.storeOp == RHIRenderTargetStoreOp::eStore
                                && (!att.fullWrite || !fullCoverage))
                            {
                                ok = false;
                                break;
                            }
                            if (att.loadOp == RHIRenderTargetLoadOp::eClear && !fullCoverage && !prevDefined)
                            {
                                ok = false;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
    return ok;
}
} // namespace zen::zrl::detail
