#include "ZenRenderLang/Compiler.h"
#include <ZenRender/Features/CopyTexture.h>
#include <ZenRender/RDG/RDGDebugSnapshot.h>
#include <ZenRender/Renderer/Renderer.h>
#include <ZenRHI/RHICommandListExecutor.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <Windows.h>
#endif

namespace
{
using namespace zen;
using namespace zen::rc;
using namespace zen::zrl;
using Image                      = RHIResourcePtr<RHITexture>;
using Buffer                     = RHIResourcePtr<RHIBuffer>;

constexpr uint32_t kSentinelWord = 0xCAFEBABEu;

bool Expect(bool condition, const char* description)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAILED: %s\n", description);
    }
    return condition;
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

void LogRdgSnapshot(const char* label, const RDGDebugSnapshot& capture)
{
    std::printf("[RDG:%s] graph=%s frame=%llu accepted=%s queued=%s passes=%zu groups=%zu deps=%zu\n", label,
                capture.graph.c_str(), static_cast<unsigned long long>(capture.frame), capture.accepted ? "true" : "false",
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
    return shader;
}

Buffer CreateReadbackBuffer(RHICommandListExecutor& executor, uint32_t elementCount, uint32_t fillWord)
{
    RHIBufferCreateInfo desc{};
    desc.allocateType = RHIBufferAllocateType::eCPURead;
    desc.size         = static_cast<uint64_t>(elementCount) * sizeof(uint32_t);
    desc.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);
    Buffer buf = Buffer::Adopt(executor.CreateBuffer(desc));
    if (buf)
    {
        uint8_t* ptr = buf->Map();
        if (ptr != nullptr)
        {
            for (uint32_t i = 0u; i < elementCount; ++i)
            {
                std::memcpy(ptr + static_cast<size_t>(i) * sizeof(uint32_t), &fillWord, sizeof(uint32_t));
            }
            buf->Unmap();
        }
    }
    return buf;
}

bool VerifyBufferExactFormula(RHIBuffer& buf, uint32_t elementCount, uint32_t offset, const char* label)
{
    bool           ok     = false;
    const uint8_t* mapped = buf.Map();
    if (mapped != nullptr)
    {
        ok                  = true;
        uint32_t mismatches = 0u;
        uint32_t firstBad   = 0u;
        uint32_t firstGot   = 0u;
        uint32_t firstExp   = 0u;
        for (uint32_t i = 0u; i < elementCount; ++i)
        {
            uint32_t val = 0u;
            std::memcpy(&val, mapped + static_cast<size_t>(i) * sizeof(uint32_t), sizeof(uint32_t));
            const uint32_t exp = 17u * i + 3u + offset;
            if (val != exp)
            {
                if (mismatches == 0u)
                {
                    firstBad = i;
                    firstGot = val;
                    firstExp = exp;
                }
                ++mismatches;
                ok = false;
            }
        }
        buf.Unmap();
        std::printf("[Verify:%s] elements=%u offset=%u mismatches=%u\n", label, elementCount, offset, mismatches);
        if (!ok)
        {
            std::fprintf(stderr, "FAILED [%s]: element %u was %u, expected %u\n", label, firstBad, firstGot, firstExp);
        }
    }
    return ok;
}

bool VerifyBufferAllEqualWord(RHIBuffer& buf, uint32_t elementCount, uint32_t expectedWord)
{
    bool           ok     = false;
    const uint8_t* mapped = buf.Map();
    if (mapped != nullptr)
    {
        ok = true;
        for (uint32_t i = 0u; i < elementCount; ++i)
        {
            uint32_t val = 0u;
            std::memcpy(&val, mapped + static_cast<size_t>(i) * sizeof(uint32_t), sizeof(uint32_t));
            if (val != expectedWord)
            {
                ok = false;
                break;
            }
        }
        buf.Unmap();
    }
    return ok;
}

bool ReadbackTextureRgba8(RHICommandListExecutor& executor,
                          RDGContext&             context,
                          RHITexture*             texture,
                          uint32_t                width,
                          uint32_t                height,
                          HeapVector<uint8_t>&    outPixels)
{
    bool           ok    = false;
    const uint64_t bytes = static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4u;
    outPixels.resize(static_cast<size_t>(bytes));

    RHIBufferCreateInfo stagingDesc{};
    stagingDesc.allocateType = RHIBufferAllocateType::eCPURead;
    stagingDesc.size         = bytes;
    stagingDesc.usageFlags.SetFlag(RHIBufferUsageFlagBits::eTransferDstBuffer);
    const Buffer staging = Buffer::Adopt(executor.CreateBuffer(stagingDesc));

    if (texture != nullptr && staging)
    {
        IRHICommandContext* cmdCtx = executor.GetCommandContext(RHICommandContextType::eGraphics);
        RHICommandListPtr   list(RHICommandList::Create(cmdCtx));
        if (list)
        {
            RHITextureTransition toSrc{};
            toSrc.pTexture         = texture;
            toSrc.oldUsage         = RHITextureUsage::eTransferDst;
            toSrc.newUsage         = RHITextureUsage::eTransferSrc;
            toSrc.oldAccessMode    = RHIAccessMode::eReadWrite;
            toSrc.newAccessMode    = RHIAccessMode::eRead;
            toSrc.subResourceRange = RHITextureSubresourceRange::Color();
            list->AddTransitions(RHIFlags<RHIPipelineStageFlagBits>(RHIPipelineStageFlagBits::eTransfer),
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
                    std::memcpy(outPixels.data(), mapped, static_cast<size_t>(bytes));
                    staging->Unmap();
                    ok = true;
                }
            }
            context.InvalidateExternalState(texture);
        }
    }
    return ok;
}

#ifdef _WIN32
bool RunProcessCapture(const std::string& commandLine, int& outExitCode, std::string& outCombined)
{
    bool launched = false;
    outExitCode   = -1;
    outCombined.clear();

    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe   = nullptr;
    HANDLE writePipe  = nullptr;
    if (CreatePipe(&readPipe, &writePipe, &sa, 0) != 0)
    {
        SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOA si{};
        si.cb         = sizeof(si);
        si.dwFlags    = STARTF_USESTDHANDLES;
        si.hStdOutput = writePipe;
        si.hStdError  = writePipe;
        si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi{};
        std::string         mutableCmd = commandLine;
        if (CreateProcessA(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)
            != 0)
        {
            CloseHandle(writePipe);
            writePipe = nullptr;

            char  buffer[1024];
            DWORD bytesRead = 0u;
            while (ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr) != 0 && bytesRead > 0u)
            {
                outCombined.append(buffer, bytesRead);
            }
            WaitForSingleObject(pi.hProcess, 60000);
            DWORD code = 1u;
            GetExitCodeProcess(pi.hProcess, &code);
            outExitCode = static_cast<int>(code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            launched = true;
        }
        if (writePipe != nullptr)
        {
            CloseHandle(writePipe);
        }
        CloseHandle(readPipe);
    }
    return launched;
}
#endif

struct GpuShaderBundle
{
    RHIResourcePtr<RHIShader> writePattern;
    RHIResourcePtr<RHIShader> writePatternGuarded;
    RHIResourcePtr<RHIShader> addOffsetGuarded;
    RHIResourcePtr<RHIShader> fillImageGuarded;
};

