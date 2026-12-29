#include "VisualOutput.h"
#include "ZenRenderLang/Compiler.h"
#include <ZenRender/Features/CopyTexture.h>
#include <ZenRender/RDG/RDGDebugSnapshot.h>
#include <ZenRender/Renderer/Renderer.h>
#include <ZenRHI/RHICommandListExecutor.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>

namespace
{
using namespace zen;
using namespace zen::rc;
using Image  = RHIResourcePtr<RHITexture>;
using Buffer = RHIResourcePtr<RHIBuffer>;

enum class PreviewMode : uint8_t
{
    eAuto,
    eShow,
    eNoShow
};

struct HostArgs
{
    std::string             zrlPath;
    std::string             entryPipeline;
    std::string             outputPath;
    HeapVector<std::string> importRoots;
    uint32_t                width{53u};
    uint32_t                height{37u};
    uint32_t                bias{40u};
    bool                    flag{true};
    RHIExecutionMode        mode{RHIExecutionMode::eThreaded};
    bool                    asyncOn{true};
    bool                    expectFail{false};
    PreviewMode             previewMode{PreviewMode::eAuto};
};

void PrintUsage()
{
    std::fprintf(stderr, "Usage: ZenRenderLangRasterHost <path.zrl> [--entry <pipeline>] [-I <dir>]...\n"
                         "       [--width <W>] [--height <H>] [--bias <N>] [--flag <0|1>]\n"
                         "       [--inline | --threaded] [--async on | off] [--expect-fail]\n"
                         "       [--show | --no-show] [--output <file.png>]\n"
                         "\n"
                         "Visual output (Windows):\n"
                         "  Default: opens a preview window when stdout is an interactive console\n"
                         "           (disabled automatically when stdout is redirected, or with\n"
                         "           --expect-fail, --no-show, or --output).\n"
                         "  --show              Force preview window (overrides redirected stdout/--output).\n"
                         "  --no-show           Disable preview window.\n"
                         "  --output <file.png> Write rendered RGBA8 target(s) as PNG\n"
                         "                      (first target -> file.png, additional -> file-1.png, ...).\n");
}

bool ParseUInt32Arg(std::string_view text, uint32_t& outVal)
{
    bool     ok  = !text.empty();
    uint64_t acc = 0u;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
        {
            ok = false;
            break;
        }
        acc = acc * 10u + static_cast<uint64_t>(ch - '0');
        if (acc > 0xFFFFFFFFull)
        {
            ok = false;
            break;
        }
    }
    if (ok)
    {
        outVal = static_cast<uint32_t>(acc);
    }
    return ok;
}

