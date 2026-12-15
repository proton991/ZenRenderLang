#pragma once

#include "ZenRHI/RHIFormat.h"
#include <array>
#include <string_view>

namespace zen::zrl::detail
{
struct FormatNameEntry
{
    std::string_view name;
    DataFormat       format;
};

inline constexpr std::array<FormatNameEntry, 52> kDataFormatTable      = {{
    {"R8UNORM", DataFormat::eR8UNORM},
    {"R8UInt", DataFormat::eR8UInt},
    {"R8G8B8SRGB", DataFormat::eR8G8B8SRGB},
    {"R8G8B8UNORM", DataFormat::eR8G8B8UNORM},
    {"R8G8B8A8UInt", DataFormat::eR8G8B8A8UInt},
    {"R8G8B8A8SRGB", DataFormat::eR8G8B8A8SRGB},
    {"R8G8B8A8UNORM", DataFormat::eR8G8B8A8UNORM},
    {"B8G8R8A8UNORM", DataFormat::eB8G8R8A8UNORM},
    {"B8G8R8A8SRGB", DataFormat::eB8G8R8A8SRGB},
    {"R16UInt", DataFormat::eR16UInt},
    {"R16SInt", DataFormat::eR16SInt},
    {"R16SFloat", DataFormat::eR16SFloat},
    {"R16G16UNORM", DataFormat::eR16G16UNORM},
    {"R16G16UInt", DataFormat::eR16G16UInt},
    {"R16G16SInt", DataFormat::eR16G16SInt},
    {"R16G16SFloat", DataFormat::eR16G16SFloat},
    {"R16G16B16UInt", DataFormat::eR16G16B16UInt},
    {"R16G16B16SInt", DataFormat::eR16G16B16SInt},
    {"R16G16B16SFloat", DataFormat::eR16G16B16SFloat},
    {"R16G16B16A16UInt", DataFormat::eR16G16B16A16UInt},
    {"R16G16B16A16SInt", DataFormat::eR16G16B16A16SInt},
    {"R16G16B16A16SFloat", DataFormat::eR16G16B16A16SFloat},
    {"R32UInt", DataFormat::eR32UInt},
    {"R32SInt", DataFormat::eR32SInt},
    {"R32SFloat", DataFormat::eR32SFloat},
    {"R32G32UInt", DataFormat::eR32G32UInt},
    {"R32G32SInt", DataFormat::eR32G32SInt},
    {"R32G32SFloat", DataFormat::eR32G32SFloat},
    {"R32G32B32UInt", DataFormat::eR32G32B32UInt},
    {"R32G32B32SInt", DataFormat::eR32G32B32SInt},
    {"R32G32B32SFloat", DataFormat::eR32G32B32SFloat},
    {"R32G32B32A32UInt", DataFormat::eR32G32B32A32UInt},
    {"R32G32B32A32SInt", DataFormat::eR32G32B32A32SInt},
    {"R32G32B32A32SFloat", DataFormat::eR32G32B32A32SFloat},
    {"R64UInt", DataFormat::eR64UInt},
    {"R64SInt", DataFormat::eR64SInt},
    {"R64SFloat", DataFormat::eR64SFloat},
    {"R64G64UInt", DataFormat::eR64G64UInt},
    {"R64G64SInt", DataFormat::eR64G64SInt},
    {"R64G64SFloat", DataFormat::eR64G64SFloat},
    {"R64G64B64UInt", DataFormat::eR64G64B64UInt},
    {"R64G64B64SInt", DataFormat::eR64G64B64SInt},
    {"R64G64B64SFloat", DataFormat::eR64G64B64SFloat},
    {"R64G64B64A64UInt", DataFormat::eR64G64B64A64UInt},
    {"R64G64B64A64SInt", DataFormat::eR64G64B64A64SInt},
    {"R64G64B64A64SFloat", DataFormat::eR64G64B64A64SFloat},
    {"D16UNORM", DataFormat::eD16UNORM},
    {"D32SFloat", DataFormat::eD32SFloat},
    {"S8UInt", DataFormat::eS8UInt},
    {"D16UNORMS8UInt", DataFormat::eD16UNORMS8UInt},
    {"D24UNORMS8UInt", DataFormat::eD24UNORMS8UInt},
    {"D32SFloatS8UInt", DataFormat::eD32SFloatS8UInt},
}};

inline constexpr std::array<FormatNameEntry, 8> kCompressedFormatTable = {{
    {"BC4UNORMBlock", DataFormat::eBC4UNORMBlock},
    {"BC4SNORMBlock", DataFormat::eBC4SNORMBlock},
    {"BC5UNORMBlock", DataFormat::eBC5UNORMBlock},
    {"BC5SNORMBlock", DataFormat::eBC5SNORMBlock},
    {"BC6HUFloatBlock", DataFormat::eBC6HUFloatBlock},
    {"BC6HSFloatBlock", DataFormat::eBC6HSFloatBlock},
    {"BC7UNORMBlock", DataFormat::eBC7UNORMBlock},
    {"BC7SRGBBlock", DataFormat::eBC7SRGBBlock},
}};

inline bool ParseDataFormatName(std::string_view name, DataFormat& outFormat)
{
    bool found = false;
    outFormat  = DataFormat::eUndefined;
    for (const FormatNameEntry& entry : kDataFormatTable)
    {
        if (entry.name == name)
        {
            outFormat = entry.format;
            found     = true;
            break;
        }
    }
    if (!found)
    {
        for (const FormatNameEntry& entry : kCompressedFormatTable)
        {
            if (entry.name == name)
            {
                outFormat = entry.format;
                found     = true;
                break;
            }
        }
    }
    return found;
}
} // namespace zen::zrl::detail