CompileOptions BuildGpuCompileOptions(const GpuShaderBundle& shaders, const RHIGPUInfo& gpuInfo, bool includeOfflineContracts)
{
    CompileOptions opts;
    opts.host.deviceLimits            = DeviceLimits::FromGPUInfo(gpuInfo);
    opts.host.requireProgramContracts = includeOfflineContracts;
    opts.host.queryGpuInfo            = [&gpuInfo]() -> const RHIGPUInfo* {
        return &gpuInfo;
    };
    opts.host.resolveShader = [&shaders](NameID name) -> RHIShader* {
        RHIShader*             found = nullptr;
        const std::string_view sv(name.CStr());
        if (sv == "WritePattern")
        {
            found = shaders.writePattern.Get();
        }
        else if (sv == "WritePatternGuarded")
        {
            found = shaders.writePatternGuarded.Get();
        }
        else if (sv == "AddOffsetGuarded")
        {
            found = shaders.addOffsetGuarded.Get();
        }
        else if (sv == "FillImageGuarded")
        {
            found = shaders.fillImageGuarded.Get();
        }
        return found;
    };

    if (includeOfflineContracts)
    {
        ProgramConstraints wpC;
        wpC.dispatchDomain = DispatchDomain::e1D;
        wpC.boundsChecked  = false;
        wpC.bindings.push_back({"Pattern", ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});

        ProgramConstraints wpgC;
        wpgC.dispatchDomain      = DispatchDomain::e1D;
        wpgC.boundsChecked       = true;
        wpgC.elementCountBinding = "Params";
        wpgC.bindings.push_back({"Pattern", ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
        wpgC.bindings.push_back({"Params", ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        ProgramConstraints aoC;
        aoC.dispatchDomain      = DispatchDomain::e1D;
        aoC.boundsChecked       = true;
        aoC.elementCountBinding = "Params";
        aoC.bindings.push_back({"InputPattern", ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
        aoC.bindings.push_back({"OutputPattern", ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
        aoC.bindings.push_back({"Params", ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});
        aoC.bindings.push_back({"OffsetParams", ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        ProgramConstraints fiC;
        fiC.dispatchDomain = DispatchDomain::e2D;
        fiC.boundsChecked  = true;
        fiC.bindings.push_back({"OutImage", ProgramValueScalarKind::eAny, 0u, DataFormat::eR8G8B8A8UNORM});
        fiC.bindings.push_back({"BiasParams", ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

        ProgramContract c1;
        ProgramContract c2;
        ProgramContract c3;
        ProgramContract c4;
        ExtractProgramContractFromShader("WritePattern", *shaders.writePattern, wpC, c1);
        ExtractProgramContractFromShader("WritePatternGuarded", *shaders.writePatternGuarded, wpgC, c2);
        ExtractProgramContractFromShader("AddOffsetGuarded", *shaders.addOffsetGuarded, aoC, c3);
        ExtractProgramContractFromShader("FillImageGuarded", *shaders.fillImageGuarded, fiC, c4);
        opts.host.programs.push_back(std::move(c1));
        opts.host.programs.push_back(std::move(c2));
        opts.host.programs.push_back(std::move(c3));
        opts.host.programs.push_back(std::move(c4));
    }
    return opts;
}

bool RunM4GpuSuite(RHIExecutionMode requestedMode, bool requestedAsync)
{
    bool ok = false;

    RHIDeviceDesc deviceDesc;
    deviceDesc.SetValidationMode(RHIValidationMode::eRequested);
    RHIResult<DynamicRHI*> backend = CreateRHIChecked(deviceDesc);
    if (!backend)
    {
        std::fprintf(stderr, "FAILED: CreateRHIChecked failed\n");
    }
    else
    {
        RHICommandListExecutor executor(backend.GetValue(), requestedMode);
        RDGContextOptions      ctxOpts;
        ctxOpts.asyncCompute = requestedAsync;
        RDGContext context(executor, ctxOpts);

        const RHIGPUInfo& gpuInfo        = executor.QueryGPUInfo();
        const bool        wantThreaded   = requestedMode == RHIExecutionMode::eThreaded;
        const bool        actualThreaded = executor.GetRuntime().thread.IsThreaded();
        std::printf("[M4-GPU] backend=%.*s device=%s mode=%s async=%s (status=%s)\n",
                    static_cast<int>(executor.GetName().size()), executor.GetName().data(), gpuInfo.deviceName.data(),
                    actualThreaded ? "threaded" : "inline", requestedAsync ? "on" : "off",
                    AsyncStatusName(context.GetAsyncComputeStatus()));

        const std::string shaderDir(ZRL_COMPUTE_SHADER_DIR);
        GpuShaderBundle   shaders;
        shaders.writePattern = LoadComputeShader(executor, shaderDir + "/WritePattern.comp.spv", "WritePattern");
        shaders.writePatternGuarded =
            LoadComputeShader(executor, shaderDir + "/WritePatternGuarded.comp.spv", "WritePatternGuarded");
        shaders.addOffsetGuarded = LoadComputeShader(executor, shaderDir + "/AddOffsetGuarded.comp.spv", "AddOffsetGuarded");
        shaders.fillImageGuarded = LoadComputeShader(executor, shaderDir + "/FillImageGuarded.comp.spv", "FillImageGuarded");

        RenderFeatureRegistry hostRegistry;
        ok = Expect(context.IsValid() && actualThreaded == wantThreaded, "RDGContext valid and matches threading mode")
          && Expect(static_cast<bool>(shaders.writePattern) && static_cast<bool>(shaders.writePatternGuarded)
                        && static_cast<bool>(shaders.addOffsetGuarded) && static_cast<bool>(shaders.fillImageGuarded),
                    "Loaded all M4 compute SPIR-V shaders")
          && Expect(hostRegistry.RegisterHost<RHIResourcePtr<RHIBuffer>>("ReadbackBuffer")
                        && hostRegistry.RegisterHost<RHIBuffer*>("RawBuffer") && rc::features::RegisterCopyTexture(hostRegistry)
                        && rc::features::RegisterTextureInput(hostRegistry),
                    "Registered ReadbackBuffer host type");

        const CompileOptions gpuOpts = BuildGpuCompileOptions(shaders, gpuInfo, true);
        Compiler             compiler;
        uint64_t             frameNum = 1u;

        // 1. Reproduce ComputeReadback (4*64 = 256) importing PatternReadback from Examples/Spec/04_two_pass_effect.zrl
        if (ok)
        {
            const std::string   crPath = ZRL_SOURCE_DIR "/Examples/ComputeHost/ComputeReadback.zrl";
            const CompileResult cr     = compiler.CompileFile(crPath, hostRegistry, {}, gpuOpts);
            ok                         = Expect(cr.Succeeded() && cr.entryPipelineName == "ComputeReadback",
                                                "1. Compiled ComputeReadback.zrl importing Spec/04 PatternReadback");
            if (ok)
            {
                Buffer   readback = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                Renderer renderer(context);
                ok = Expect(static_cast<bool>(readback) && renderer.Configure(cr.candidate) && renderer.AddView(1u),
                            "Configured Renderer for ComputeReadback");
                if (ok)
                {
                    const RenderInput inputs[]{RenderInput::Bind("readback", readback)};
                    RDGDebugSnapshot  capture;
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub = renderer.Render(1u, inputs, nullptr, {.capture = &capture});
                    executor.EndFrame();

                    ok = Expect(sub.IsSubmitted() && context.WaitForCompletion(sub), "ComputeReadback GPU submission completed")
                      && Expect(capture.passes.size() == 2u, "RDG captured exactly 2 passes (Compute + Transfer)")
                      && Expect(capture.passes[0].type == RDGNodeType::eComputePass && capture.passes[0].live
                                    && capture.passes[0].featureInstance == "Readback" && capture.passes[0].view == 1u,
                                "Pass 0 is live Compute pass in Readback view 1")
                      && Expect(capture.passes[1].type == RDGNodeType::eTransferPass && capture.passes[1].live
                                    && capture.passes[1].featureInstance == "Readback" && capture.passes[1].view == 1u,
                                "Pass 1 is live Transfer pass in Readback view 1")
                      && Expect(!capture.passes[0].versions.empty() && capture.passes[0].versions[0].writes
                                    && capture.passes[0].versions[0].version > 0,
                                "Pass 0 writes explicit version > 0")
                      && Expect(capture.passes[1].versions.size() == 2u,
                                "Pass 1 reads transient version and writes imported version")
                      && VerifyBufferExactFormula(*readback, 256u, 0u, "ComputeReadback_256");
                    LogRdgSnapshot("ComputeReadback_256", capture);
                }
            }
        }

        // 2. Native C++ RenderPipeline calling imported ZRL feature directly via candidate registry!
        if (ok)
        {
            const CompileResult lib = compiler.CompileFeatureLibraryFile(ZRL_SOURCE_DIR "/Examples/Spec/04_two_pass_effect.zrl",
                                                                         hostRegistry, gpuOpts);
            // Note: Spec/04 also contains ComputeToFullscreenRaster (M5 raster), so CompileFeatureLibrary on Spec/04 rejects
            // the M5 raster feature; test CompileFeatureLibrary on a pure M4 compute+transfer library file instead!
            const std::string   m4LibSrc = R"(
                feature NativeCallablePattern {
                    input readback: ReadbackBuffer;
                    output data: buffer;
                    transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                    import dst = buffer(readback, contents: undefined);
                    version tmpW = next(tmp);
                    version dstW = next(dst);
                    pass Gen: compute {
                        program: "WritePattern";
                        allow_culling;
                        bind storage_buffer("Pattern") = tmpW full_write;
                        dispatch(4, 1, 1) workgroup(64, 1, 1);
                    }
                    pass Copy: transfer {
                        copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024);
                    }
                    output data = dstW;
                }
            )";
            const CompileResult m4Lib    = compiler.CompileFeatureLibrary({"m4_lib.zrl", m4LibSrc}, hostRegistry, gpuOpts);
            ok = Expect(!lib.Succeeded(),
                        "Spec/04 full library compile rejects unregistered raster programs under compute-only contract")
              && Expect(m4Lib.Succeeded() && m4Lib.candidate.registry.Find("NativeCallablePattern") != nullptr,
                        "2. Compiled M4 feature library into candidate registry");
            if (ok)
            {
                RenderPipeline     nativeGraph;
                const RenderSource rbSrc = nativeGraph.AddInput<RHIResourcePtr<RHIBuffer>>("readback");
                nativeGraph.steps.push_back(
                    RenderStep{"NativeCall", "NativeCallablePattern", {{"readback", rbSrc}}, {}, {}, {}, false});
                nativeGraph.results.push_back(RenderSource{"NativeCall", "data"});

                Buffer   readback = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                Renderer renderer(context);
                ok = Expect(renderer.Configure(nativeGraph, m4Lib.candidate.registry) && renderer.AddView(2u),
                            "Configured native C++ RenderPipeline using compiled ZRL candidate registry");
                if (ok)
                {
                    const RenderInput inputs[]{RenderInput::Bind("readback", readback)};
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub = renderer.Render(2u, inputs);
                    executor.EndFrame();
                    ok = Expect(sub.IsSubmitted() && context.WaitForCompletion(sub),
                                "Native graph calling ZRL feature completed")
                      && VerifyBufferExactFormula(*readback, 256u, 0u, "NativeCallZrl_256");
                }
            }
        }

        // 3. Guarded odd-size fixture (WritePatternGuarded with odd sizes 1, 65, 133) + dynamic effect swap (AddOffsetGuarded)
        if (ok)
        {
            const std::string   oddPath = ZRL_SOURCE_DIR "/Examples/ComputeHost/GuardedOddReadback.zrl";
            const CompileResult oddRes  = compiler.CompileFile(oddPath, hostRegistry, {}, gpuOpts);
            if (!oddRes.Succeeded())
            {
                for (const Diagnostic& d : oddRes.diagnostics)
                {
                    std::fprintf(stderr, "  oddRes diag: %s\n", FormatDiagnostic(d).c_str());
                }
            }
            ok = Expect(oddRes.Succeeded(), "3. Compiled GuardedOddReadback.zrl");
            if (ok)
            {
                Renderer renderer(context);
                ok                                     = Expect(renderer.Configure(oddRes.candidate) && renderer.AddView(3u),
                                                                "Configured Renderer for GuardedOddReadback");

                const std::array<uint32_t, 3> oddSizes = {1u, 65u, 133u};
                for (const uint32_t oddCount : oddSizes)
                {
                    if (!ok)
                    {
                        break;
                    }
                    Buffer            readback = CreateReadbackBuffer(executor, oddCount, kSentinelWord);
                    uint32_t          countVal = oddCount;
                    const RenderInput inputs[]{RenderInput::Bind("readback", readback), RenderInput::Bind("count", countVal)};
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub = renderer.Render(3u, inputs);
                    executor.EndFrame();
                    const std::string label = "GuardedOdd_" + std::to_string(oddCount);
                    ok = Expect(sub.IsSubmitted() && context.WaitForCompletion(sub), "Guarded odd-size GPU run completed")
                      && VerifyBufferExactFormula(*readback, oddCount, 0u, label.c_str());
                }

                // Swap to a 2-pass multi-feature effect (compute producer -> transient pin -> offset compute -> transfer) on same renderer!
                if (ok)
                {
                    const std::string   twoPassSrc = R"(
                        feature GenGuarded {
                            input count: uint32;
                            output raw: buffer;
                            transient buf: buffer { size: count * 4; usage: [StorageBuffer]; };
                            version bufW = next(buf);
                            pass Gen: compute {
                                program: "WritePatternGuarded";
                                allow_culling;
                                bind storage_buffer("Pattern") = bufW full_write;
                                bind value("Params")           = count;
                                dispatch(ceil_div(count, 64), 1, 1) workgroup(64, 1, 1);
                            }
                            output raw = bufW;
                        }
                        feature OffsetAndCopy {
                            input src: buffer;
                            input count: uint32;
                            input readback: ReadbackBuffer;
                            output finalBuf: buffer;
                            setting delta: uint32 = 100 range 0 .. 1000;
                            transient shifted: buffer { size: count * 4; usage: [StorageBuffer, TransferSrcBuffer]; };
                            import dst = buffer(readback, contents: undefined);
                            version shiftedW = next(shifted);
                            version dstW = next(dst);
                            pass Shift: compute {
                                program: "AddOffsetGuarded";
                                allow_culling;
                                bind storage_buffer("InputPattern")  = src;
                                bind storage_buffer("OutputPattern") = shiftedW full_write;
                                bind value("Params")                 = count;
                                bind value("OffsetParams")           = setting.delta;
                                dispatch(ceil_div(count, 64), 1, 1) workgroup(64, 1, 1);
                            }
                            pass CopyOut: transfer {
                                copy_buffer(shiftedW -> dstW, src_offset: 0, dst_offset: 0, size: count * 4);
                            }
                            output finalBuf = dstW;
                        }
                        pipeline SwappedMultiPass {
                            input readback: ReadbackBuffer;
                            input count: uint32;
                            step Producer: GenGuarded { count = count; }
                            step Consumer: OffsetAndCopy {
                                src      = Producer.raw;
                                count    = count;
                                readback = readback;
                                setting delta = 100;
                            }
                            result Consumer.finalBuf;
                        }
                    )";
                    const CompileResult swapped    = compiler.Compile({"swapped.zrl", twoPassSrc}, hostRegistry, {}, gpuOpts);
                    ok = Expect(swapped.Succeeded() && renderer.Configure(swapped.candidate),
                                "Reconfigured same Renderer with multi-feature logical-pin + scalar-uniform effect");
                    if (ok)
                    {
                        uint32_t          oddCount = 133u;
                        Buffer            readback = CreateReadbackBuffer(executor, oddCount, kSentinelWord);
                        const RenderInput inputs[]{RenderInput::Bind("readback", readback),
                                                   RenderInput::Bind("count", oddCount)};
                        RDGDebugSnapshot  capture;
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(3u, inputs, nullptr, {.capture = &capture});
                        executor.EndFrame();
                        ok = Expect(sub.IsSubmitted() && context.WaitForCompletion(sub),
                                    "Swapped multi-feature GPU run completed")
                          && Expect(capture.passes.size() == 3u, "Captured 3 live passes (Gen + Shift + CopyOut)")
                          && VerifyBufferExactFormula(*readback, oddCount, 100u, "SwappedOdd_133_Plus100");
                        LogRdgSnapshot("SwappedOdd_133_Plus100", capture);
                    }
                }
            }
        }

        // 3b. Reconfigure same Renderer with IDENTICAL schema (same feature/pass/pin/resource/setting names)
        //     but CHANGED literal expression in pass body: must execute new work, never reuse stale feature!
        if (ok)
        {
            const std::string baseSchemaPrefix = R"(
                feature SameSchemaOffset {
                    input readback: ReadbackBuffer;
                    input count: uint32;
                    output data: buffer;
                    transient rawBuf: buffer { size: count * 4; usage: [StorageBuffer]; };
                    transient outBuf: buffer { size: count * 4; usage: [StorageBuffer, TransferSrcBuffer]; };
                    import dst = buffer(readback, contents: undefined);
                    version rawW = next(rawBuf);
                    version outW = next(outBuf);
                    version dstW = next(dst);
                    pass Gen: compute {
                        program: "WritePatternGuarded";
                        allow_culling;
                        bind storage_buffer("Pattern") = rawW full_write;
                        bind value("Params")           = count;
                        dispatch(ceil_div(count, 64), 1, 1) workgroup(64, 1, 1);
                    }
                    pass Shift: compute {
                        program: "AddOffsetGuarded";
                        allow_culling;
                        bind storage_buffer("InputPattern")  = rawW;
                        bind storage_buffer("OutputPattern") = outW full_write;
                        bind value("Params")                 = count;
                        bind value("OffsetParams")           = )";
            const std::string baseSchemaSuffix = R"(;
                        dispatch(ceil_div(count, 64), 1, 1) workgroup(64, 1, 1);
                    }
                    pass CopyOut: transfer {
                        copy_buffer(outW -> dstW, src_offset: 0, dst_offset: 0, size: count * 4);
                    }
                    output data = dstW;
                }
                pipeline SameSchemaPipe {
                    input readback: ReadbackBuffer;
                    input count: uint32;
                    step Run: SameSchemaOffset { readback = readback; count = count; }
                    result Run.data;
                }
            )";

            const CompileResult v1 =
                compiler.Compile({"same_schema_v1.zrl", baseSchemaPrefix + "10" + baseSchemaSuffix}, hostRegistry, {}, gpuOpts);
            const CompileResult v2 =
                compiler.Compile({"same_schema_v2.zrl", baseSchemaPrefix + "77" + baseSchemaSuffix}, hostRegistry, {}, gpuOpts);
            const RenderFeatureType* ft1 = v1.Succeeded() ? v1.candidate.registry.Find("SameSchemaOffset") : nullptr;
            const RenderFeatureType* ft2 = v2.Succeeded() ? v2.candidate.registry.Find("SameSchemaOffset") : nullptr;
            ok = Expect(v1.Succeeded() && v2.Succeeded() && ft1 != nullptr && ft2 != nullptr && ft1->historyKey.IsNone()
                            && ft2->historyKey.IsNone(),
                        "3b. Same-schema authored features compile with empty historyKey");
            if (ok)
            {
                Renderer renderer(context);
                ok = Expect(renderer.Configure(v1.candidate) && renderer.AddView(35u),
                            "3b. Configured Renderer with same-schema v1 (+10)");
                if (ok)
                {
                    uint32_t          n   = 133u;
                    Buffer            rb1 = CreateReadbackBuffer(executor, n, kSentinelWord);
                    const RenderInput in1[]{RenderInput::Bind("readback", rb1), RenderInput::Bind("count", n)};
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub1 = renderer.Render(35u, in1);
                    executor.EndFrame();
                    ok = Expect(sub1.IsSubmitted() && context.WaitForCompletion(sub1), "3b. Same-schema v1 completed")
                      && VerifyBufferExactFormula(*rb1, n, 10u, "SameSchema_V1_Plus10");
                }
                if (ok)
                {
                    ok = Expect(renderer.Configure(v2.candidate),
                                "3b. Reconfigured SAME Renderer with identical schema, changed expression (+77)");
                }
                if (ok)
                {
                    uint32_t          n   = 133u;
                    Buffer            rb2 = CreateReadbackBuffer(executor, n, kSentinelWord);
                    const RenderInput in2[]{RenderInput::Bind("readback", rb2), RenderInput::Bind("count", n)};
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub2 = renderer.Render(35u, in2);
                    executor.EndFrame();
                    ok = Expect(sub2.IsSubmitted() && context.WaitForCompletion(sub2), "3b. Same-schema v2 completed")
                      && VerifyBufferExactFormula(*rb2, n, 77u, "SameSchema_V2_Plus77");
                }
            }
        }

        // 4. Actual image import + transient texture + storage_image + copy_texture on odd 19x13 RGBA8 target
        if (ok)
        {
            const std::string   imgSrc = R"(
                feature FillAndCopyImage {
                    input target: image;
                    output outTex: texture;
                    setting bias: uint32 = 77 range 0 .. 255;
                    import dst = texture(target, contents: undefined);
                    transient tmp: texture {
                        format: dst.format;
                        extent: (dst.width, dst.height);
                        usage: [Storage, TransferSrc];
                    };
                    version tmpW = next(tmp);
                    version dstW = next(dst);
                    pass Fill: compute {
                        program: "FillImageGuarded";
                        allow_culling;
                        bind storage_image("OutImage") = tmpW full_write;
                        bind value("BiasParams")       = setting.bias;
                        dispatch(ceil_div(dst.width, 8), ceil_div(dst.height, 8), 1) workgroup(8, 8, 1);
                    }
                    pass CopyTex: transfer {
                        copy_texture(tmpW -> dstW);
                    }
                    output outTex = dstW;
                }
                pipeline ImagePipe {
                    input target: image;
                    step Img: FillAndCopyImage { target = target; }
                    result Img.outTex;
                }
            )";
            const CompileResult imgRes = compiler.Compile({"img_copy.zrl", imgSrc}, hostRegistry, {}, gpuOpts);
            ok = Expect(imgRes.Succeeded(), "4. Compiled FillAndCopyImage (storage_image + copy_texture)");
            if (ok)
            {
                constexpr uint32_t   w = 19u;
                constexpr uint32_t   h = 13u;
                RHITextureCreateInfo td{};
                td.type   = RHITextureType::e2D;
                td.format = DataFormat::eR8G8B8A8UNORM;
                td.width  = w;
                td.height = h;
                td.usageFlags.SetFlags(RHITextureUsageFlagBits::eTransferSrc, RHITextureUsageFlagBits::eTransferDst);
                Image    targetTex = Image::Adopt(executor.CreateTexture(td));
                Renderer renderer(context);
                ok = Expect(static_cast<bool>(targetTex) && renderer.Configure(imgRes.candidate) && renderer.AddView(4u),
                            "Configured Renderer for 19x13 image compute + copy_texture");
                if (ok)
                {
                    const RenderInput inputs[]{RenderInput::Bind("target", targetTex)};
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub = renderer.Render(4u, inputs);
                    executor.EndFrame();

                    HeapVector<uint8_t> pixels;
                    ok = Expect(sub.IsSubmitted() && context.WaitForCompletion(sub), "Image compute + copy_texture completed")
                      && Expect(ReadbackTextureRgba8(executor, context, targetTex.Get(), w, h, pixels),
                                "Read back 19x13 RGBA8 texture");
                    if (ok)
                    {
                        uint32_t badPx = 0u;
                        for (uint32_t y = 0u; y < h; ++y)
                        {
                            for (uint32_t x = 0u; x < w; ++x)
                            {
                                const size_t base = (static_cast<size_t>(y) * w + x) * 4u;
                                if (pixels[base + 0u] != static_cast<uint8_t>(x) || pixels[base + 1u] != static_cast<uint8_t>(y)
                                    || pixels[base + 2u] != 77u || pixels[base + 3u] != 255u)
                                {
                                    ++badPx;
                                }
                            }
                        }
                        std::printf("[Verify:Image_19x13] pixels=%u mismatches=%u\n", w * h, badPx);
                        ok = Expect(badPx == 0u, "All 19x13 RGBA8 pixels match FillImageGuarded + copy_texture");
                    }
                }
            }
        }

        // 5. Valid partial copy_buffer onto previously written version (version1 full write, version2 partial patch!)
        if (ok)
        {
            const std::string   patchSrc = R"(
                feature FullThenPartialPatch {
                    input readback: ReadbackBuffer;
                    output data: buffer;
                    transient baseBuf: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                    transient shiftedBuf: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                    import dst = buffer(readback, contents: undefined);
                    version baseW = next(baseBuf);
                    version shiftedW = next(shiftedBuf);
                    version dstV1 = next(dst);
                    version dstV2 = next(dstV1);
                    pass GenBase: compute {
                        program: "WritePattern";
                        allow_culling;
                        bind storage_buffer("Pattern") = baseW full_write;
                        dispatch(4, 1, 1) workgroup(64, 1, 1);
                    }
                    pass GenShift: compute {
                        program: "AddOffsetGuarded";
                        allow_culling;
                        bind storage_buffer("InputPattern")  = baseW;
                        bind storage_buffer("OutputPattern") = shiftedW full_write;
                        bind value("Params")                 = 256;
                        bind value("OffsetParams")           = 1000;
                        dispatch(4, 1, 1) workgroup(64, 1, 1);
                    }
                    pass CopyFull: transfer {
                        copy_buffer(baseW -> dstV1, src_offset: 0, dst_offset: 0, size: 1024);
                    }
                    pass CopySlice: transfer {
                        copy_buffer(shiftedW -> dstV2, src_offset: 256, dst_offset: 256, size: 256);
                    }
                    output data = dstV2;
                }
                pipeline PatchPipe {
                    input readback: ReadbackBuffer;
                    step P: FullThenPartialPatch { readback = readback; }
                    result P.data;
                }
            )";
            const CompileResult patchRes = compiler.Compile({"patch.zrl", patchSrc}, hostRegistry, {}, gpuOpts);
            ok                           = Expect(patchRes.Succeeded(), "5. Compiled FullThenPartialPatch");
            if (ok)
            {
                Buffer   readback = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                Renderer renderer(context);
                ok = Expect(renderer.Configure(patchRes.candidate) && renderer.AddView(5u),
                            "Configured Renderer for valid partial patch copy");
                if (ok)
                {
                    const RenderInput inputs[]{RenderInput::Bind("readback", readback)};
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub = renderer.Render(5u, inputs);
                    executor.EndFrame();
                    ok = Expect(sub.IsSubmitted() && context.WaitForCompletion(sub), "Partial patch copy completed");
                    if (ok)
                    {
                        const uint8_t* mapped     = readback->Map();
                        uint32_t       mismatches = 0u;
                        for (uint32_t i = 0u; mapped != nullptr && i < 256u; ++i)
                        {
                            uint32_t val = 0u;
                            std::memcpy(&val, mapped + static_cast<size_t>(i) * 4u, 4u);
                            const uint32_t exp = (i >= 64u && i < 128u) ? (17u * i + 3u + 1000u) : (17u * i + 3u);
                            if (val != exp)
                            {
                                ++mismatches;
                            }
                        }
                        if (mapped != nullptr)
                        {
                            readback->Unmap();
                        }
                        ok = Expect(mapped != nullptr && mismatches == 0u,
                                    "Partial patch copy preserved [0..63,128..255] and patched [64..127]");
                    }
                }
            }
        }

        // 6. Runtime GPU negative guards (all must fail safely without publishing output!)
        if (ok)
        {
            const CompileOptions deferredOpts = BuildGpuCompileOptions(shaders, gpuInfo, false);

            // 6a. Runtime out-of-range copy (host readback buffer too small: 128 elements < 256 elements)
            {
                const CompileResult cr =
                    compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/ComputeHost/ComputeReadback.zrl", hostRegistry, {}, gpuOpts);
                Buffer   tooSmall = CreateReadbackBuffer(executor, 128u, kSentinelWord);
                Renderer renderer(context);
                ok = ok
                  && Expect(cr.Succeeded() && renderer.Configure(cr.candidate) && renderer.AddView(60u),
                            "6a. Setup for runtime out-of-range copy");
                if (ok)
                {
                    const RenderInput inputs[]{RenderInput::Bind("readback", tooSmall)};
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub = renderer.Render(60u, inputs);
                    executor.EndFrame();
                    ok = Expect(!sub.IsSubmitted() && VerifyBufferAllEqualWord(*tooSmall, 128u, kSentinelWord),
                                "6a. Runtime out-of-range copy rejected safely without modifying sentinel buffer");
                }
            }

            // 6b. Runtime partial copy into undefined larger host readback buffer (512 elements > 256 copied!)
            {
                const CompileResult cr =
                    compiler.CompileFile(ZRL_SOURCE_DIR "/Examples/ComputeHost/ComputeReadback.zrl", hostRegistry, {}, gpuOpts);
                Buffer   tooLarge = CreateReadbackBuffer(executor, 512u, kSentinelWord);
                Renderer renderer(context);
                ok = ok
                  && Expect(cr.Succeeded() && renderer.Configure(cr.candidate) && renderer.AddView(61u),
                            "6b. Setup for runtime partial copy into undefined buffer");
                if (ok)
                {
                    const RenderInput inputs[]{RenderInput::Bind("readback", tooLarge)};
                    context.SetFrameNumber(frameNum++);
                    executor.BeginFrame();
                    const RDGSubmission sub = renderer.Render(61u, inputs);
                    executor.EndFrame();
                    ok = Expect(!sub.IsSubmitted() && VerifyBufferAllEqualWord(*tooLarge, 512u, kSentinelWord),
                                "6b. Runtime partial copy into undefined buffer rejected safely");
                }
            }

            // 6c. Runtime reflection mismatch when offline contracts omitted (missing binding on WritePatternGuarded!)
            {
                const std::string   badReflSrc = R"(
                    feature MissingAtRuntime {
                        input readback: ReadbackBuffer;
                        output data: buffer;
                        transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                        import dst = buffer(readback, contents: undefined);
                        version tmpW = next(tmp);
                        version dstW = next(dst);
                        pass Gen: compute {
                            program: "WritePatternGuarded";
                            bind storage_buffer("Pattern") = tmpW full_write;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                        output data = dstW;
                    }
                    pipeline BadRefl { input readback: ReadbackBuffer; step S: MissingAtRuntime { readback = readback; } result S.data; }
                )";
                const CompileResult badRefl    = compiler.Compile({"bad_refl.zrl", badReflSrc}, hostRegistry, {}, deferredOpts);
                ok                             = ok
                                              && Expect(badRefl.Succeeded() && !badRefl.deferredChecks.empty(),
                                                        "6c. Deferred check recorded when offline contract omitted");
                if (ok)
                {
                    Buffer   rb = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                    Renderer renderer(context);
                    ok =
                        Expect(renderer.Configure(badRefl.candidate) && renderer.AddView(62u), "6c. Configured deferred graph");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("readback", rb)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(62u, inputs);
                        executor.EndFrame();
                        ok = Expect(!sub.IsSubmitted() && VerifyBufferAllEqualWord(*rb, 256u, kSentinelWord),
                                    "6c. Runtime device reflection caught missing binding before recording");
                    }
                }
            }

            // 6d. Runtime unguarded over-dispatch on dynamic frame count (WritePattern with dynamic count = 133 -> ceil_div = 3 -> 192 > 133!)
            {
                const std::string   dynOverSrc = R"(
                    feature DynOver {
                        input readback: ReadbackBuffer;
                        input count: uint32;
                        output data: buffer;
                        transient tmp: buffer { size: count * 4; usage: [StorageBuffer, TransferSrcBuffer]; };
                        import dst = buffer(readback, contents: undefined);
                        version tmpW = next(tmp);
                        version dstW = next(dst);
                        pass Gen: compute {
                            program: "WritePattern";
                            bind storage_buffer("Pattern") = tmpW full_write;
                            dispatch(ceil_div(count, 64), 1, 1) workgroup(64, 1, 1);
                        }
                        pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: count * 4); }
                        output data = dstW;
                    }
                    pipeline DynOverPipe {
                        input readback: ReadbackBuffer;
                        input count: uint32;
                        step S: DynOver { readback = readback; count = count; }
                        result S.data;
                    }
                )";
                const CompileResult dynOver    = compiler.Compile({"dyn_over.zrl", dynOverSrc}, hostRegistry, {}, gpuOpts);
                if (Expect(dynOver.Succeeded(), "6d. Dynamic-sized unguarded pipeline compiles for runtime check"))
                {
                    uint32_t oddCount = 133u;
                    Buffer   rb       = CreateReadbackBuffer(executor, oddCount, kSentinelWord);
                    Renderer renderer(context);
                    ok = ok && Expect(renderer.Configure(dynOver.candidate) && renderer.AddView(63u), "6d. Configured");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("readback", rb), RenderInput::Bind("count", oddCount)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(63u, inputs);
                        executor.EndFrame();
                        ok = Expect(!sub.IsSubmitted() && VerifyBufferAllEqualWord(*rb, oddCount, kSentinelWord),
                                    "6d. Runtime over-dispatch of unguarded WritePattern at odd count=133 rejected safely");
                    }
                }
                else
                {
                    ok = false;
                }
            }

            // 6e. Runtime physical buffer alias across two distinct imports
            {
                const std::string   aliasSrc = R"(
                    feature TwoImports {
                        input a: ReadbackBuffer;
                        input b: RawBuffer;
                        output data: buffer;
                        import impA = buffer(a, contents: host_written);
                        import impB = buffer(b, contents: undefined);
                        version bW = next(impB);
                        pass Copy: transfer { copy_buffer(impA -> bW, src_offset: 0, dst_offset: 0, size: 1024); }
                        output data = bW;
                    }
                    pipeline AliasPipe {
                        input a: ReadbackBuffer;
                        input b: RawBuffer;
                        step S: TwoImports { a = a; b = b; }
                        result S.data;
                    }
                )";
                const CompileResult aliasRes = compiler.Compile({"alias.zrl", aliasSrc}, hostRegistry, {}, gpuOpts);
                if (Expect(aliasRes.Succeeded(), "6e. Compiled two-import pipeline"))
                {
                    Buffer     rb  = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                    RHIBuffer* raw = rb.Get(); // Same physical buffer aliased across both inputs!
                    Renderer   renderer(context);
                    ok = ok && Expect(renderer.Configure(aliasRes.candidate) && renderer.AddView(64u), "6e. Configured");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("a", rb), RenderInput::Bind("b", raw)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(64u, inputs);
                        executor.EndFrame();
                        ok = Expect(!sub.IsSubmitted(), "6e. Runtime physical buffer alias across two imports rejected safely");
                    }
                }
                else
                {
                    ok = false;
                }
            }

            // 6f. Runtime missing StorageBuffer usage on imported TransferDst-only readback buffer
            {
                const std::string   badUsageSrc = R"(
                    feature DirectWriteReadback {
                        input readback: ReadbackBuffer;
                        output data: buffer;
                        import dst = buffer(readback, contents: undefined);
                        version dstW = next(dst);
                        pass Gen: compute {
                            program: "WritePattern";
                            bind storage_buffer("Pattern") = dstW full_write;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        output data = dstW;
                    }
                    pipeline BadUsagePipe {
                        input readback: ReadbackBuffer;
                        step S: DirectWriteReadback { readback = readback; }
                        result S.data;
                    }
                )";
                const CompileResult badUsage    = compiler.Compile({"bad_usage.zrl", badUsageSrc}, hostRegistry, {}, gpuOpts);
                if (Expect(badUsage.Succeeded(), "6f. Compiled direct-write pipeline for runtime usage check"))
                {
                    Buffer   rb = CreateReadbackBuffer(executor, 256u, kSentinelWord); // TransferDstBuffer ONLY!
                    Renderer renderer(context);
                    ok = ok && Expect(renderer.Configure(badUsage.candidate) && renderer.AddView(65u), "6f. Configured");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("readback", rb)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(65u, inputs);
                        executor.EndFrame();
                        ok = Expect(!sub.IsSubmitted() && VerifyBufferAllEqualWord(*rb, 256u, kSentinelWord),
                                    "6f. Runtime missing StorageBuffer usage on imported buffer rejected safely");
                    }
                }
                else
                {
                    ok = false;
                }
            }

            // 6g & 6h. Runtime dynamic Params=1 (uncovered full_write) and Params=257 (overrun) on WritePatternGuarded
            {
                const std::string   dynParamsSrc = R"(
                    feature DynParams {
                        input readback: ReadbackBuffer;
                        input paramCount: uint32;
                        output data: buffer;
                        transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                        import dst = buffer(readback, contents: undefined);
                        version tmpW = next(tmp);
                        version dstW = next(dst);
                        pass Gen: compute {
                            program: "WritePatternGuarded";
                            bind storage_buffer("Pattern") = tmpW full_write;
                            bind value("Params")           = paramCount;
                            dispatch(ceil_div(paramCount, 64), 1, 1) workgroup(64, 1, 1);
                        }
                        pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                        output data = dstW;
                    }
                    pipeline DynParamsPipe {
                        input readback: ReadbackBuffer;
                        input paramCount: uint32;
                        step S: DynParams { readback = readback; paramCount = paramCount; }
                        result S.data;
                    }
                )";
                const CompileResult dpRes = compiler.Compile({"dyn_params.zrl", dynParamsSrc}, hostRegistry, {}, gpuOpts);
                if (Expect(dpRes.Succeeded(), "6g/6h. Compiled dynamic-Params WritePatternGuarded for runtime check"))
                {
                    Renderer renderer(context);
                    ok = ok && Expect(renderer.Configure(dpRes.candidate) && renderer.AddView(66u), "6g/6h. Configured");
                    if (ok)
                    {
                        uint32_t          uncovered = 1u;
                        Buffer            rb1       = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                        const RenderInput in1[]{RenderInput::Bind("readback", rb1), RenderInput::Bind("paramCount", uncovered)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub1 = renderer.Render(66u, in1);
                        executor.EndFrame();
                        ok = Expect(!sub1.IsSubmitted() && VerifyBufferAllEqualWord(*rb1, 256u, kSentinelWord),
                                    "6g. Runtime dynamic Params=1 uncovered full_write rejected safely");
                    }
                    if (ok)
                    {
                        uint32_t          overrun = 257u;
                        Buffer            rb2     = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                        const RenderInput in2[]{RenderInput::Bind("readback", rb2), RenderInput::Bind("paramCount", overrun)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub2 = renderer.Render(66u, in2);
                        executor.EndFrame();
                        ok = Expect(!sub2.IsSubmitted() && VerifyBufferAllEqualWord(*rb2, 256u, kSentinelWord),
                                    "6h. Runtime dynamic Params=257 overrun on 1024B buffer rejected safely");
                    }
                }
                else
                {
                    ok = false;
                }
            }

            // 6i. Runtime input storage buffer smaller than dynamic Params (AddOffsetGuarded)
            {
                const std::string   inSmallSrc = R"(
                    feature DynInSmall {
                        input readback: ReadbackBuffer;
                        input inCount: uint32;
                        input outCount: uint32;
                        output data: buffer;
                        transient inBuf: buffer { size: inCount * 4; usage: [StorageBuffer]; };
                        transient outBuf: buffer { size: outCount * 4; usage: [StorageBuffer, TransferSrcBuffer]; };
                        import dst = buffer(readback, contents: undefined);
                        version inW = next(inBuf);
                        version outW = next(outBuf);
                        version dstW = next(dst);
                        pass Gen: compute {
                            program: "WritePatternGuarded";
                            bind storage_buffer("Pattern") = inW full_write;
                            bind value("Params")           = inCount;
                            dispatch(ceil_div(inCount, 64), 1, 1) workgroup(64, 1, 1);
                        }
                        pass Shift: compute {
                            program: "AddOffsetGuarded";
                            bind storage_buffer("InputPattern")  = inW;
                            bind storage_buffer("OutputPattern") = outW full_write;
                            bind value("Params")                 = outCount;
                            bind value("OffsetParams")           = 5;
                            dispatch(ceil_div(outCount, 64), 1, 1) workgroup(64, 1, 1);
                        }
                        pass Copy: transfer { copy_buffer(outW -> dstW, src_offset: 0, dst_offset: 0, size: outCount * 4); }
                        output data = dstW;
                    }
                    pipeline DynInSmallPipe {
                        input readback: ReadbackBuffer;
                        input inCount: uint32;
                        input outCount: uint32;
                        step S: DynInSmall { readback = readback; inCount = inCount; outCount = outCount; }
                        result S.data;
                    }
                )";
                const CompileResult inSmall    = compiler.Compile({"dyn_in_small.zrl", inSmallSrc}, hostRegistry, {}, gpuOpts);
                if (Expect(inSmall.Succeeded(), "6i. Compiled dynamic input-size pipeline for runtime check"))
                {
                    uint32_t inN  = 128u;
                    uint32_t outN = 256u;
                    Buffer   rb   = CreateReadbackBuffer(executor, outN, kSentinelWord);
                    Renderer renderer(context);
                    ok = ok && Expect(renderer.Configure(inSmall.candidate) && renderer.AddView(67u), "6i. Configured");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("readback", rb), RenderInput::Bind("inCount", inN),
                                                   RenderInput::Bind("outCount", outN)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(67u, inputs);
                        executor.EndFrame();
                        ok = Expect(!sub.IsSubmitted() && VerifyBufferAllEqualWord(*rb, outN, kSentinelWord),
                                    "6i. Runtime input buffer overrun (inCount=128 < Params=256) rejected safely");
                    }
                }
                else
                {
                    ok = false;
                }
            }

            // 6j. Runtime non-unit Z dispatch on 2D FillImageGuarded
            {
                const std::string   dynZSrc = R"(
                    feature DynZ2D {
                        input target: image;
                        input zGroups: uint32;
                        output outTex: texture;
                        import dst = texture(target, contents: undefined);
                        transient tmp: texture { format: dst.format; extent: (dst.width, dst.height); usage: [Storage, TransferSrc]; };
                        version tmpW = next(tmp);
                        version dstW = next(dst);
                        pass Fill: compute {
                            program: "FillImageGuarded";
                            bind storage_image("OutImage") = tmpW full_write;
                            bind value("BiasParams")       = 1;
                            dispatch(ceil_div(dst.width, 8), ceil_div(dst.height, 8), zGroups) workgroup(8, 8, 1);
                        }
                        pass Copy: transfer { copy_texture(tmpW -> dstW); }
                        output outTex = dstW;
                    }
                    pipeline DynZ2DPipe {
                        input target: image;
                        input zGroups: uint32;
                        step S: DynZ2D { target = target; zGroups = zGroups; }
                        result S.outTex;
                    }
                )";
                const CompileResult dynZRes = compiler.Compile({"dyn_z2d.zrl", dynZSrc}, hostRegistry, {}, gpuOpts);
                if (Expect(dynZRes.Succeeded(), "6j. Compiled dynamic-Z 2D pipeline for runtime check"))
                {
                    RHITextureCreateInfo td{};
                    td.type   = RHITextureType::e2D;
                    td.format = DataFormat::eR8G8B8A8UNORM;
                    td.width  = 16u;
                    td.height = 16u;
                    td.usageFlags.SetFlags(RHITextureUsageFlagBits::eTransferSrc, RHITextureUsageFlagBits::eTransferDst);
                    Image    tex = Image::Adopt(executor.CreateTexture(td));
                    uint32_t z2  = 2u;
                    Renderer renderer(context);
                    ok = ok
                      && Expect(static_cast<bool>(tex) && renderer.Configure(dynZRes.candidate) && renderer.AddView(68u),
                                "6j. Configured");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("target", tex), RenderInput::Bind("zGroups", z2)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(68u, inputs);
                        executor.EndFrame();
                        ok = Expect(!sub.IsSubmitted(),
                                    "6j. Runtime non-unit Z=2 dispatch on 2D FillImageGuarded rejected safely");
                    }
                }
                else
                {
                    ok = false;
                }
            }

            // 6k. Runtime incompatible storage image format (R16G16B16A16SFloat vs rgba8) - both contracted and deferred!
            {
                const std::string    dynImgFmtSrc = R"(
                    feature DynImgFmt {
                        input target: image;
                        output outTex: texture;
                        import dst = texture(target, contents: undefined);
                        transient tmp: texture { format: dst.format; extent: (dst.width, dst.height); usage: [Storage, TransferSrc]; };
                        version tmpW = next(tmp);
                        version dstW = next(dst);
                        pass Fill: compute {
                            program: "FillImageGuarded";
                            bind storage_image("OutImage") = tmpW full_write;
                            bind value("BiasParams")       = 1;
                            dispatch(ceil_div(dst.width, 8), ceil_div(dst.height, 8), 1) workgroup(8, 8, 1);
                        }
                        pass Copy: transfer { copy_texture(tmpW -> dstW); }
                        output outTex = dstW;
                    }
                    pipeline DynImgFmtPipe {
                        input target: image;
                        step S: DynImgFmt { target = target; }
                        result S.outTex;
                    }
                )";
                RHITextureCreateInfo td{};
                td.type   = RHITextureType::e2D;
                td.format = DataFormat::eR16G16B16A16SFloat;
                td.width  = 16u;
                td.height = 16u;
                td.usageFlags.SetFlags(RHITextureUsageFlagBits::eTransferSrc, RHITextureUsageFlagBits::eTransferDst);
                Image badFmtTex = Image::Adopt(executor.CreateTexture(td));

                const CompileResult contractedRes =
                    compiler.Compile({"dyn_img_fmt_c.zrl", dynImgFmtSrc}, hostRegistry, {}, gpuOpts);
                const CompileResult deferredRes =
                    compiler.Compile({"dyn_img_fmt_d.zrl", dynImgFmtSrc}, hostRegistry, {}, deferredOpts);
                ok = ok
                  && Expect(static_cast<bool>(badFmtTex) && contractedRes.Succeeded() && deferredRes.Succeeded(),
                            "6k. Setup for runtime storage image format mismatch (contracted + deferred)");
                if (ok)
                {
                    Renderer r1(context);
                    Renderer r2(context);
                    ok = Expect(r1.Configure(contractedRes.candidate) && r1.AddView(69u) && r2.Configure(deferredRes.candidate)
                                    && r2.AddView(70u),
                                "6k. Configured contracted & deferred renderers");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("target", badFmtTex)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission s1 = r1.Render(69u, inputs);
                        executor.EndFrame();

                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission s2 = r2.Render(70u, inputs);
                        executor.EndFrame();

                        ok = Expect(
                            !s1.IsSubmitted() && !s2.IsSubmitted(),
                            "6k. Runtime incompatible storage image format (R16G16B16A16SFloat vs rgba8) rejected in both "
                            "contracted and deferred modes");
                    }
                }
            }

            // 6l. Runtime access mismatch (contract claims readable=true,writable=true vs live writeonly shader readable=false)
            {
                CompileOptions badAccessOpts = gpuOpts;
                for (ProgramContract& prog : badAccessOpts.host.programs)
                {
                    if (prog.name == "WritePattern")
                    {
                        for (ProgramBindingContract& b : prog.bindings)
                        {
                            if (b.name == "Pattern")
                            {
                                b.readable = true;
                            }
                        }
                    }
                }
                const std::string   accSrc = R"(
                    feature AccessMismatch {
                        input readback: ReadbackBuffer;
                        output data: buffer;
                        transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                        import dst = buffer(readback, contents: undefined);
                        version tmpV1 = next(tmp);
                        version tmpV2 = next(tmpV1);
                        version dstW = next(dst);
                        pass Init: compute {
                            program: "WritePatternGuarded";
                            bind storage_buffer("Pattern") = tmpV1 full_write;
                            bind value("Params")           = 256;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        pass Mutate: compute {
                            program: "WritePattern";
                            bind storage_buffer("Pattern") = tmpV2;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        pass Copy: transfer { copy_buffer(tmpV2 -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                        output data = dstW;
                    }
                    pipeline AccessMismatchPipe {
                        input readback: ReadbackBuffer;
                        step S: AccessMismatch { readback = readback; }
                        result S.data;
                    }
                )";
                const CompileResult accRes = compiler.Compile({"access_mismatch.zrl", accSrc}, hostRegistry, {}, badAccessOpts);
                if (Expect(accRes.Succeeded(), "6l. Compiled with mismatched readable=true offline contract"))
                {
                    Buffer   rb = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                    Renderer renderer(context);
                    ok = ok && Expect(renderer.Configure(accRes.candidate) && renderer.AddView(71u), "6l. Configured");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("readback", rb)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(71u, inputs);
                        executor.EndFrame();
                        ok = Expect(!sub.IsSubmitted() && VerifyBufferAllEqualWord(*rb, 256u, kSentinelWord),
                                    "6l. Runtime access mismatch (contract readable=true vs writeonly shader) rejected safely");
                    }
                }
                else
                {
                    ok = false;
                }
            }

            // 6m. Runtime v1 2D single-color mip/layer/sample/depth & format enforcement on imported AND logical textures
            {
                const std::string   texImportSrc = R"(
                    feature CopyTexOnly {
                        input target: image;
                        output outTex: texture;
                        import dst = texture(target, contents: undefined);
                        transient tmp: texture { format: R8G8B8A8UNORM; extent: (dst.width, dst.height); usage: [Storage, TransferSrc]; };
                        version tmpW = next(tmp);
                        version dstW = next(dst);
                        pass Fill: compute {
                            program: "FillImageGuarded";
                            bind storage_image("OutImage") = tmpW full_write;
                            bind value("BiasParams")       = 1;
                            dispatch(ceil_div(dst.width, 8), ceil_div(dst.height, 8), 1) workgroup(8, 8, 1);
                        }
                        pass Copy: transfer { copy_texture(tmpW -> dstW); }
                        output outTex = dstW;
                    }
                    pipeline CopyTexPipe {
                        input target: image;
                        step S: CopyTexOnly { target = target; }
                        result S.outTex;
                    }
                )";
                const CompileResult texRes = compiler.Compile({"v1_tex_check.zrl", texImportSrc}, hostRegistry, {}, gpuOpts);
                ok = ok && Expect(texRes.Succeeded(), "6m. Compiled texture copy pipeline for v1 geometry/format checks");
                if (ok)
                {
                    Renderer renderer(context);
                    ok = Expect(renderer.Configure(texRes.candidate) && renderer.AddView(72u), "6m. Configured");

                    struct BadTexCase
                    {
                        const char*    label;
                        RHITextureType type;
                        DataFormat     format;
                        uint32_t       depth;
                        uint32_t       mipmaps;
                        uint32_t       arrayLayers;
                        SampleCount    samples;
                    };
                    const BadTexCase cases[] = {
                        {"mipmapped(2)", RHITextureType::e2D, DataFormat::eR8G8B8A8UNORM, 1u, 2u, 1u, SampleCount::e1},
                        {"arrayLayers(2)", RHITextureType::e2D, DataFormat::eR8G8B8A8UNORM, 1u, 1u, 2u, SampleCount::e1},
                        {"3D(depth=2)", RHITextureType::e3D, DataFormat::eR8G8B8A8UNORM, 2u, 1u, 1u, SampleCount::e1},
                        {"MSAA(e4)", RHITextureType::e2D, DataFormat::eR8G8B8A8UNORM, 1u, 1u, 1u, SampleCount::e4},
                        {"depth(D32SFloat)", RHITextureType::e2D, DataFormat::eD32SFloat, 1u, 1u, 1u, SampleCount::e1},
                    };
                    for (const BadTexCase& c : cases)
                    {
                        if (!ok)
                        {
                            break;
                        }
                        RHITextureCreateInfo td{};
                        td.type        = c.type;
                        td.format      = c.format;
                        td.width       = 16u;
                        td.height      = 16u;
                        td.depth       = c.depth;
                        td.mipmaps     = c.mipmaps;
                        td.arrayLayers = c.arrayLayers;
                        td.samples     = c.samples;
                        td.usageFlags.SetFlags(RHITextureUsageFlagBits::eTransferSrc, RHITextureUsageFlagBits::eTransferDst);
                        Image badTex = Image::Adopt(executor.CreateTexture(td));
                        if (badTex)
                        {
                            const RenderInput inputs[]{RenderInput::Bind("target", badTex)};
                            context.SetFrameNumber(frameNum++);
                            executor.BeginFrame();
                            const RDGSubmission sub = renderer.Render(72u, inputs);
                            executor.EndFrame();
                            if (!Expect(!sub.IsSubmitted(), c.label))
                            {
                                ok = false;
                            }
                        }
                    }

                    // Also test logical texture pin with mipmaps=2 via TextureInput -> ZRL consumer
                    if (ok)
                    {
                        const std::string   logTexSrc = R"(
                            feature ConsumeLogicalTex {
                                input srcTex: texture;
                                input target: image;
                                output outTex: texture;
                                import dst = texture(target, contents: undefined);
                                version dstW = next(dst);
                                pass Copy: transfer { copy_texture(srcTex -> dstW); }
                                output outTex = dstW;
                            }
                            pipeline LogTexPipe {
                                input srcImg: image;
                                input dstImg: image;
                                step InTex: TextureInput { image = srcImg; }
                                step Consume: ConsumeLogicalTex { srcTex = InTex.color; target = dstImg; }
                                result Consume.outTex;
                            }
                        )";
                        const CompileResult logRes =
                            compiler.Compile({"v1_logical_tex.zrl", logTexSrc}, hostRegistry, {}, gpuOpts);
                        ok = Expect(logRes.Succeeded(), "6m. Compiled logical texture pin pipeline");
                        if (ok)
                        {
                            RHITextureCreateInfo mipDesc{};
                            mipDesc.type    = RHITextureType::e2D;
                            mipDesc.format  = DataFormat::eR8G8B8A8UNORM;
                            mipDesc.width   = 16u;
                            mipDesc.height  = 16u;
                            mipDesc.mipmaps = 2u;
                            mipDesc.usageFlags.SetFlags(RHITextureUsageFlagBits::eTransferSrc,
                                                        RHITextureUsageFlagBits::eTransferDst);
                            RHITextureCreateInfo dstDesc{};
                            dstDesc.type   = RHITextureType::e2D;
                            dstDesc.format = DataFormat::eR8G8B8A8UNORM;
                            dstDesc.width  = 16u;
                            dstDesc.height = 16u;
                            dstDesc.usageFlags.SetFlags(RHITextureUsageFlagBits::eTransferSrc,
                                                        RHITextureUsageFlagBits::eTransferDst);
                            Image    mipTex = Image::Adopt(executor.CreateTexture(mipDesc));
                            Image    dstTex = Image::Adopt(executor.CreateTexture(dstDesc));
                            Renderer logRenderer(context);
                            ok = Expect(static_cast<bool>(mipTex) && static_cast<bool>(dstTex)
                                            && logRenderer.Configure(logRes.candidate) && logRenderer.AddView(73u),
                                        "6m. Configured logical mipmapped texture test");
                            if (ok)
                            {
                                const RenderInput inputs[]{RenderInput::Bind("srcImg", mipTex),
                                                           RenderInput::Bind("dstImg", dstTex)};
                                context.SetFrameNumber(frameNum++);
                                executor.BeginFrame();
                                const RDGSubmission sub = logRenderer.Render(73u, inputs);
                                executor.EndFrame();
                                ok = Expect(!sub.IsSubmitted(),
                                            "6m. Logical texture pin with mipmaps=2 rejected before recording");
                            }
                        }
                    }
                }
            }

            // 6n. Write aliases: (logical pin + import sharing physical storage via GetResourceInfo) AND (two logical pins sharing
            //     same logical handle with a write) must both be rejected safely before recording!
            {
                const std::string   pinImportAliasSrc = R"(
                    feature ProducerImport {
                        input readback: ReadbackBuffer;
                        output data: buffer;
                        transient tmp: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                        import dst = buffer(readback, contents: undefined);
                        version tmpW = next(tmp);
                        version dstW = next(dst);
                        pass Gen: compute {
                            program: "WritePattern";
                            bind storage_buffer("Pattern") = tmpW full_write;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        pass Copy: transfer { copy_buffer(tmpW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                        output data = dstW;
                    }
                    feature AliasWriteConsumer {
                        input pinBuf: buffer;
                        input rawBuf: RawBuffer;
                        output outBuf: buffer;
                        import impDst = buffer(rawBuf, contents: undefined);
                        version impW = next(impDst);
                        pass BadCopy: transfer { copy_buffer(pinBuf -> impW, src_offset: 0, dst_offset: 0, size: 1024); }
                        output outBuf = impW;
                    }
                    pipeline PinImportAliasPipe {
                        input readback: ReadbackBuffer;
                        input rawBuf: RawBuffer;
                        step P: ProducerImport { readback = readback; }
                        step C: AliasWriteConsumer { pinBuf = P.data; rawBuf = rawBuf; }
                        result C.outBuf;
                    }
                )";
                const CompileResult piaRes =
                    compiler.Compile({"pin_import_alias.zrl", pinImportAliasSrc}, hostRegistry, {}, gpuOpts);
                ok = ok && Expect(piaRes.Succeeded(), "6n. Compiled logical-pin + import physical alias pipeline");
                if (ok)
                {
                    RHIBufferCreateInfo rwDesc{};
                    rwDesc.allocateType = RHIBufferAllocateType::eCPURead;
                    rwDesc.size         = 1024u;
                    rwDesc.usageFlags.SetFlags(RHIBufferUsageFlagBits::eTransferSrcBuffer,
                                               RHIBufferUsageFlagBits::eTransferDstBuffer);
                    Buffer     rb  = Buffer::Adopt(executor.CreateBuffer(rwDesc));
                    RHIBuffer* raw = rb ? rb.Get() : nullptr;
                    Renderer   renderer(context);
                    ok = Expect(static_cast<bool>(rb) && renderer.Configure(piaRes.candidate) && renderer.AddView(74u),
                                "6n. Configured logical-pin + import physical write-alias test");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("readback", rb), RenderInput::Bind("rawBuf", raw)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(74u, inputs);
                        executor.EndFrame();
                        ok = Expect(
                            !sub.IsSubmitted(),
                            "6n. Write alias between logical pin and host import (same physical storage) rejected safely");
                    }
                }

                const std::string   twoPinWriteAliasSrc = R"(
                    feature TransientProd {
                        output raw: buffer;
                        transient buf: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer, TransferDstBuffer]; };
                        version bufW = next(buf);
                        pass Gen: compute {
                            program: "WritePattern";
                            allow_culling;
                            bind storage_buffer("Pattern") = bufW full_write;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        output raw = bufW;
                    }
                    feature TwoPinAliasWrite {
                        input a: buffer;
                        input b: buffer;
                        input readback: ReadbackBuffer;
                        output outBuf: buffer;
                        import dst = buffer(readback, contents: undefined);
                        version bW = next(b);
                        version dstW = next(dst);
                        pass Shift: compute {
                            program: "AddOffsetGuarded";
                            bind storage_buffer("InputPattern")  = a;
                            bind storage_buffer("OutputPattern") = bW full_write;
                            bind value("Params")                 = 256;
                            bind value("OffsetParams")           = 1;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        pass Copy: transfer { copy_buffer(bW -> dstW, src_offset: 0, dst_offset: 0, size: 1024); }
                        output outBuf = dstW;
                    }
                    pipeline TwoPinWritePipe {
                        input readback: ReadbackBuffer;
                        step P: TransientProd {}
                        step C: TwoPinAliasWrite { a = P.raw; b = P.raw; readback = readback; }
                        result C.outBuf;
                    }
                )";
                const CompileResult tpwaRes =
                    compiler.Compile({"two_pin_write_alias.zrl", twoPinWriteAliasSrc}, hostRegistry, {}, gpuOpts);
                ok = ok && Expect(tpwaRes.Succeeded(), "6n. Compiled two-logical-pin write-alias pipeline");
                if (ok)
                {
                    Buffer   rb = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                    Renderer renderer(context);
                    ok = Expect(renderer.Configure(tpwaRes.candidate) && renderer.AddView(75u),
                                "6n. Configured two-logical-pin write-alias test");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("readback", rb)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(75u, inputs);
                        executor.EndFrame();
                        ok = Expect(!sub.IsSubmitted() && VerifyBufferAllEqualWord(*rb, 256u, kSentinelWord),
                                    "6n. Write alias between two logical pins sharing same logical handle rejected safely");
                    }
                }
            }

            // 6o. Valid read-only fanout: two logical pins bound to the SAME upstream buffer, both read-only, MUST succeed!
            {
                const std::string   roFanoutSrc = R"(
                    feature TransientProd {
                        output raw: buffer;
                        transient buf: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                        version bufW = next(buf);
                        pass Gen: compute {
                            program: "WritePattern";
                            allow_culling;
                            bind storage_buffer("Pattern") = bufW full_write;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        output raw = bufW;
                    }
                    feature ReadOnlyFanout {
                        input a: buffer;
                        input b: buffer;
                        input readback: ReadbackBuffer;
                        output outBuf: buffer;
                        transient shifted: buffer { size: 1024; usage: [StorageBuffer, TransferSrcBuffer]; };
                        import dst = buffer(readback, contents: undefined);
                        version shiftedW = next(shifted);
                        version dstV1 = next(dst);
                        version dstV2 = next(dstV1);
                        pass ShiftFromA: compute {
                            program: "AddOffsetGuarded";
                            allow_culling;
                            bind storage_buffer("InputPattern")  = a;
                            bind storage_buffer("OutputPattern") = shiftedW full_write;
                            bind value("Params")                 = 256;
                            bind value("OffsetParams")           = 50;
                            dispatch(4, 1, 1) workgroup(64, 1, 1);
                        }
                        pass CopyBaseFromB: transfer {
                            copy_buffer(b -> dstV1, src_offset: 0, dst_offset: 0, size: 1024);
                        }
                        pass PatchFromShifted: transfer {
                            copy_buffer(shiftedW -> dstV2, src_offset: 0, dst_offset: 0, size: 1024);
                        }
                        output outBuf = dstV2;
                    }
                    pipeline RoFanoutPipe {
                        input readback: ReadbackBuffer;
                        step P: TransientProd {}
                        step C: ReadOnlyFanout { a = P.raw; b = P.raw; readback = readback; }
                        result C.outBuf;
                    }
                )";
                const CompileResult roRes       = compiler.Compile({"ro_fanout.zrl", roFanoutSrc}, hostRegistry, {}, gpuOpts);
                ok = ok && Expect(roRes.Succeeded(), "6o. Compiled valid read-only fanout pipeline");
                if (ok)
                {
                    Buffer   rb = CreateReadbackBuffer(executor, 256u, kSentinelWord);
                    Renderer renderer(context);
                    ok = Expect(renderer.Configure(roRes.candidate) && renderer.AddView(76u),
                                "6o. Configured valid read-only fanout renderer");
                    if (ok)
                    {
                        const RenderInput inputs[]{RenderInput::Bind("readback", rb)};
                        context.SetFrameNumber(frameNum++);
                        executor.BeginFrame();
                        const RDGSubmission sub = renderer.Render(76u, inputs);
                        executor.EndFrame();
                        ok = Expect(sub.IsSubmitted() && context.WaitForCompletion(sub),
                                    "6o. Valid read-only fanout GPU run completed")
                          && VerifyBufferExactFormula(*rb, 256u, 50u, "ReadOnlyFanout_256_Plus50");
                    }
                }
            }
        }

        executor.WaitDeviceIdle();

        // 7. Invoke the UNCHANGED ZenRenderLangComputeHost executable with BOTH ComputeReadback.zrl AND a brand-new
        //    manager-authored .zrl file created at runtime with completely novel names!
