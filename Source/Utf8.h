#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace zen::zrl::detail
{
inline bool DecodeUtf8Sequence(std::string_view text, size_t offset, size_t& outByteLength, uint32_t& outCodepoint)
{
    bool valid    = false;
    outByteLength = 1u;
    outCodepoint  = 0u;

    if (offset < text.size())
    {
        const uint8_t b0 = static_cast<uint8_t>(text[offset]);
        if (b0 < 0x80u)
        {
            outByteLength = 1u;
            outCodepoint  = b0;
            valid         = true;
        }
        else if (b0 >= 0xC2u && b0 <= 0xDFu)
        {
            if (offset + 1u < text.size())
            {
                const uint8_t b1 = static_cast<uint8_t>(text[offset + 1u]);
                if ((b1 & 0xC0u) == 0x80u)
                {
                    outByteLength = 2u;
                    outCodepoint  = (static_cast<uint32_t>(b0 & 0x1Fu) << 6u) | static_cast<uint32_t>(b1 & 0x3Fu);
                    valid         = true;
                }
            }
        }
        else if (b0 >= 0xE0u && b0 <= 0xEFu)
        {
            if (offset + 2u < text.size())
            {
                const uint8_t b1   = static_cast<uint8_t>(text[offset + 1u]);
                const uint8_t b2   = static_cast<uint8_t>(text[offset + 2u]);
                const bool    b1Ok = (b0 == 0xE0u) ? (b1 >= 0xA0u && b1 <= 0xBFu)
                                   : (b0 == 0xEDu) ? (b1 >= 0x80u && b1 <= 0x9Fu)
                                                   : ((b1 & 0xC0u) == 0x80u);
                const bool    b2Ok = (b2 & 0xC0u) == 0x80u;
                if (b1Ok && b2Ok)
                {
                    outByteLength = 3u;
                    outCodepoint  = (static_cast<uint32_t>(b0 & 0x0Fu) << 12u) | (static_cast<uint32_t>(b1 & 0x3Fu) << 6u)
                                  | static_cast<uint32_t>(b2 & 0x3Fu);
                    valid         = true;
                }
            }
        }
        else if (b0 >= 0xF0u && b0 <= 0xF4u)
        {
            if (offset + 3u < text.size())
            {
                const uint8_t b1   = static_cast<uint8_t>(text[offset + 1u]);
                const uint8_t b2   = static_cast<uint8_t>(text[offset + 2u]);
                const uint8_t b3   = static_cast<uint8_t>(text[offset + 3u]);
                const bool    b1Ok = (b0 == 0xF0u) ? (b1 >= 0x90u && b1 <= 0xBFu)
                                   : (b0 == 0xF4u) ? (b1 >= 0x80u && b1 <= 0x8Fu)
                                                   : ((b1 & 0xC0u) == 0x80u);
                const bool    b2Ok = (b2 & 0xC0u) == 0x80u;
                const bool    b3Ok = (b3 & 0xC0u) == 0x80u;
                if (b1Ok && b2Ok && b3Ok)
                {
                    outByteLength = 4u;
                    outCodepoint  = (static_cast<uint32_t>(b0 & 0x07u) << 18u) | (static_cast<uint32_t>(b1 & 0x3Fu) << 12u)
                                  | (static_cast<uint32_t>(b2 & 0x3Fu) << 6u) | static_cast<uint32_t>(b3 & 0x3Fu);
                    valid         = true;
                }
            }
        }
    }

    return valid;
}

inline bool IsValidUtf8String(std::string_view text)
{
    bool   valid  = true;
    size_t offset = 0u;
    while (valid && offset < text.size())
    {
        size_t   byteLen    = 0u;
        uint32_t codepoint  = 0u;
        valid               = DecodeUtf8Sequence(text, offset, byteLen, codepoint);
        offset             += byteLen;
    }
    return valid;
}
} // namespace zen::zrl::detail
