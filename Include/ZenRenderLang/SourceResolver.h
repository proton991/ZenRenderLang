#pragma once

#include "ZenFoundation/Templates/HeapVector.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace zen::zrl
{
enum class SourceResolveStatus : uint8_t
{
    eOk           = 0,
    eNotFound     = 1,
    eInvalidPath  = 2,
    eOutsideRoots = 3,
    eTooLarge     = 4,
    eIoError      = 5
};

struct SourceResolveResult
{
    SourceResolveStatus status{SourceResolveStatus::eNotFound};
    std::string         canonicalPath;
    std::string         text;
    std::string         errorMessage;
};

class SourceResolver
{
public:
    virtual ~SourceResolver()                                                              = default;

    virtual std::string         CanonicalizePath(std::string_view path) const              = 0;
    virtual SourceResolveResult ReadFile(std::string_view path, size_t maxBytes) const     = 0;
    virtual SourceResolveResult ResolveImport(std::string_view             declaringFile,
                                              std::string_view             importPath,
                                              std::span<const std::string> importRoots,
                                              size_t                       maxBytes) const = 0;
};

class FileSystemSourceResolver final : public SourceResolver
{
public:
    std::string         CanonicalizePath(std::string_view path) const override;
    SourceResolveResult ReadFile(std::string_view path, size_t maxBytes) const override;
    SourceResolveResult ResolveImport(std::string_view             declaringFile,
                                      std::string_view             importPath,
                                      std::span<const std::string> importRoots,
                                      size_t                       maxBytes) const override;
};

class MemorySourceResolver final : public SourceResolver
{
public:
    bool AddFile(std::string_view path, std::string text);
    void Clear();

    std::string         CanonicalizePath(std::string_view path) const override;
    SourceResolveResult ReadFile(std::string_view path, size_t maxBytes) const override;
    SourceResolveResult ResolveImport(std::string_view             declaringFile,
                                      std::string_view             importPath,
                                      std::span<const std::string> importRoots,
                                      size_t                       maxBytes) const override;

private:
    struct Entry
    {
        std::string canonicalPath;
        std::string text;
    };

    HeapVector<Entry> m_entries;
};
} // namespace zen::zrl
