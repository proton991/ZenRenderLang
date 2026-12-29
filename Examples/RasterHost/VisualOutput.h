#pragma once

#include "ZenFoundation/Templates/HeapVector.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace zen::zrl::raster_host
{
struct VisualTarget
{
    std::string         name;
    uint32_t            width{0u};
    uint32_t            height{0u};
    uint64_t            hash{0u};
    HeapVector<uint8_t> rgbaPixels;
};

bool IsVisualOutputSupported();

bool IsInteractiveStdout();

bool ValidateImageByteSize(uint32_t width, uint32_t height, uint32_t& outStride, uint32_t& outByteCount);

bool ValidatePngOutputPath(std::string_view outputPath, std::string_view zrlPath, std::string& outError);

std::string MakeTargetOutputPath(std::string_view baseOutputPath, size_t targetIndex);

bool SaveTargetsAsPng(const HeapVector<VisualTarget>& targets,
                      std::string_view                baseOutputPath,
                      std::string_view                zrlPath,
                      std::string&                    outError);

bool ShowTargetsPreviewWindow(std::string_view titleContext, const HeapVector<VisualTarget>& targets, std::string& outError);
} // namespace zen::zrl::raster_host
