#include "ZenRenderLang/Compiler.h"
#include <ZenRender/Features/CopyTexture.h>
#include <ZenRender/RDG/RDGDebugSnapshot.h>
#include <ZenRender/Renderer/Renderer.h>
#include <ZenRHI/RHICommandListExecutor.h>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace
{
using namespace zen;
using namespace zen::rc;
using Image                      = RHIResourcePtr<RHITexture>;
using Buffer                     = RHIResourcePtr<RHIBuffer>;

constexpr uint32_t kSentinelWord = 0xDEADBEEFu;

struct HostArgs
{
    std::string             zrlPath;
    std::string             entryPipeline;
    HeapVector<std::string> importRoots;
    uint32_t                elementCount{256u};
    uint32_t                verifyOffset{0u};
    uint32_t                texWidth{16u};
    uint32_t                texHeight{16u};
    float                   floatInput{1.0f};
    bool                    boolInput{true};
    RHIExecutionMode        mode{RHIExecutionMode::eThreaded};
    bool                    asyncOn{true};
    bool                    verifyPattern{false};
    bool                    verifyOffsetActive{false};
    bool                    verifyImage{false};
    bool                    expectFail{false};
};

void PrintUsage()
{
    std::fprintf(stderr, "Usage: ZenRenderLangComputeHost <path.zrl> [--entry <pipeline>] [-I <dir>]...\n"
                         "       [--elements <N>] [--width <W>] [--height <H>] [--float <F>] [--flag <0|1>]\n"
                         "       [--inline | --threaded] [--async on | off]\n"
                         "       [--verify-pattern | --verify-offset <K> | --verify-image] [--expect-fail]\n");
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

bool ParseFloatArg(std::string_view text, float& outVal)
{
    bool ok = !text.empty();
    if (ok)
    {
        std::string copy(text);
        char*       endPtr = nullptr;
        errno              = 0;
        const float parsed = std::strtof(copy.c_str(), &endPtr);
        ok                 = errno == 0 && endPtr == copy.c_str() + copy.size() && std::isfinite(parsed);
        if (ok)
        {
            outVal = parsed;
        }
    }
    return ok;
}

bool ParseArgs(int argc, char** argv, HostArgs& out)
{
    bool ok = true;
    out     = HostArgs{};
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
        else if (arg == "--elements" && i + 1 < argc)
        {
            ++i;
            ok = ParseUInt32Arg(argv[i], out.elementCount) && out.elementCount > 0u;
        }
        else if (arg == "--width" && i + 1 < argc)
        {
            ++i;
            ok = ParseUInt32Arg(argv[i], out.texWidth) && out.texWidth > 0u;
        }
        else if (arg == "--height" && i + 1 < argc)
        {
            ++i;
            ok = ParseUInt32Arg(argv[i], out.texHeight) && out.texHeight > 0u;
        }
        else if (arg == "--float" && i + 1 < argc)
        {
            ++i;
            ok = ParseFloatArg(argv[i], out.floatInput);
        }
        else if (arg == "--verify-pattern")
        {
            out.verifyPattern = true;
        }
        else if (arg == "--verify-offset" && i + 1 < argc)
        {
            ++i;
            out.verifyOffsetActive = ParseUInt32Arg(argv[i], out.verifyOffset);
            ok                     = out.verifyOffsetActive;
        }
        else if (arg == "--verify-image")
        {
            out.verifyImage = true;
        }
        else if (arg == "--flag" && i + 1 < argc)
        {
            ++i;
            const std::string_view val(argv[i]);
            if (val == "1" || val == "true")
            {
                out.boolInput = true;
            }
            else if (val == "0" || val == "false")
            {
                out.boolInput = false;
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
    if (out.zrlPath.empty())
    {
        ok = false;
    }
    return ok;
}

RHIResourcePtr<RHIShader> LoadComputeShader(RHICommandListExecutor& executor, const std::string& spvPath, std::string_view name)
{
    RHIResourcePtr<RHIShader> shader;
    std::ifstream             input(spvPath, std::ios::binary | std::ios::ate);
    const std::streamoff      size = input ? static_cast<std::streamoff>(input.tellg()) : 0;
    if (size > 0 && size <= 1024 * 1024 && (size % static_cast<std::streamoff>(sizeof(uint32_t))) == 0)
    {
        HeapVector<uint8_t> bytes(static_cast<size_t>(size));
        input.seekg(0);
        if (input.read(reinterpret_cast<char*>(bytes.data()), size))
        {
            RHIShaderCreateInfo info{};
            info.name  = std::string(name);
            info.spirv = MakeRefCountPtr<RHIShaderGroupSPIRV>();
            info.spirv->AppendStageSPIRV(RHIShaderStage::eCompute, {bytes.data(), bytes.size()});
            info.stageFlags.SetFlag(RHIShaderStageFlagBits::eCompute);
            shader = RHIResourcePtr<RHIShader>::Adopt(executor.CreateShader(info));
        }
    }
    if (!shader)
    {
        std::fprintf(stderr, "Failed to load compute shader '%.*s' from %s\n", static_cast<int>(name.size()), name.data(),
                     spvPath.c_str());
    }
    return shader;
}

const char* NodeTypeName(RDGNodeType type)
{
    const char* name = "None";
    switch (type)
    {
        case RDGNodeType::eGraphicsPass: name = "Graphics"; break;
        case RDGNodeType::eComputePass: name = "Compute"; break;
        case RDGNodeType::eTransferPass: name = "Transfer"; break;
        case RDGNodeType::eRayTracingPass: name = "RayTracing"; break;
        default: break;
    }
    return name;
}

void PrintRdgSummary(const RDGDebugSnapshot& capture)
{
    std::printf("[RDG] graph=%s frame=%llu accepted=%s queued=%s passes=%zu groups=%zu deps=%zu\n", capture.graph.c_str(),
                static_cast<unsigned long long>(capture.frame), capture.accepted ? "true" : "false",
                capture.queued ? "true" : "false", capture.passes.size(), capture.groups.size(), capture.dependencies.size());
    for (const RDGDebugPass& pass : capture.passes)
    {
        std::printf("  pass[%d] name=%s feature=%s view=%llu type=%s live=%s queue=%s versions=%zu\n", pass.id,
                    pass.name.c_str(), pass.featureInstance.c_str(), static_cast<unsigned long long>(pass.view),
                    NodeTypeName(pass.type), pass.live ? "true" : "false", RHIQueueName(pass.queue), pass.versions.size());
        for (const RDGVersionAccess& v : pass.versions)
        {
            std::printf("    version res=%d ver=%d writes=%s\n", static_cast<int>(v.resourceId), v.version,
                        v.writes ? "true" : "false");
        }
    }
}

bool VerifyReadbackBuffer(RHIBuffer& readback, uint32_t elementCount, bool checkFormula, uint32_t offset)
{
    bool           ok     = false;
    const uint8_t* mapped = readback.Map();
    if (mapped != nullptr)
    {
        ok                  = true;
        uint32_t mismatches = 0u;
        uint32_t firstVal   = 0u;
        uint32_t midVal     = 0u;
        uint32_t lastVal    = 0u;
        uint64_t fnv        = 14695981039346656037ull;
        for (uint32_t i = 0u; i < elementCount; ++i)
        {
            uint32_t value = 0u;
            std::memcpy(&value, mapped + static_cast<size_t>(i) * sizeof(uint32_t), sizeof(uint32_t));
            if (i == 0u)
            {
                firstVal = value;
            }
            if (i == elementCount / 2u)
            {
                midVal = value;
            }
            if (i + 1u == elementCount)
            {
                lastVal = value;
            }
            fnv ^= static_cast<uint64_t>(value);
            fnv *= 1099511628211ull;

            if (checkFormula)
            {
                const uint32_t expected = 17u * i + 3u + offset;
                if (value != expected)
                {
                    if (mismatches == 0u)
                    {
                        std::fprintf(stderr, "Readback mismatch at element %u: got %u, expected %u\n", i, value, expected);
                    }
                    ++mismatches;
                    ok = false;
                }
            }
        }
        readback.Unmap();
        std::printf("[Readback] count=%u first=%u mid=%u last=%u fnv=0x%016llx mismatches=%u\n", elementCount, firstVal, midVal,
                    lastVal, static_cast<unsigned long long>(fnv), mismatches);
    }
    return ok;
}

bool RunFixedHost(const HostArgs& args)
{
    bool ok = false;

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
        std::printf("[ComputeHost] backend=%.*s device=%s mode=%s async=%s source=%s elements=%u\n",
                    static_cast<int>(executor.GetName().size()), executor.GetName().data(), gpuInfo.deviceName.data(),
                    executor.GetRuntime().thread.IsThreaded() ? "threaded" : "inline", args.asyncOn ? "on" : "off",
                    args.zrlPath.c_str(), args.elementCount);

        const std::string shaderDir(ZRL_COMPUTE_SHADER_DIR);
        struct ShaderEntry
        {
            std::string                  name;
            RHIResourcePtr<RHIShader>    shader;
            zen::zrl::ProgramConstraints constraints;
        };

        zen::zrl::ProgramConstraints writePatternConstraints;
        writePatternConstraints.dispatchDomain = zen::zrl::DispatchDomain::e1D;
        writePatternConstraints.boundsChecked  = false;
        writePatternConstraints.bindings.push_back(
            {"Pattern", zen::zrl::ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});

        zen::zrl::ProgramConstraints writePatternGuardedConstraints;
        writePatternGuardedConstraints.dispatchDomain      = zen::zrl::DispatchDomain::e1D;
        writePatternGuardedConstraints.boundsChecked       = true;
        writePatternGuardedConstraints.elementCountBinding = "Params";
        writePatternGuardedConstraints.bindings.push_back(
            {"Pattern", zen::zrl::ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
        writePatternGuardedConstraints.bindings.push_back(
            {"Params", zen::zrl::ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        zen::zrl::ProgramConstraints addOffsetConstraints;
        addOffsetConstraints.dispatchDomain      = zen::zrl::DispatchDomain::e1D;
        addOffsetConstraints.boundsChecked       = true;
        addOffsetConstraints.elementCountBinding = "Params";
        addOffsetConstraints.bindings.push_back(
            {"InputPattern", zen::zrl::ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
        addOffsetConstraints.bindings.push_back(
            {"OutputPattern", zen::zrl::ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
        addOffsetConstraints.bindings.push_back(
            {"Params", zen::zrl::ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});
        addOffsetConstraints.bindings.push_back(
            {"OffsetParams", zen::zrl::ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        zen::zrl::ProgramConstraints fillImageConstraints;
        fillImageConstraints.dispatchDomain = zen::zrl::DispatchDomain::e2D;
        fillImageConstraints.boundsChecked  = true;
        fillImageConstraints.bindings.push_back(
            {"OutImage", zen::zrl::ProgramValueScalarKind::eAny, 0u, DataFormat::eR8G8B8A8UNORM});
        fillImageConstraints.bindings.push_back(
            {"BiasParams", zen::zrl::ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        HeapVector<ShaderEntry> shaders;
        shaders.push_back({"WritePattern", LoadComputeShader(executor, shaderDir + "/WritePattern.comp.spv", "WritePattern"),
                           std::move(writePatternConstraints)});
        shaders.push_back({"WritePatternGuarded",
                           LoadComputeShader(executor, shaderDir + "/WritePatternGuarded.comp.spv", "WritePatternGuarded"),
                           std::move(writePatternGuardedConstraints)});
        shaders.push_back({"AddOffsetGuarded",
                           LoadComputeShader(executor, shaderDir + "/AddOffsetGuarded.comp.spv", "AddOffsetGuarded"),
                           std::move(addOffsetConstraints)});
        shaders.push_back({"FillImageGuarded",
                           LoadComputeShader(executor, shaderDir + "/FillImageGuarded.comp.spv", "FillImageGuarded"),
                           std::move(fillImageConstraints)});

        bool shadersOk = context.IsValid();
        for (const ShaderEntry& entry : shaders)
        {
            shadersOk = shadersOk && static_cast<bool>(entry.shader);
        }

        if (shadersOk)
        {
            // Register fixed host types and contracts (zero hardcoded pass/feature names!)
            RenderFeatureRegistry hostRegistry;
            bool regOk = hostRegistry.RegisterHost<RHIResourcePtr<RHIBuffer>>("ReadbackBuffer")
                      && hostRegistry.RegisterHost<RHIBuffer*>("RawBuffer")
                      && hostRegistry.RegisterHost<RHITexture*>("RawTexture") && hostRegistry.RegisterHost<Color>("Color")
                      && rc::features::RegisterCopyTexture(hostRegistry) && rc::features::RegisterTextureInput(hostRegistry);

            zen::zrl::CompileOptions compileOpts;
            compileOpts.entryPipeline                = args.entryPipeline;
            compileOpts.importRoots                  = args.importRoots;
            compileOpts.host.deviceLimits            = zen::zrl::DeviceLimits::FromGPUInfo(gpuInfo);
            compileOpts.host.requireProgramContracts = true;
            compileOpts.host.queryGpuInfo            = [&gpuInfo]() -> const RHIGPUInfo* {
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
                    std::printf("[Compile] pipeline=%s authoredFeatures=%zu programs=%zu\n", compiled.entryPipelineName.c_str(),
                                compiled.authoredFeatures.size(), compiled.requiredPrograms.size());

                    // Dynamically allocate & bind inputs based strictly on compiled pipeline inputs.
                    const uint64_t      bufBytes = static_cast<uint64_t>(args.elementCount) * sizeof(uint32_t);
                    RHIBufferCreateInfo rbDesc{};
                    rbDesc.allocateType = RHIBufferAllocateType::eCPURead;
                    rbDesc.size         = bufBytes;
                    rbDesc.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);
                    Buffer readback = Buffer::Adopt(executor.CreateBuffer(rbDesc));

                    if (readback)
                    {
                        uint8_t* ptr = readback->Map();
                        if (ptr != nullptr)
                        {
                            for (uint32_t i = 0u; i < args.elementCount; ++i)
                            {
                                std::memcpy(ptr + static_cast<size_t>(i) * sizeof(uint32_t), &kSentinelWord, sizeof(uint32_t));
                            }
                            readback->Unmap();
                        }
                    }

                    RHIBufferCreateInfo upDesc{};
                    upDesc.allocateType = RHIBufferAllocateType::eCPUWriteGPURead;
                    upDesc.size         = bufBytes;
                    upDesc.usageFlags.SetFlags(RHIBufferUsageFlagBits::eTransferSrcBuffer,
                                               RHIBufferUsageFlagBits::eStorageBuffer);
                    Buffer     upload = Buffer::Adopt(executor.CreateBuffer(upDesc));
                    RHIBuffer* rawBuf = upload.Get();

                    RHITextureCreateInfo texDesc{};
                    texDesc.type   = RHITextureType::e2D;
                    texDesc.format = DataFormat::eR8G8B8A8UNORM;
                    texDesc.width  = args.texWidth;
                    texDesc.height = args.texHeight;
                    texDesc.usageFlags.SetFlags(RHITextureUsageFlagBits::eTransferSrc, RHITextureUsageFlagBits::eTransferDst,
                                                RHITextureUsageFlagBits::eStorage, RHITextureUsageFlagBits::eSampled);
                    Image       targetImage = Image::Adopt(executor.CreateTexture(texDesc));
                    RHITexture* rawTex      = targetImage.Get();
                    uint32_t    countInput  = args.elementCount;
                    float       floatInput  = args.floatInput;
                    bool        boolInput   = args.boolInput;
                    Color       colorInput{1.0f, 0.0f, 0.0f, 1.0f};

                    HeapVector<RenderInput> boundInputs;
                    bool                    boundReadback = false;
                    bool                    inputsOk      = static_cast<bool>(readback) && static_cast<bool>(targetImage);

                    for (const RenderPort& port : compiled.candidate.inputs)
                    {
                        if (port.type == std::type_index(typeid(RHIResourcePtr<RHIBuffer>)))
                        {
                            boundInputs.push_back(RenderInput::Bind(port.name, readback));
                            boundReadback = true;
                        }
                        else if (port.type == std::type_index(typeid(RHIBuffer*)))
                        {
                            boundInputs.push_back(RenderInput::Bind(port.name, rawBuf));
                        }
                        else if (port.type == std::type_index(typeid(uint32_t)))
                        {
                            boundInputs.push_back(RenderInput::Bind(port.name, countInput));
                        }
                        else if (port.type == std::type_index(typeid(float)))
                        {
                            boundInputs.push_back(RenderInput::Bind(port.name, floatInput));
                        }
                        else if (port.type == std::type_index(typeid(bool)))
                        {
                            boundInputs.push_back(RenderInput::Bind(port.name, boolInput));
                        }
                        else if (port.type == std::type_index(typeid(RHIResourcePtr<RHITexture>)))
                        {
                            boundInputs.push_back(RenderInput::Bind(port.name, targetImage));
                        }
                        else if (port.type == std::type_index(typeid(RHITexture*)))
                        {
                            boundInputs.push_back(RenderInput::Bind(port.name, rawTex));
                        }
                        else if (port.type == std::type_index(typeid(Color)))
                        {
                            boundInputs.push_back(RenderInput::Bind(port.name, colorInput));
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
                                PrintRdgSummary(capture);
                                if (boundReadback)
                                {
                                    const bool     checkFormula = args.verifyPattern || args.verifyOffsetActive;
                                    const uint32_t offset       = args.verifyOffsetActive ? args.verifyOffset : 0u;
                                    ok = VerifyReadbackBuffer(*readback, args.elementCount, checkFormula, offset);
                                }
                                else
                                {
                                    ok = true;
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
