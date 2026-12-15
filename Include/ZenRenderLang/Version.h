#pragma once

#include <cstdint>
#include <string_view>

namespace zen::zrl
{
inline constexpr uint32_t         kVersionMajor    = 0;
inline constexpr uint32_t         kVersionMinor    = 2;
inline constexpr uint32_t         kVersionPatch    = 0;
inline constexpr std::string_view kVersionString   = "0.2.0";
inline constexpr std::string_view kReleaseSeries   = "0.2";
inline constexpr std::string_view kSourceExtension = ".zrl";
} // namespace zen::zrl