bool ParseArgs(int argc, char** argv, HostArgs& out)
{
    bool ok        = true;
    bool hasShow   = false;
    bool hasNoShow = false;
    out            = HostArgs{};
    for (int i = 1; ok && i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        if (arg == "--inline")
        {
            out.mode = RHIExecutionMode::eInline;
        }
        else if (arg == "--threaded")
        {
            out.mode = RHIExecutionMode::eThreaded;
        }
        else if (arg == "--async" && i + 1 < argc)
        {
            ++i;
            const std::string_view val(argv[i]);
            if (val == "on")
            {
                out.asyncOn = true;
            }
            else if (val == "off")
            {
                out.asyncOn = false;
            }
            else
            {
                ok = false;
            }
        }
        else if (arg == "--entry" && i + 1 < argc)
        {
            ++i;
            out.entryPipeline = argv[i];
        }
        else if ((arg == "-I" || arg == "--import-root") && i + 1 < argc)
        {
            ++i;
            out.importRoots.push_back(argv[i]);
        }
        else if (arg == "--width" && i + 1 < argc)
        {
            ++i;
            ok = ParseUInt32Arg(argv[i], out.width) && out.width > 0u;
        }
        else if (arg == "--height" && i + 1 < argc)
        {
            ++i;
            ok = ParseUInt32Arg(argv[i], out.height) && out.height > 0u;
        }
        else if (arg == "--bias" && i + 1 < argc)
        {
            ++i;
            ok = ParseUInt32Arg(argv[i], out.bias);
        }
        else if (arg == "--flag" && i + 1 < argc)
        {
            ++i;
            const std::string_view val(argv[i]);
            if (val == "1" || val == "true")
            {
                out.flag = true;
            }
            else if (val == "0" || val == "false")
            {
                out.flag = false;
            }
            else
            {
                ok = false;
            }
        }
        else if (arg == "--expect-fail")
        {
            out.expectFail = true;
        }
        else if (arg == "--show")
        {
            if (!zen::zrl::raster_host::IsVisualOutputSupported())
            {
                std::fprintf(stderr, "--show is only supported on Windows.\n");
                ok = false;
            }
            else
            {
                hasShow         = true;
                out.previewMode = PreviewMode::eShow;
            }
        }
        else if (arg == "--no-show")
        {
            hasNoShow       = true;
            out.previewMode = PreviewMode::eNoShow;
        }
        else if (arg == "--output" && i + 1 < argc)
        {
            ++i;
            if (!zen::zrl::raster_host::IsVisualOutputSupported())
            {
                std::fprintf(stderr, "--output is only supported on Windows.\n");
                ok = false;
            }
            else
            {
                out.outputPath = argv[i];
                if (out.outputPath.empty())
                {
                    std::fprintf(stderr, "--output requires a non-empty .png file path.\n");
                    ok = false;
                }
            }
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            ok = false;
        }
        else if (out.zrlPath.empty())
        {
            out.zrlPath = argv[i];
        }
        else
        {
            ok = false;
        }
    }
    if (ok && hasShow && hasNoShow)
    {
        std::fprintf(stderr, "Conflicting options: --show and --no-show cannot both be specified.\n");
        ok = false;
    }
    if (ok && out.zrlPath.empty())
    {
        ok = false;
    }
    if (ok)
    {
        uint32_t stride = 0u;
        uint32_t bytes  = 0u;
        if (!zen::zrl::raster_host::ValidateImageByteSize(out.width, out.height, stride, bytes))
        {
            std::fprintf(stderr, "Invalid target extent %ux%u (exceeds RGBA8 readback limits).\n", out.width, out.height);
            ok = false;
        }
    }
    if (ok && !out.outputPath.empty())
    {
        std::string pathErr;
        if (!zen::zrl::raster_host::ValidatePngOutputPath(out.outputPath, out.zrlPath, pathErr))
        {
            std::fprintf(stderr, "%s\n", pathErr.c_str());
            ok = false;
        }
    }
    return ok;
}

bool LoadSpvBytes(const std::string& spvPath, HeapVector<uint8_t>& outBytes)
{
    bool                 ok = false;
    std::ifstream        input(spvPath, std::ios::binary | std::ios::ate);
    const std::streamoff size = input ? static_cast<std::streamoff>(input.tellg()) : 0;
    if (size > 0 && size <= 1024 * 1024 && (size % static_cast<std::streamoff>(sizeof(uint32_t))) == 0)
    {
        outBytes.resize(static_cast<size_t>(size));
        input.seekg(0);
        ok = static_cast<bool>(input.read(reinterpret_cast<char*>(outBytes.data()), size));
    }
    return ok;
}

RHIResourcePtr<RHIShader> LoadComputeShader(RHICommandListExecutor& executor, const std::string& spvPath, std::string_view name)
{
    RHIResourcePtr<RHIShader> shader;
    HeapVector<uint8_t>       bytes;
    if (LoadSpvBytes(spvPath, bytes))
    {
        RHIShaderCreateInfo info{};
        info.name  = std::string(name);
        info.spirv = MakeRefCountPtr<RHIShaderGroupSPIRV>();
        info.spirv->AppendStageSPIRV(RHIShaderStage::eCompute, {bytes.data(), bytes.size()});
        info.stageFlags.SetFlag(RHIShaderStageFlagBits::eCompute);
        shader = RHIResourcePtr<RHIShader>::Adopt(executor.CreateShader(info));
    }
    return shader;
}

