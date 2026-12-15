#include "ZenRenderLang/Compiler.h"
#include "AuthoredFeature.h"
#include <atomic>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <Windows.h>
#else
#    include <cerrno>
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif

namespace zen::zrl
{
namespace
{
std::atomic<uint64_t> gTempFileCounter{1u};

Diagnostic MakeEmitError(std::string_view id, std::string_view path, std::string message)
{
    Diagnostic diag;
    diag.phase         = DiagnosticPhase::eEmit;
    diag.severity      = DiagnosticSeverity::eError;
    diag.id            = std::string(id);
    diag.location.file = std::string(path);
    diag.message       = std::move(message);
    return diag;
}

std::string FormatRenderSource(const rc::RenderSource& source)
{
    std::string formatted;
    if (source.instance.IsNone())
    {
        formatted = source.port.CStr();
    }
    else
    {
        formatted.assign(source.instance.CStr());
        formatted.push_back('.');
        formatted.append(source.port.CStr());
    }
    return formatted;
}

std::string FormatParameterValue(const rc::RenderParameter& param)
{
    std::string text;
    if (!param.exposed.IsNone())
    {
        text = "expose ";
        text.append(param.exposed.CStr());
    }
    else if (const bool* b = std::get_if<bool>(&param.value))
    {
        text = *b ? "true" : "false";
    }
    else if (const uint32_t* u = std::get_if<uint32_t>(&param.value))
    {
        text = std::to_string(*u);
    }
    else if (const float* f = std::get_if<float>(&param.value))
    {
        std::ostringstream oss;
        oss << *f;
        text = oss.str();
    }
    else if (const NameID* n = std::get_if<NameID>(&param.value))
    {
        text.push_back('"');
        text.append(n->CStr());
        text.push_back('"');
    }
    return text;
}

#ifdef _WIN32
bool Utf8ToWide(std::string_view utf8, std::wstring& outWide)
{
    bool ok = false;
    outWide.clear();
    if (!utf8.empty())
    {
        const int needed =
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (needed > 0)
        {
            outWide.resize(static_cast<size_t>(needed));
            const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                                                    outWide.data(), needed);
            ok                = written == needed;
        }
    }
    return ok;
}

bool WriteAllAtomicPlatform(std::string_view outputPath, std::string_view bytes, Diagnostic& outError)
{
    bool         ok = false;
    std::wstring destWide;
    if (!Utf8ToWide(outputPath, destWide))
    {
        outError = MakeEmitError("ZRL7002", outputPath, "Output path is not valid UTF-8");
    }
    else
    {
        const DWORD attrs = GetFileAttributesW(destWide.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u)
        {
            outError = MakeEmitError("ZRL7002", outputPath, "Output path refers to an existing directory");
        }
        else
        {
            const uint64_t     seq      = gTempFileCounter.fetch_add(1u, std::memory_order_relaxed);
            const DWORD        pid      = GetCurrentProcessId();
            const std::wstring tempWide = destWide + L".tmp." + std::to_wstring(pid) + L"." + std::to_wstring(seq);

            HANDLE fileHandle =
                CreateFileW(tempWide.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (fileHandle == INVALID_HANDLE_VALUE)
            {
                const DWORD err = GetLastError();
                outError = MakeEmitError("ZRL7002", outputPath,
                                         "Failed to create temporary output file (Win32 error " + std::to_string(err) + ")");
            }
            else
            {
                bool   writeOk = true;
                size_t offset  = 0u;
                while (writeOk && offset < bytes.size())
                {
                    const size_t remaining = bytes.size() - offset;
                    const DWORD  chunkSize = static_cast<DWORD>(remaining > 0x40000000u ? 0x40000000u : remaining);
                    DWORD        written   = 0u;
                    if (!WriteFile(fileHandle, bytes.data() + offset, chunkSize, &written, nullptr) || written == 0u)
                    {
                        writeOk = false;
                    }
                    else
                    {
                        offset += written;
                    }
                }
                const bool flushed = writeOk && FlushFileBuffers(fileHandle) != 0;
                const bool closed  = CloseHandle(fileHandle) != 0;
                if (!writeOk || !flushed || !closed)
                {
                    const DWORD err = GetLastError();
                    DeleteFileW(tempWide.c_str());
                    outError = MakeEmitError("ZRL7003", outputPath,
                                             "Failed to write temporary output file (Win32 error " + std::to_string(err) + ")");
                }
                else if (MoveFileExW(tempWide.c_str(), destWide.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
                         == 0)
                {
                    const DWORD err = GetLastError();
                    DeleteFileW(tempWide.c_str());
                    outError = MakeEmitError("ZRL7003", outputPath,
                                             "Atomic rename to output file failed (Win32 error " + std::to_string(err) + ")");
                }
                else
                {
                    ok = true;
                }
            }
        }
    }
    return ok;
}
#else
bool WriteAllAtomicPlatform(std::string_view outputPath, std::string_view bytes, Diagnostic& outError)
{
    bool              ok = false;
    const std::string dest(outputPath);
    struct stat       st{};
    if (stat(dest.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
    {
        outError = MakeEmitError("ZRL7002", outputPath, "Output path refers to an existing directory");
    }
    else
    {
        const uint64_t    seq  = gTempFileCounter.fetch_add(1u, std::memory_order_relaxed);
        const std::string temp = dest + ".tmp." + std::to_string(getpid()) + "." + std::to_string(seq);
        const int         fd   = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd < 0)
        {
            outError = MakeEmitError("ZRL7002", outputPath, "Failed to create temporary output file");
        }
        else
        {
            bool   writeOk = true;
            size_t offset  = 0u;
            while (writeOk && offset < bytes.size())
            {
                const ssize_t written = write(fd, bytes.data() + offset, bytes.size() - offset);
                if (written <= 0)
                {
                    writeOk = false;
                }
                else
                {
                    offset += static_cast<size_t>(written);
                }
            }
            const bool synced = writeOk && fsync(fd) == 0;
            const bool closed = close(fd) == 0;
            if (!writeOk || !synced || !closed)
            {
                unlink(temp.c_str());
                outError = MakeEmitError("ZRL7003", outputPath, "Failed to write temporary output file");
            }
            else if (std::rename(temp.c_str(), dest.c_str()) != 0)
            {
                unlink(temp.c_str());
                outError = MakeEmitError("ZRL7003", outputPath, "Atomic rename to output file failed");
            }
            else
            {
                ok = true;
            }
        }
    }
    return ok;
}
#endif
} // namespace

bool PipelineUsesAuthoredFeatures(const rc::RenderPipeline& pipeline)
{
    bool hasAuthored = false;
    for (const rc::RenderStep& step : pipeline.steps)
    {
        const rc::RenderFeatureType* type = pipeline.registry.Find(step.type);
        if (type != nullptr && detail::IsAuthoredFeatureType(*type))
        {
            hasAuthored = true;
            break;
        }
    }
    if (!hasAuthored)
    {
        for (const rc::RenderSubgraph& sub : pipeline.subgraphs)
        {
            for (const rc::RenderStep& step : sub.steps)
            {
                const rc::RenderFeatureType* type = pipeline.registry.Find(step.type);
                if (type != nullptr && detail::IsAuthoredFeatureType(*type))
                {
                    hasAuthored = true;
                    break;
                }
            }
            if (hasAuthored)
            {
                break;
            }
        }
    }
    return hasAuthored;
}

bool SavePipelineAtomic(const rc::RenderPipeline& pipeline, std::string_view outputPath, Diagnostic& outError)
{
    bool ok  = false;
    outError = Diagnostic{};

    if (outputPath.empty())
    {
        outError = MakeEmitError("ZRL7002", outputPath, "Output file path must not be empty");
    }
    else if (PipelineUsesAuthoredFeatures(pipeline))
    {
        outError = MakeEmitError("ZRL7008", outputPath,
                                 "Cannot export pipeline containing authored ZRL pass features to binary .zenpipeline; ship "
                                 "the .zrl source and imports with host shader assets and compile on load instead");
    }
    else
    {
        std::string bytes;
        std::string saveError;
        if (!pipeline.Save(bytes, saveError))
        {
            outError = MakeEmitError("ZRL7001", outputPath, saveError.empty() ? "RenderPipeline::Save failed" : saveError);
        }
        else
        {
            ok = WriteAllAtomicPlatform(outputPath, bytes, outError);
        }
    }
    return ok;
}

bool LoadPipelineBinary(std::string_view                 inputPath,
                        const rc::RenderFeatureRegistry& registry,
                        rc::RenderPipeline&              outPipeline,
                        Diagnostic&                      outError)
{
    bool ok     = false;
    outError    = Diagnostic{};
    outPipeline = rc::RenderPipeline{};

    if (inputPath.empty())
    {
        outError = MakeEmitError("ZRL7004", inputPath, "Binary input path must not be empty");
    }
    else
    {
        std::string bytes;
        bool        readOk = false;
#ifdef _WIN32
        std::wstring widePath;
        if (!Utf8ToWide(inputPath, widePath))
        {
            outError = MakeEmitError("ZRL7004", inputPath, "Binary input path is not valid UTF-8");
        }
        else
        {
            HANDLE fileHandle = CreateFileW(widePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                            FILE_ATTRIBUTE_NORMAL, nullptr);
            if (fileHandle == INVALID_HANDLE_VALUE)
            {
                const DWORD err = GetLastError();
                outError = MakeEmitError("ZRL7004", inputPath,
                                         "Failed to open binary pipeline file (Win32 error " + std::to_string(err) + ")");
            }
            else
            {
                LARGE_INTEGER fileSize{};
                if (!GetFileSizeEx(fileHandle, &fileSize) || fileSize.QuadPart < 0)
                {
                    outError = MakeEmitError("ZRL7004", inputPath, "Failed to query binary pipeline file size");
                }
                else if (static_cast<uint64_t>(fileSize.QuadPart) > rc::RenderPipeline::kMaxAssetBytes)
                {
                    outError =
                        MakeEmitError("ZRL7005", inputPath, "Binary pipeline file exceeds RenderPipeline::kMaxAssetBytes");
                }
                else
                {
                    bytes.resize(static_cast<size_t>(fileSize.QuadPart));
                    size_t offset = 0u;
                    readOk        = true;
                    while (readOk && offset < bytes.size())
                    {
                        const size_t remaining = bytes.size() - offset;
                        const DWORD  chunkSize = static_cast<DWORD>(remaining > 0x40000000u ? 0x40000000u : remaining);
                        DWORD        bytesRead = 0u;
                        if (!ReadFile(fileHandle, bytes.data() + offset, chunkSize, &bytesRead, nullptr) || bytesRead == 0u)
                        {
                            readOk   = false;
                            outError = MakeEmitError("ZRL7004", inputPath, "Failed to read binary pipeline file");
                        }
                        else
                        {
                            offset += bytesRead;
                        }
                    }
                }
                CloseHandle(fileHandle);
            }
        }
#else
        const std::string pathStr(inputPath);
        const int         fd = open(pathStr.c_str(), O_RDONLY);
        if (fd < 0)
        {
            outError = MakeEmitError("ZRL7004", inputPath, "Failed to open binary pipeline file");
        }
        else
        {
            struct stat st{};
            if (fstat(fd, &st) != 0 || S_ISDIR(st.st_mode) || st.st_size < 0)
            {
                outError = MakeEmitError("ZRL7004", inputPath, "Invalid binary pipeline file");
            }
            else if (static_cast<uint64_t>(st.st_size) > rc::RenderPipeline::kMaxAssetBytes)
            {
                outError = MakeEmitError("ZRL7005", inputPath, "Binary pipeline file exceeds RenderPipeline::kMaxAssetBytes");
            }
            else
            {
                bytes.resize(static_cast<size_t>(st.st_size));
                size_t offset = 0u;
                readOk        = true;
                while (readOk && offset < bytes.size())
                {
                    const ssize_t n = read(fd, bytes.data() + offset, bytes.size() - offset);
                    if (n <= 0)
                    {
                        readOk   = false;
                        outError = MakeEmitError("ZRL7004", inputPath, "Failed to read binary pipeline file");
                    }
                    else
                    {
                        offset += static_cast<size_t>(n);
                    }
                }
            }
            close(fd);
        }
#endif
        if (readOk)
        {
            std::string loadError;
            if (outPipeline.Load(bytes, registry, loadError))
            {
                ok = true;
            }
            else
            {
                outError = MakeEmitError("ZRL7006", inputPath, loadError.empty() ? "RenderPipeline::Load failed" : loadError);
            }
        }
    }
    return ok;
}

std::string FormatPipelineInspection(const rc::RenderPipeline&    pipeline,
                                     std::string_view             pipelineName,
                                     std::string_view             profileName,
                                     std::span<const std::string> dependencies,
                                     bool                         fromBinary,
                                     std::span<const std::string> requiredPrograms,
                                     std::span<const std::string> authoredFeatures,
                                     std::span<const std::string> deferredChecks)
{
    std::ostringstream out;
    out << "Kind: Feature Graph (" << (fromBinary ? "binary .zenpipeline" : "compiled .zrl source")
        << "; offline composition, not an RDG capture; no GPU device required)\n";
    out << "Pipeline: " << (pipelineName.empty() ? "<unnamed>" : pipelineName) << "\n";
    out << "Profile: " << (profileName.empty() ? "<custom>" : profileName) << "\n";

    out << "Required host types (" << pipeline.inputs.size() << "):\n";
    if (pipeline.inputs.empty())
    {
        out << "  (none)\n";
    }
    else
    {
        for (const rc::RenderPort& port : pipeline.inputs)
        {
            const NameID           hostTypeId = pipeline.registry.HostName(port.type);
            const std::string_view typeName =
                hostTypeId.IsNone() ? std::string_view("<unregistered>") : std::string_view(hostTypeId);
            const char* category = Compiler::IsBuiltinPortType(typeName) ? "built-in" : "custom-host";
            out << "  - " << port.name.CStr() << ": " << typeName << " (" << category << ")\n";
        }
    }

    out << "Required programs (" << requiredPrograms.size() << "):\n";
    if (requiredPrograms.empty())
    {
        out << "  (none - composition-only pipeline)\n";
    }
    else
    {
        for (const std::string& prog : requiredPrograms)
        {
            out << "  - " << prog << "\n";
        }
    }

    if (!authoredFeatures.empty())
    {
        out << "Authored features (" << authoredFeatures.size() << "):\n";
        for (const std::string& feat : authoredFeatures)
        {
            out << "  - " << feat << "\n";
        }
    }

    if (!deferredChecks.empty())
    {
        out << "Deferred device checks (" << deferredChecks.size() << "):\n";
        for (const std::string& check : deferredChecks)
        {
            out << "  - " << check << "\n";
        }
    }

    out << "Required capabilities (" << pipeline.capabilities.size() << "):\n";
    if (pipeline.capabilities.empty())
    {
        out << "  (none)\n";
    }
    else
    {
        for (const NameID cap : pipeline.capabilities)
        {
            out << "  - " << cap.CStr() << "\n";
        }
    }

    out << "Subgraphs (" << pipeline.subgraphs.size() << "):\n";
    if (pipeline.subgraphs.empty())
    {
        out << "  (none)\n";
    }
    else
    {
        for (const rc::RenderSubgraph& sub : pipeline.subgraphs)
        {
            out << "  - " << sub.name.CStr() << " (" << sub.inputs.size() << " inputs, " << sub.outputs.size() << " outputs, "
                << sub.steps.size() << " steps, " << sub.defaults.size() << " defaults)\n";
            for (const rc::RenderStep& step : sub.steps)
            {
                out << "      step " << step.name.CStr() << ": " << step.type.CStr();
                if (step.disabled)
                {
                    out << " [disabled]";
                }
                else if (!step.enabledBy.IsNone())
                {
                    out << " [when " << step.enabledBy.CStr() << "]";
                }
                out << "\n";
                for (const rc::RenderParameter& param : step.parameters)
                {
                    out << "        setting " << param.name.CStr() << " = " << FormatParameterValue(param) << "\n";
                }
            }
            for (const rc::RenderConnection& res : sub.results)
            {
                out << "      result " << res.name.CStr() << " <- " << FormatRenderSource(res.source) << "\n";
            }
        }
    }

    out << "Feature instances (" << pipeline.steps.size() << "):\n";
    if (pipeline.steps.empty())
    {
        out << "  (none)\n";
    }
    else
    {
        for (const rc::RenderStep& step : pipeline.steps)
        {
            out << "  - " << step.name.CStr() << ": " << step.type.CStr();
            if (step.disabled)
            {
                out << " [disabled]";
            }
            else if (!step.enabledBy.IsNone())
            {
                out << " [when " << step.enabledBy.CStr() << "]";
            }
            out << "\n";
            for (const rc::RenderParameter& param : step.parameters)
            {
                out << "      setting " << param.name.CStr() << " = " << FormatParameterValue(param) << "\n";
            }
        }
    }

    out << "Connections:\n";
    bool anyConnection = false;
    for (const rc::RenderStep& step : pipeline.steps)
    {
        for (const rc::RenderConnection& conn : step.inputs)
        {
            anyConnection = true;
            out << "  - " << step.name.CStr() << "." << conn.name.CStr() << " <- " << FormatRenderSource(conn.source) << "\n";
        }
        for (const rc::RenderConnection& bypass : step.bypass)
        {
            anyConnection = true;
            out << "  - " << step.name.CStr() << "." << bypass.name.CStr() << " (bypass) <- "
                << FormatRenderSource(bypass.source) << "\n";
        }
    }
    if (!anyConnection)
    {
        out << "  (none)\n";
    }

    out << "Results (" << pipeline.results.size() << "):\n";
    if (pipeline.results.empty())
    {
        out << "  (none)\n";
    }
    else
    {
        for (const rc::RenderSource& res : pipeline.results)
        {
            out << "  - " << FormatRenderSource(res) << "\n";
        }
    }

    out << "Source dependencies (" << dependencies.size() << "):\n";
    if (dependencies.empty())
    {
        out << "  (none)\n";
    }
    else
    {
        for (const std::string& dep : dependencies)
        {
            out << "  - " << dep << "\n";
        }
    }

    return out.str();
}
} // namespace zen::zrl
