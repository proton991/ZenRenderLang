#include "ZenRenderLang/SourceResolver.h"
#include "Utf8.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <utility>

namespace zen::zrl
{
namespace
{
bool IsAsciiAlpha(char ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

char ToAsciiUpper(char ch)
{
    return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch;
}

char ToAsciiLower(char ch)
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

bool HasWindowsDrivePrefix(std::string_view path)
{
    return path.size() >= 2u && IsAsciiAlpha(path[0]) && path[1] == ':';
}

bool IsValidImportRelativePath(std::string_view importPath, std::string& errorMessage)
{
    bool valid = true;

    if (importPath.empty())
    {
        errorMessage = "Import path must not be empty";
        valid        = false;
    }
    else if (!detail::IsValidUtf8String(importPath))
    {
        errorMessage = "Import path contains invalid UTF-8";
        valid        = false;
    }
    else if (importPath[0] == '/')
    {
        errorMessage = "Import path must be relative, not absolute";
        valid        = false;
    }
    else if (HasWindowsDrivePrefix(importPath))
    {
        errorMessage = "Import path must not contain a Windows drive prefix";
        valid        = false;
    }

    bool prevSlash = false;
    for (size_t i = 0u; valid && i < importPath.size(); ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(importPath[i]);
        if (ch == 0u || ch < 0x20u)
        {
            errorMessage = "Import path contains invalid control or NUL byte";
            valid        = false;
        }
        else if (ch == '\\')
        {
            errorMessage = "Import path must use '/' separators rather than '\\'";
            valid        = false;
        }
        else if (ch == ':')
        {
            errorMessage = "Import path must not contain ':'";
            valid        = false;
        }
        else if (ch == '/')
        {
            if (prevSlash || i + 1u == importPath.size())
            {
                errorMessage = "Import path contains empty path segment";
                valid        = false;
            }
            prevSlash = true;
        }
        else
        {
            prevSlash = false;
        }
    }

    return valid;
}

std::filesystem::path Utf8ToFsPath(std::string_view utf8Path)
{
    const std::u8string_view u8View(reinterpret_cast<const char8_t*>(utf8Path.data()), utf8Path.size());
    return std::filesystem::path(u8View);
}

std::string FsPathToUtf8(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    std::string         result(reinterpret_cast<const char*>(u8.data()), u8.size());
    for (char& ch : result)
    {
        if (ch == '\\')
        {
            ch = '/';
        }
    }
    if (HasWindowsDrivePrefix(result))
    {
        result[0] = ToAsciiUpper(result[0]);
    }
    return result;
}

std::string NormalizeVirtualPath(std::string_view rawPath, bool& outEscapedRoot)
{
    outEscapedRoot = false;

    std::string slashed(rawPath);
    for (char& ch : slashed)
    {
        if (ch == '\\')
        {
            ch = '/';
        }
    }

    std::string prefix;
    size_t      cursor     = 0u;
    bool        isAbsolute = false;

    if (HasWindowsDrivePrefix(slashed))
    {
        prefix.push_back(ToAsciiUpper(slashed[0]));
        prefix.push_back(':');
        cursor = 2u;
        if (cursor < slashed.size() && slashed[cursor] == '/')
        {
            prefix.push_back('/');
            isAbsolute = true;
            ++cursor;
        }
    }
    else if (slashed.size() >= 2u && slashed[0] == '/' && slashed[1] == '/')
    {
        prefix     = "//";
        isAbsolute = true;
        cursor     = 2u;
    }
    else if (!slashed.empty() && slashed[0] == '/')
    {
        prefix     = "/";
        isAbsolute = true;
        cursor     = 1u;
    }

    HeapVector<std::string_view> segments;
    while (cursor < slashed.size())
    {
        while (cursor < slashed.size() && slashed[cursor] == '/')
        {
            ++cursor;
        }
        const size_t segStart = cursor;
        while (cursor < slashed.size() && slashed[cursor] != '/')
        {
            ++cursor;
        }
        const std::string_view seg(slashed.data() + segStart, cursor - segStart);
        if (!seg.empty() && seg != ".")
        {
            if (seg == "..")
            {
                if (!segments.empty() && segments.back() != "..")
                {
                    segments.pop_back();
                }
                else
                {
                    outEscapedRoot = true;
                    if (!isAbsolute)
                    {
                        segments.push_back(seg);
                    }
                }
            }
            else
            {
                segments.push_back(seg);
            }
        }
    }

    std::string result = prefix;
    for (size_t i = 0u; i < segments.size(); ++i)
    {
        if (i > 0u)
        {
            result.push_back('/');
        }
        result.append(segments[i]);
    }
    return result;
}

std::string VirtualParentDir(std::string_view normalizedPath)
{
    std::string  parent;
    const size_t slashPos = normalizedPath.rfind('/');
    if (slashPos != std::string_view::npos)
    {
        if (slashPos == 0u)
        {
            parent = "/";
        }
        else if (slashPos == 2u && HasWindowsDrivePrefix(normalizedPath))
        {
            parent = std::string(normalizedPath.substr(0u, 3u));
        }
        else
        {
            parent = std::string(normalizedPath.substr(0u, slashPos));
        }
    }
    return parent;
}

std::string JoinVirtualPaths(std::string_view baseDir, std::string_view relativePath)
{
    std::string joined;
    if (baseDir.empty())
    {
        joined = std::string(relativePath);
    }
    else if (baseDir.back() == '/')
    {
        joined = std::string(baseDir);
        joined.append(relativePath);
    }
    else
    {
        joined = std::string(baseDir);
        joined.push_back('/');
        joined.append(relativePath);
    }
    return joined;
}

bool PathsEqual(std::string_view lhs, std::string_view rhs, bool caseInsensitiveAscii)
{
    bool equal = lhs.size() == rhs.size();
    for (size_t i = 0u; equal && i < lhs.size(); ++i)
    {
        const char a = caseInsensitiveAscii ? ToAsciiLower(lhs[i]) : lhs[i];
        const char b = caseInsensitiveAscii ? ToAsciiLower(rhs[i]) : rhs[i];
        if (a != b)
        {
            equal = false;
        }
    }
    return equal;
}

bool IsPathWithinRoot(std::string_view canonicalCandidate, std::string_view canonicalRoot, bool caseInsensitiveAscii)
{
    bool inside = false;
    if (canonicalRoot.empty())
    {
        const bool startsParent =
            canonicalCandidate == ".." || (canonicalCandidate.size() >= 3u && canonicalCandidate.substr(0u, 3u) == "../");
        const bool isAbs =
            !canonicalCandidate.empty() && (canonicalCandidate[0] == '/' || HasWindowsDrivePrefix(canonicalCandidate));
        inside = !startsParent && !isAbs;
    }
    else
    {
        std::string_view rootView = canonicalRoot;
        const bool       rootIsSlash =
            rootView == "/" || (rootView.size() == 3u && HasWindowsDrivePrefix(rootView) && rootView[2] == '/');
        while (!rootIsSlash && rootView.size() > 1u && rootView.back() == '/')
        {
            rootView.remove_suffix(1u);
        }

        if (canonicalCandidate.size() >= rootView.size())
        {
            const std::string_view prefix = canonicalCandidate.substr(0u, rootView.size());
            if (PathsEqual(prefix, rootView, caseInsensitiveAscii))
            {
                if (rootIsSlash || canonicalCandidate.size() == rootView.size())
                {
                    inside = true;
                }
                else if (canonicalCandidate[rootView.size()] == '/')
                {
                    inside = true;
                }
            }
        }
    }
    return inside;
}

bool IsPathWithinAnyRoot(std::string_view               canonicalCandidate,
                         const HeapVector<std::string>& canonicalRoots,
                         bool                           caseInsensitiveAscii)
{
    bool inside = false;
    for (const std::string& root : canonicalRoots)
    {
        if (IsPathWithinRoot(canonicalCandidate, root, caseInsensitiveAscii))
        {
            inside = true;
            break;
        }
    }
    return inside;
}

std::string CanonicalizeFsPathImpl(const std::filesystem::path& fsPath)
{
    std::error_code       ec;
    std::filesystem::path resolved = std::filesystem::weakly_canonical(fsPath, ec);
    if (ec)
    {
        resolved = fsPath.lexically_normal();
    }
    return FsPathToUtf8(resolved);
}

SourceResolveResult ReadFsFileBounded(const std::filesystem::path& fsPath, std::string canonicalPath, size_t maxBytes)
{
    SourceResolveResult result;
    result.canonicalPath = std::move(canonicalPath);

    std::error_code ec;
    const bool      exists = std::filesystem::exists(fsPath, ec);
    if (ec || !exists)
    {
        result.status       = SourceResolveStatus::eNotFound;
        result.errorMessage = "File not found";
    }
    else if (!std::filesystem::is_regular_file(fsPath, ec) || ec)
    {
        result.status       = SourceResolveStatus::eIoError;
        result.errorMessage = "Target path is not a regular file";
    }
    else
    {
        const uintmax_t fileSize = std::filesystem::file_size(fsPath, ec);
        if (!ec && fileSize > static_cast<uintmax_t>(maxBytes))
        {
            result.status       = SourceResolveStatus::eTooLarge;
            result.errorMessage = "Source file exceeds configured byte limit";
        }
        else
        {
            std::ifstream stream(fsPath, std::ios::binary);
            if (!stream.is_open())
            {
                result.status       = SourceResolveStatus::eIoError;
                result.errorMessage = "Unable to open source file";
            }
            else
            {
                std::string            buffer;
                std::array<char, 4096> chunk{};
                bool                   tooLarge = false;
                bool                   readErr  = false;

                while (!tooLarge && !readErr)
                {
                    stream.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                    const std::streamsize got = stream.gcount();
                    if (got > 0)
                    {
                        const size_t gotBytes = static_cast<size_t>(got);
                        if (gotBytes > maxBytes - buffer.size())
                        {
                            tooLarge = true;
                        }
                        else
                        {
                            buffer.append(chunk.data(), gotBytes);
                        }
                    }

                    if (stream.eof())
                    {
                        break;
                    }
                    if (stream.fail())
                    {
                        readErr = true;
                    }
                }

                if (tooLarge)
                {
                    result.status       = SourceResolveStatus::eTooLarge;
                    result.errorMessage = "Source file exceeds configured byte limit";
                }
                else if (readErr)
                {
                    result.status       = SourceResolveStatus::eIoError;
                    result.errorMessage = "Failed reading source file";
                }
                else
                {
                    result.status = SourceResolveStatus::eOk;
                    result.text   = std::move(buffer);
                }
            }
        }
    }

    return result;
}
} // namespace

std::string FileSystemSourceResolver::CanonicalizePath(std::string_view path) const
{
    std::string result;
    if (!path.empty() && detail::IsValidUtf8String(path))
    {
        result = CanonicalizeFsPathImpl(Utf8ToFsPath(path));
    }
    return result;
}

SourceResolveResult FileSystemSourceResolver::ReadFile(std::string_view path, size_t maxBytes) const
{
    SourceResolveResult result;
    if (path.empty() || !detail::IsValidUtf8String(path) || path.find('\0') != std::string_view::npos)
    {
        result.status       = SourceResolveStatus::eInvalidPath;
        result.errorMessage = "Invalid UTF-8 file path";
    }
    else
    {
        const std::filesystem::path fsPath = Utf8ToFsPath(path);
        const std::string           canon  = CanonicalizeFsPathImpl(fsPath);
        result                             = ReadFsFileBounded(fsPath, canon, maxBytes);
    }
    return result;
}

SourceResolveResult FileSystemSourceResolver::ResolveImport(std::string_view             declaringFile,
                                                            std::string_view             importPath,
                                                            std::span<const std::string> importRoots,
                                                            size_t                       maxBytes) const
{
#ifdef _WIN32
    constexpr bool kCaseInsensitivePaths = true;
#else
    constexpr bool kCaseInsensitivePaths = false;
#endif

    SourceResolveResult result;
    std::string         validationError;

    if (!IsValidImportRelativePath(importPath, validationError))
    {
        result.status       = SourceResolveStatus::eInvalidPath;
        result.errorMessage = std::move(validationError);
    }
    else
    {
        HeapVector<std::string> allowedRoots;
        for (const std::string& root : importRoots)
        {
            if (!root.empty() && detail::IsValidUtf8String(root))
            {
                allowedRoots.push_back(CanonicalizeFsPathImpl(Utf8ToFsPath(root)));
            }
        }

        std::filesystem::path declaringDir;
        bool                  hasDeclaringDir = false;
        if (!declaringFile.empty() && detail::IsValidUtf8String(declaringFile))
        {
            const std::filesystem::path declPath = Utf8ToFsPath(declaringFile);
            declaringDir                         = declPath.parent_path();
            if (declaringDir.empty())
            {
                std::error_code ec;
                declaringDir = std::filesystem::current_path(ec);
            }
            hasDeclaringDir = !declaringDir.empty();
            if (hasDeclaringDir)
            {
                const std::string canonDeclDir = CanonicalizeFsPathImpl(declaringDir);
                if (!IsPathWithinAnyRoot(canonDeclDir, allowedRoots, kCaseInsensitivePaths))
                {
                    allowedRoots.push_back(canonDeclDir);
                }
            }
        }

        const std::filesystem::path relFsPath = Utf8ToFsPath(importPath);
        bool                        resolved  = false;
        bool                        escaped   = false;

        if (hasDeclaringDir)
        {
            const std::filesystem::path candidatePath = (declaringDir / relFsPath).lexically_normal();
            const std::string           lexCanon      = CanonicalizeFsPathImpl(candidatePath);
            if (!IsPathWithinAnyRoot(lexCanon, allowedRoots, kCaseInsensitivePaths))
            {
                escaped = true;
            }
            else
            {
                std::error_code ec;
                if (std::filesystem::exists(candidatePath, ec) && !ec)
                {
                    const std::filesystem::path realPath = std::filesystem::canonical(candidatePath, ec);
                    const std::string           realUtf8 = ec ? lexCanon : FsPathToUtf8(realPath);
                    if (!IsPathWithinAnyRoot(realUtf8, allowedRoots, kCaseInsensitivePaths))
                    {
                        result.status       = SourceResolveStatus::eOutsideRoots;
                        result.errorMessage = "Import path escapes allowed import roots";
                    }
                    else
                    {
                        result = ReadFsFileBounded(ec ? candidatePath : realPath, realUtf8, maxBytes);
                    }
                    resolved = true;
                }
            }
        }

        for (size_t i = 0u; !resolved && i < importRoots.size(); ++i)
        {
            if (importRoots[i].empty() || !detail::IsValidUtf8String(importRoots[i]))
            {
                continue;
            }
            const std::filesystem::path rootPath      = Utf8ToFsPath(importRoots[i]);
            const std::string           canonRoot     = CanonicalizeFsPathImpl(rootPath);
            const std::filesystem::path candidatePath = (rootPath / relFsPath).lexically_normal();
            const std::string           lexCanon      = CanonicalizeFsPathImpl(candidatePath);

            if (!IsPathWithinRoot(lexCanon, canonRoot, kCaseInsensitivePaths))
            {
                escaped = true;
                continue;
            }

            std::error_code ec;
            if (std::filesystem::exists(candidatePath, ec) && !ec)
            {
                const std::filesystem::path realPath = std::filesystem::canonical(candidatePath, ec);
                const std::string           realUtf8 = ec ? lexCanon : FsPathToUtf8(realPath);
                if (!IsPathWithinRoot(realUtf8, canonRoot, kCaseInsensitivePaths))
                {
                    result.status       = SourceResolveStatus::eOutsideRoots;
                    result.errorMessage = "Import path escapes configured import root";
                }
                else
                {
                    result = ReadFsFileBounded(ec ? candidatePath : realPath, realUtf8, maxBytes);
                }
                resolved = true;
            }
        }

        if (!resolved)
        {
            if (escaped)
            {
                result.status       = SourceResolveStatus::eOutsideRoots;
                result.errorMessage = "Import path escapes allowed import roots";
            }
            else
            {
                result.status       = SourceResolveStatus::eNotFound;
                result.errorMessage = "Imported file not found";
            }
        }
    }

    return result;
}

bool MemorySourceResolver::AddFile(std::string_view path, std::string text)
{
    bool added = false;
    if (!path.empty() && detail::IsValidUtf8String(path) && path.find('\0') == std::string_view::npos)
    {
        bool              escaped = false;
        const std::string canon   = NormalizeVirtualPath(path, escaped);
        if (!escaped && !canon.empty())
        {
            bool updated = false;
            for (Entry& entry : m_entries)
            {
                if (entry.canonicalPath == canon)
                {
                    entry.text = std::move(text);
                    updated    = true;
                    break;
                }
            }
            if (!updated)
            {
                Entry entry;
                entry.canonicalPath = canon;
                entry.text          = std::move(text);
                m_entries.push_back(std::move(entry));
            }
            added = true;
        }
    }
    return added;
}

void MemorySourceResolver::Clear()
{
    m_entries.clear();
}

std::string MemorySourceResolver::CanonicalizePath(std::string_view path) const
{
    std::string result;
    if (!path.empty() && detail::IsValidUtf8String(path))
    {
        bool escaped = false;
        result       = NormalizeVirtualPath(path, escaped);
    }
    return result;
}

SourceResolveResult MemorySourceResolver::ReadFile(std::string_view path, size_t maxBytes) const
{
    SourceResolveResult result;
    if (path.empty() || !detail::IsValidUtf8String(path) || path.find('\0') != std::string_view::npos)
    {
        result.status       = SourceResolveStatus::eInvalidPath;
        result.errorMessage = "Invalid UTF-8 file path";
    }
    else
    {
        bool              escaped = false;
        const std::string canon   = NormalizeVirtualPath(path, escaped);
        result.canonicalPath      = canon;

        bool found                = false;
        for (const Entry& entry : m_entries)
        {
            if (entry.canonicalPath == canon)
            {
                found = true;
                if (entry.text.size() > maxBytes)
                {
                    result.status       = SourceResolveStatus::eTooLarge;
                    result.errorMessage = "Source file exceeds configured byte limit";
                }
                else
                {
                    result.status = SourceResolveStatus::eOk;
                    result.text   = entry.text;
                }
                break;
            }
        }
        if (!found)
        {
            result.status       = SourceResolveStatus::eNotFound;
            result.errorMessage = "File not found in memory resolver";
        }
    }
    return result;
}

SourceResolveResult MemorySourceResolver::ResolveImport(std::string_view             declaringFile,
                                                        std::string_view             importPath,
                                                        std::span<const std::string> importRoots,
                                                        size_t                       maxBytes) const
{
    SourceResolveResult result;
    std::string         validationError;

    if (!IsValidImportRelativePath(importPath, validationError))
    {
        result.status       = SourceResolveStatus::eInvalidPath;
        result.errorMessage = std::move(validationError);
    }
    else
    {
        HeapVector<std::string> allowedRoots;
        for (const std::string& root : importRoots)
        {
            if (detail::IsValidUtf8String(root))
            {
                bool              rootEscaped = false;
                const std::string canonRoot   = NormalizeVirtualPath(root, rootEscaped);
                if (!rootEscaped)
                {
                    allowedRoots.push_back(canonRoot);
                }
            }
        }

        bool        declEscaped = false;
        std::string declDir;
        if (!declaringFile.empty() && detail::IsValidUtf8String(declaringFile))
        {
            const std::string canonDecl = NormalizeVirtualPath(declaringFile, declEscaped);
            declDir                     = VirtualParentDir(canonDecl);
            if (!IsPathWithinAnyRoot(declDir, allowedRoots, false))
            {
                allowedRoots.push_back(declDir);
            }
        }
        else if (allowedRoots.empty())
        {
            allowedRoots.push_back("");
        }

        bool resolved = false;
        bool escaped  = false;

        // 1. Check relative to declaring file's directory first.
        {
            bool              candEscaped = false;
            const std::string joined      = JoinVirtualPaths(declDir, importPath);
            const std::string candidate   = NormalizeVirtualPath(joined, candEscaped);
            if (candEscaped || !IsPathWithinAnyRoot(candidate, allowedRoots, false))
            {
                escaped = true;
            }
            else
            {
                for (const Entry& entry : m_entries)
                {
                    if (entry.canonicalPath == candidate)
                    {
                        result.canonicalPath = entry.canonicalPath;
                        if (entry.text.size() > maxBytes)
                        {
                            result.status       = SourceResolveStatus::eTooLarge;
                            result.errorMessage = "Source file exceeds configured byte limit";
                        }
                        else
                        {
                            result.status = SourceResolveStatus::eOk;
                            result.text   = entry.text;
                        }
                        resolved = true;
                        break;
                    }
                }
            }
        }

        // 2. Check configured import roots in declaration order.
        for (size_t i = 0u; !resolved && i < importRoots.size(); ++i)
        {
            if (!detail::IsValidUtf8String(importRoots[i]))
            {
                continue;
            }
            bool              rootEscaped = false;
            const std::string canonRoot   = NormalizeVirtualPath(importRoots[i], rootEscaped);
            if (rootEscaped)
            {
                continue;
            }
            bool              candEscaped = false;
            const std::string joined      = JoinVirtualPaths(canonRoot, importPath);
            const std::string candidate   = NormalizeVirtualPath(joined, candEscaped);
            if (candEscaped || !IsPathWithinRoot(candidate, canonRoot, false))
            {
                escaped = true;
                continue;
            }
            for (const Entry& entry : m_entries)
            {
                if (entry.canonicalPath == candidate)
                {
                    result.canonicalPath = entry.canonicalPath;
                    if (entry.text.size() > maxBytes)
                    {
                        result.status       = SourceResolveStatus::eTooLarge;
                        result.errorMessage = "Source file exceeds configured byte limit";
                    }
                    else
                    {
                        result.status = SourceResolveStatus::eOk;
                        result.text   = entry.text;
                    }
                    resolved = true;
                    break;
                }
            }
        }

        if (!resolved)
        {
            if (escaped)
            {
                result.status       = SourceResolveStatus::eOutsideRoots;
                result.errorMessage = "Import path escapes allowed import roots";
            }
            else
            {
                result.status       = SourceResolveStatus::eNotFound;
                result.errorMessage = "Imported file not found";
            }
        }
    }

    return result;
}
} // namespace zen::zrl