#if defined(_WIN32) && defined(ZRL_COMPUTE_HOST_PATH)
        if (ok)
        {
            const std::string hostExe(ZRL_COMPUTE_HOST_PATH);
            const std::string modeFlag  = (requestedMode == RHIExecutionMode::eInline) ? "--inline" : "--threaded";
            const std::string asyncFlag = requestedAsync ? "on" : "off";

            int               code      = -1;
            std::string       outText;
            const std::string cmd1 = "\"" + hostExe + "\" \"" ZRL_SOURCE_DIR "/Examples/ComputeHost/ComputeReadback.zrl\" "
                                   + modeFlag + " --async " + asyncFlag + " --elements 256 --verify-pattern";
            ok =
                Expect(RunProcessCapture(cmd1, code, outText) && code == 0 && outText.find("mismatches=0") != std::string::npos,
                       "7a. Fixed ZenRenderLangComputeHost runs ComputeReadback.zrl and verifies all 256 values");

            const std::string tmpDir = std::string(ZRL_TEST_TMP_DIR) + "/m4_host_author";
            std::error_code   ec;
            std::filesystem::create_directories(tmpDir, ec);
            const std::string novelZrl = tmpDir + "/manager_novel_effect_"
                                       + std::string(requestedMode == RHIExecutionMode::eInline ? "inline" : "threaded") + "_"
                                       + asyncFlag + ".zrl";
            {
                std::ofstream out(novelZrl, std::ios::binary | std::ios::trunc);
                out << "feature BrandNewUserEffect {\n"
                    << "    input readback: ReadbackBuffer;\n"
                    << "    input n: uint32;\n"
                    << "    output resultBuf: buffer;\n"
                    << "    transient stage1: buffer { size: n * 4; usage: [StorageBuffer]; };\n"
                    << "    transient stage2: buffer { size: n * 4; usage: [StorageBuffer, TransferSrcBuffer]; };\n"
                    << "    import outHost = buffer(readback, contents: undefined);\n"
                    << "    version s1W = next(stage1);\n"
                    << "    version s2W = next(stage2);\n"
                    << "    version outW = next(outHost);\n"
                    << "    pass NovelGen: compute {\n"
                    << "        program: \"WritePatternGuarded\";\n"
                    << "        allow_culling;\n"
                    << "        bind storage_buffer(\"Pattern\") = s1W full_write;\n"
                    << "        bind value(\"Params\") = n;\n"
                    << "        dispatch(ceil_div(n, 64), 1, 1) workgroup(64, 1, 1);\n"
                    << "    }\n"
                    << "    pass NovelBias: compute {\n"
                    << "        program: \"AddOffsetGuarded\";\n"
                    << "        allow_culling;\n"
                    << "        bind storage_buffer(\"InputPattern\") = s1W;\n"
                    << "        bind storage_buffer(\"OutputPattern\") = s2W full_write;\n"
                    << "        bind value(\"Params\") = n;\n"
                    << "        bind value(\"OffsetParams\") = 42;\n"
                    << "        dispatch(ceil_div(n, 64), 1, 1) workgroup(64, 1, 1);\n"
                    << "    }\n"
                    << "    pass NovelXfer: transfer {\n"
                    << "        copy_buffer(s2W -> outW, src_offset: 0, dst_offset: 0, size: n * 4);\n"
                    << "    }\n"
                    << "    output resultBuf = outW;\n"
                    << "}\n"
                    << "pipeline BrandNewUserPipeline {\n"
                    << "    input readback: ReadbackBuffer;\n"
                    << "    input n: uint32;\n"
                    << "    step RunUser: BrandNewUserEffect { readback = readback; n = n; }\n"
                    << "    result RunUser.resultBuf;\n"
                    << "}\n";
            }

            const std::string cmd2 = "\"" + hostExe + "\" \"" + novelZrl + "\" " + modeFlag + " --async " + asyncFlag
                                   + " --elements 133 --verify-offset 42";
            ok                     = ok
                                  && Expect(RunProcessCapture(cmd2, code, outText) && code == 0
                                                && outText.find("pipeline=BrandNewUserPipeline") != std::string::npos
                                                && outText.find("mismatches=0") != std::string::npos,
                                            "7b. Unchanged ZenRenderLangComputeHost runs novel manager-authored .zrl at odd size 133");
            std::filesystem::remove(novelZrl, ec);
        }
#endif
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
        std::fprintf(stderr, "Usage: ZenRenderLangComputeTransferGpuTests [--inline | --threaded] [--async on | off]\n");
    }
    else
    {
        passed = RunM4GpuSuite(mode, asyncOn);
    }
    return passed ? 0 : 1;
}