RHIResourcePtr<RHIShader> LoadGraphicsShader(RHICommandListExecutor& executor,
                                             const std::string&      vertSpvPath,
                                             const std::string&      fragSpvPath,
                                             std::string_view        name)
{
    RHIResourcePtr<RHIShader> shader;
    HeapVector<uint8_t>       vertBytes;
    HeapVector<uint8_t>       fragBytes;
    if (LoadSpvBytes(vertSpvPath, vertBytes) && LoadSpvBytes(fragSpvPath, fragBytes))
    {
        RHIShaderCreateInfo info{};
        info.name  = std::string(name);
        info.spirv = MakeRefCountPtr<RHIShaderGroupSPIRV>();
        info.spirv->AppendStageSPIRV(RHIShaderStage::eVertex, {vertBytes.data(), vertBytes.size()});
        info.spirv->AppendStageSPIRV(RHIShaderStage::eFragment, {fragBytes.data(), fragBytes.size()});
        info.stageFlags.SetFlags(RHIShaderStageFlagBits::eVertex, RHIShaderStageFlagBits::eFragment);
        shader = RHIResourcePtr<RHIShader>::Adopt(executor.CreateShader(info));
    }
    return shader;
}

RHITextureUsage FindFinalTextureUsage(const RDGDebugSnapshot& capture, std::string_view tag)
{
    RHITextureUsage usage = RHITextureUsage::eColorAttachment;
    int32_t         resId = -1;
    for (const RDGDebugResource& res : capture.resources)
    {
        if (res.type == RDGResourceType::eTexture && res.name == tag)
        {
            resId = res.id;
            break;
        }
    }
    if (resId >= 0)
    {
        uint32_t bestOrder = 0u;
        bool     found     = false;
        for (const RDGDebugPass& pass : capture.passes)
        {
            if (!pass.live)
            {
                continue;
            }
            for (const RDGAccess& acc : pass.accesses)
            {
                if (static_cast<int32_t>(acc.resourceId) == resId && (!found || pass.order >= bestOrder))
                {
                    bestOrder = pass.order;
                    usage     = acc.textureUsage;
                    found     = true;
                }
            }
        }
    }
    return usage;
}

bool ReadbackAndHashRgba8(RHICommandListExecutor& executor,
                          RDGContext&             context,
                          RHITexture*             texture,
                          uint32_t                width,
                          uint32_t                height,
                          RHITextureUsage         currentUsage,
                          uint64_t&               outHash,
                          HeapVector<uint8_t>*    outRgbaPixels)
{
    bool     ok     = false;
    uint32_t stride = 0u;
    uint32_t bytes  = 0u;
    outHash         = 0u;
    if (outRgbaPixels != nullptr)
    {
        outRgbaPixels->clear();
    }

    if (texture != nullptr && zen::zrl::raster_host::ValidateImageByteSize(width, height, stride, bytes))
    {
        RHIBufferCreateInfo stagingDesc{};
        stagingDesc.allocateType = RHIBufferAllocateType::eCPURead;
        stagingDesc.size         = static_cast<uint64_t>(bytes);
        stagingDesc.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);
        const Buffer staging = Buffer::Adopt(executor.CreateBuffer(stagingDesc));

        if (staging)
        {
            IRHICommandContext* cmdCtx = executor.GetCommandContext(RHICommandContextType::eGraphics);
            RHICommandListPtr   list(RHICommandList::Create(cmdCtx));
            if (list)
            {
                RHITextureTransition toSrc{};
                toSrc.pTexture         = texture;
                toSrc.oldUsage         = currentUsage;
                toSrc.newUsage         = RHITextureUsage::eTransferSrc;
                toSrc.oldAccessMode    = RHIAccessMode::eReadWrite;
                toSrc.newAccessMode    = RHIAccessMode::eRead;
                toSrc.subResourceRange = RHITextureSubresourceRange::Color();
                list->AddTransitions(RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eAllCommands),
                                     RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTransfer), {}, {},
                                     std::span<RHITextureTransition>(&toSrc, 1));

                RHIBufferTextureCopyRegion region{};
                region.bufferOffset = 0u;
                region.textureSubresources.aspect.SetFlag(RHITextureAspectFlagBits::eColor);
                region.textureOffset = {0, 0, 0};
                region.textureSize   = {static_cast<int32_t>(width), static_cast<int32_t>(height), 1};
                list->CopyTextureToBuffer(texture, staging.Get(), std::span<RHIBufferTextureCopyRegion>(&region, 1));

                const RHICommandContextType queue = RHICommandContextType::eGraphics;
                RHISubmissionStatePtr       state =
                    MakeRefCountPtr<RHISubmissionState>(std::span<const RHICommandContextType>(&queue, 1));
                RHISubmissionGroup group{};
                group.commands              = list.get();
                const RHIBatchResult batch  = executor.SubmitGroups(std::span<const RHISubmissionGroup>(&group, 1), state);
                const uint64_t       serial = batch.requiredSerials.Get(RHICommandContextType::eGraphics);
                if (batch.submission == RHISubmissionResult::eSuccess
                    && static_cast<bool>(executor.WaitForCompletion(RHICommandContextType::eGraphics, serial)))
                {
                    const uint8_t* mapped = staging->Map();
                    if (mapped != nullptr)
                    {
                        uint64_t fnv = 14695981039346656037ull;
                        for (uint32_t i = 0u; i < bytes; ++i)
                        {
                            fnv ^= static_cast<uint64_t>(mapped[i]);
                            fnv *= 1099511628211ull;
                        }
                        if (outRgbaPixels != nullptr)
                        {
                            outRgbaPixels->resize(static_cast<size_t>(bytes));
                            std::memcpy(outRgbaPixels->data(), mapped, static_cast<size_t>(bytes));
                        }
                        staging->Unmap();
                        outHash = fnv;
                        ok      = true;
                    }
                }
                context.InvalidateExternalState(texture);
            }
        }
    }
    return ok;
}

bool ShouldShowPreview(const HostArgs& args)
{
    bool show = false;
    if (zen::zrl::raster_host::IsVisualOutputSupported() && !args.expectFail)
    {
        if (args.previewMode == PreviewMode::eShow)
        {
            show = true;
        }
        else if (args.previewMode == PreviewMode::eAuto && args.outputPath.empty()
                 && zen::zrl::raster_host::IsInteractiveStdout())
        {
            show = true;
        }
    }
    return show;
}

bool ExecuteGpuPipeline(const HostArgs&                                  args,
                        bool                                             retainPixels,
                        std::string&                                     outPipelineName,
                        HeapVector<zen::zrl::raster_host::VisualTarget>& outTargets)
{
    bool ok = false;
    outPipelineName.clear();
    outTargets.clear();

    RHIDeviceDesc deviceDesc;
    deviceDesc.SetValidationMode(RHIValidationMode::eRequested);
    RHIResult<DynamicRHI*> backend = CreateRHIChecked(deviceDesc);
    if (!backend)
    {
        std::fprintf(stderr, "CreateRHIChecked failed\n");
    }
    else
    {
        RHICommandListExecutor executor(backend.GetValue(), args.mode);
        RDGContextOptions      ctxOpts;
        ctxOpts.asyncCompute = args.asyncOn;
        RDGContext context(executor, ctxOpts);

        const RHIGPUInfo& gpuInfo = executor.QueryGPUInfo();
        std::printf("[RasterHost] backend=%.*s device=%s mode=%s async=%s source=%s extent=%ux%u\n",
                    static_cast<int>(executor.GetName().size()), executor.GetName().data(), gpuInfo.deviceName.data(),
                    executor.GetRuntime().thread.IsThreaded() ? "threaded" : "inline", args.asyncOn ? "on" : "off",
                    args.zrlPath.c_str(), args.width, args.height);

        const std::string shaderDir(ZRL_RASTER_SHADER_DIR);
        struct ShaderEntry
        {
            std::string                  name;
            RHIResourcePtr<RHIShader>    shader;
            zen::zrl::ProgramConstraints constraints;
        };

        zen::zrl::ProgramConstraints fillConstraints;
        fillConstraints.dispatchDomain = zen::zrl::DispatchDomain::e2D;
        fillConstraints.boundsChecked  = true;
        fillConstraints.bindings.push_back(
            {"OutImage", zen::zrl::ProgramValueScalarKind::eAny, 0u, DataFormat::eR8G8B8A8UNORM});
        fillConstraints.bindings.push_back(
            {"BiasParams", zen::zrl::ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        zen::zrl::ProgramConstraints fullCoverageRaster;
        fullCoverageRaster.guaranteesFullRasterCoverage = true;

        HeapVector<ShaderEntry> shaders;
        shaders.push_back(
            {"Gradient",
             LoadGraphicsShader(executor, shaderDir + "/Fullscreen.vert.spv", shaderDir + "/Gradient.frag.spv", "Gradient"),
             fullCoverageRaster});
        shaders.push_back(
            {"Composite",
             LoadGraphicsShader(executor, shaderDir + "/Fullscreen.vert.spv", shaderDir + "/Composite.frag.spv", "Composite"),
             fullCoverageRaster});
        shaders.push_back({"FillImageGuarded",
                           LoadComputeShader(executor, shaderDir + "/FillImageGuarded.comp.spv", "FillImageGuarded"),
                           std::move(fillConstraints)});

        RHISamplerCreateInfo linearClampInfo{};
        linearClampInfo.minFilter                 = RHISamplerFilter::eLinear;
        linearClampInfo.magFilter                 = RHISamplerFilter::eLinear;
        linearClampInfo.mipFilter                 = RHISamplerFilter::eLinear;
        linearClampInfo.repeatU                   = RHISamplerRepeatMode::eClampToEdge;
        linearClampInfo.repeatV                   = RHISamplerRepeatMode::eClampToEdge;
        linearClampInfo.repeatW                   = RHISamplerRepeatMode::eClampToEdge;
        RHIResourcePtr<RHISampler> linearSampler  = RHIResourcePtr<RHISampler>::Adopt(executor.CreateSampler(linearClampInfo));
        RHIResourcePtr<RHISampler> nearestSampler = RHIResourcePtr<RHISampler>::Adopt(executor.CreateSampler({}));

        bool resourcesOk = context.IsValid() && static_cast<bool>(linearSampler) && static_cast<bool>(nearestSampler);
        for (const ShaderEntry& entry : shaders)
        {
            resourcesOk = resourcesOk && static_cast<bool>(entry.shader);
        }

        if (resourcesOk)
        {
            RenderFeatureRegistry hostRegistry;
            bool regOk = hostRegistry.RegisterHost<RHITexture*>("RawTexture") && hostRegistry.RegisterHost<Color>("Color")
                      && rc::features::RegisterCopyTexture(hostRegistry) && rc::features::RegisterTextureInput(hostRegistry);

            zen::zrl::CompileOptions compileOpts;
            compileOpts.entryPipeline                = args.entryPipeline;
            compileOpts.importRoots                  = args.importRoots;
            compileOpts.host.deviceLimits            = zen::zrl::DeviceLimits::FromGPUInfo(gpuInfo);
            compileOpts.host.requireProgramContracts = true;
            compileOpts.host.samplers.push_back("LinearClamp");
            compileOpts.host.samplers.push_back("NearestClamp");
            compileOpts.host.queryGpuInfo = [&gpuInfo]() -> const RHIGPUInfo* {
                return &gpuInfo;
            };
            compileOpts.host.resolveShader = [&shaders](NameID programName) -> RHIShader* {
                RHIShader* found = nullptr;
                for (const ShaderEntry& entry : shaders)
                {
                    if (entry.name == programName.CStr())
                    {
                        found = entry.shader.Get();
                        break;
                    }
                }
                return found;
            };
            compileOpts.host.resolveSampler = [&linearSampler, &nearestSampler](NameID samplerName) -> RHISampler* {
                RHISampler*            found = nullptr;
                const std::string_view sv(samplerName.CStr());
                if (sv == "LinearClamp")
                {
                    found = linearSampler.Get();
                }
                else if (sv == "NearestClamp")
                {
                    found = nearestSampler.Get();
                }
                return found;
            };

            for (const ShaderEntry& entry : shaders)
            {
                zen::zrl::ProgramContract contract;
                if (zen::zrl::ExtractProgramContractFromShader(entry.name, *entry.shader, entry.constraints, contract))
                {
                    compileOpts.host.programs.push_back(std::move(contract));
                }
                else
                {
                    regOk = false;
                }
            }

            if (regOk)
            {
                zen::zrl::Compiler            compiler;
                const zen::zrl::CompileResult compiled = compiler.CompileFile(args.zrlPath, hostRegistry, {}, compileOpts);
                for (const zen::zrl::Diagnostic& diag : compiled.diagnostics)
                {
                    const std::string formatted = zen::zrl::FormatDiagnostic(diag);
                    std::fprintf(stderr, "%s\n", formatted.c_str());
                }

                if (compiled.Succeeded())
                {
                    outPipelineName = compiled.entryPipelineName;
                    std::printf("[Compile] pipeline=%s authoredFeatures=%zu programs=%zu\n", compiled.entryPipelineName.c_str(),
                                compiled.authoredFeatures.size(), compiled.requiredPrograms.size());

                    HeapVector<Image>       ownedTargets;
                    HeapVector<std::string> ownedTargetTags;
                    HeapVector<uint32_t>    ownedUInts;
                    HeapVector<bool>        ownedBools;
                    HeapVector<RenderInput> boundInputs;
                    ownedTargets.reserve(compiled.candidate.inputs.size());
                    ownedTargetTags.reserve(compiled.candidate.inputs.size());
                    ownedUInts.reserve(compiled.candidate.inputs.size());
                    ownedBools.reserve(compiled.candidate.inputs.size());

                    bool     inputsOk = true;
                    uint32_t biasStep = 0u;
                    for (const RenderPort& port : compiled.candidate.inputs)
                    {
                        if (port.type == std::type_index(typeid(RHIResourcePtr<RHITexture>)))
                        {
                            RHITextureCreateInfo texDesc{};
                            texDesc.type   = RHITextureType::e2D;
                            texDesc.format = DataFormat::eR8G8B8A8UNORM;
                            texDesc.width  = args.width;
                            texDesc.height = args.height;
                            texDesc.tag    = port.name.CStr();
                            texDesc.usageFlags.SetFlags(
                                RHITextureUsageFlagBits::eColorAttachment, RHITextureUsageFlagBits::eTransferSrc,
                                RHITextureUsageFlagBits::eTransferDst, RHITextureUsageFlagBits::eSampled);
                            Image img = Image::Adopt(executor.CreateTexture(texDesc));
                            if (!img)
                            {
                                inputsOk = false;
                                break;
                            }
                            ownedTargets.push_back(std::move(img));
                            ownedTargetTags.push_back(port.name.CStr());
                            boundInputs.push_back(RenderInput::Bind(port.name, ownedTargets.back()));
                        }
                        else if (port.type == std::type_index(typeid(uint32_t)))
                        {
                            const std::string_view pname(port.name.CStr());
                            uint32_t               val = args.bias + biasStep * 40u;
                            if (pname == "width")
                            {
                                val = args.width;
                            }
                            else if (pname == "height")
                            {
                                val = args.height;
                            }
                            else
                            {
                                ++biasStep;
                            }
                            ownedUInts.push_back(val);
                            boundInputs.push_back(RenderInput::Bind(port.name, ownedUInts.back()));
                        }
                        else if (port.type == std::type_index(typeid(bool)))
                        {
                            ownedBools.push_back(args.flag);
                            boundInputs.push_back(RenderInput::Bind(port.name, ownedBools.back()));
                        }
                        else
                        {
                            std::fprintf(stderr, "Unsupported pipeline input type on '%s'\n", port.name.CStr());
                            inputsOk = false;
                            break;
                        }
                    }

                    if (inputsOk)
                    {
                        Renderer renderer(context);
                        if (renderer.Configure(compiled.candidate) && renderer.AddView(1u))
                        {
                            RDGDebugSnapshot capture;
                            context.SetFrameNumber(1u);
                            executor.BeginFrame();
                            const RDGSubmission submitted =
                                renderer.Render(1u, std::span<const RenderInput>(boundInputs.data(), boundInputs.size()),
                                                nullptr, {.capture = &capture});
                            executor.EndFrame();

                            if (submitted.IsSubmitted() && context.WaitForCompletion(submitted))
                            {
                                size_t liveCount = 0u;
                                for (const RDGDebugPass& p : capture.passes)
                                {
                                    if (p.live)
                                    {
                                        ++liveCount;
                                    }
                                }
                                std::printf("[RDG] graph=%s passes=%zu live=%zu groups=%zu deps=%zu\n", capture.graph.c_str(),
                                            capture.passes.size(), liveCount, capture.groups.size(),
                                            capture.dependencies.size());

                                ok = true;
                                if (retainPixels)
                                {
                                    outTargets.reserve(ownedTargets.size());
                                }
                                for (size_t t = 0u; ok && t < ownedTargets.size(); ++t)
                                {
                                    uint64_t                            hash = 0u;
                                    zen::zrl::raster_host::VisualTarget captured;
                                    HeapVector<uint8_t>* const pixelDst   = retainPixels ? &captured.rgbaPixels : nullptr;
                                    const RHITextureUsage      finalUsage = FindFinalTextureUsage(capture, ownedTargetTags[t]);
                                    ok = ReadbackAndHashRgba8(executor, context, ownedTargets[t].Get(), args.width, args.height,
                                                              finalUsage, hash, pixelDst);
                                    if (ok)
                                    {
                                        std::printf("[Target:%zu] extent=%ux%u fnv=0x%016llx\n", t, args.width, args.height,
                                                    static_cast<unsigned long long>(hash));
                                        if (retainPixels)
                                        {
                                            captured.name   = ownedTargetTags[t];
                                            captured.width  = args.width;
                                            captured.height = args.height;
                                            captured.hash   = hash;
                                            outTargets.push_back(std::move(captured));
                                        }
                                    }
                                }
                            }
                            else
                            {
                                std::fprintf(stderr, "Renderer::Render failed: %s\n", renderer.GetError().c_str());
                            }
                        }
                        else
                        {
                            std::fprintf(stderr, "Renderer::Configure failed: %s\n", renderer.GetError().c_str());
                        }
                    }
                }
            }
        }

        executor.WaitDeviceIdle();
    }

    return ok;
}

bool RunFixedHost(const HostArgs& args)
{
    const bool wantOutput   = !args.expectFail && !args.outputPath.empty();
    const bool wantPreview  = ShouldShowPreview(args);
    const bool retainPixels = wantOutput || wantPreview;

    std::string                                     pipelineName;
    HeapVector<zen::zrl::raster_host::VisualTarget> targets;
    bool                                            ok = ExecuteGpuPipeline(args, retainPixels, pipelineName, targets);

    if (ok && wantOutput)
    {
        std::string err;
        ok = zen::zrl::raster_host::SaveTargetsAsPng(targets, args.outputPath, args.zrlPath, err);
        if (!ok)
        {
            std::fprintf(stderr, "PNG output failed: %s\n", err.c_str());
        }
    }

    if (ok && wantPreview)
    {
        if (targets.empty())
        {
            if (args.previewMode == PreviewMode::eShow)
            {
                std::fprintf(stderr, "Preview failed: pipeline produced no image targets.\n");
                ok = false;
            }
        }
        else
        {
            const std::string_view titleContext =
                pipelineName.empty() ? std::string_view(args.zrlPath) : std::string_view(pipelineName);
            std::string err;
            ok = zen::zrl::raster_host::ShowTargetsPreviewWindow(titleContext, targets, err);
            if (!ok)
            {
                std::fprintf(stderr, "Preview failed: %s\n", err.c_str());
            }
        }
    }

    return args.expectFail ? !ok : ok;
}
} // namespace

int main(int argc, char** argv)
{
    int      exitCode = 2;
    HostArgs args;
    if (!ParseArgs(argc, argv, args))
    {
        PrintUsage();
    }
    else
    {
        exitCode = RunFixedHost(args) ? 0 : 1;
    }
    return exitCode;
}
