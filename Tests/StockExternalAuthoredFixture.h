#pragma once

#include <string>
#include <string_view>

namespace zen::zrl::test
{
// Builds a stock-shaped ZRL source injecting a pass-defined authored feature (`ExternalStockOverlay`)
// between `Debug.color` and `Presentation.color`. Valid for generic Renderer compilation, but MUST be
// rejected by trusted stock scene policy (`RendererServer::ConfigureScenePipeline` / native-only registry).
inline bool BuildStockWithExternalAuthoredFeature(std::string_view flatStockZrl, std::string& outSource)
{
    outSource.clear();
    const std::string_view presNeedle = "    step Presentation: Presentation\n    {\n"
                                        "        presentation = presentation;\n"
                                        "        color        = Debug.color;\n"
                                        "    }";
    const size_t           presPos    = flatStockZrl.find(presNeedle);
    bool                   ok         = presPos != std::string_view::npos;
    if (ok)
    {
        outSource = "feature ExternalStockOverlay\n"
                    "{\n"
                    "    input  srcColor: texture;\n"
                    "    output color:    texture;\n"
                    "    transient staged: texture\n"
                    "    {\n"
                    "        extent: (srcColor.width, srcColor.height);\n"
                    "        format: srcColor.format;\n"
                    "        usage:  [TransferSrc, TransferDst];\n"
                    "    };\n"
                    "    version stagedWritten = next(staged);\n"
                    "    pass CopyColor: transfer\n"
                    "    {\n"
                    "        copy_texture(srcColor -> stagedWritten);\n"
                    "    }\n"
                    "    output color = stagedWritten;\n"
                    "}\n\n";
        outSource.append(flatStockZrl);

        const size_t injectedPos = outSource.find(presNeedle);
        if (injectedPos == std::string::npos)
        {
            outSource.clear();
            ok = false;
        }
        else
        {
            outSource.replace(injectedPos, presNeedle.size(),
                              "    step ExternalOverlay: ExternalStockOverlay\n"
                              "    {\n"
                              "        srcColor = Debug.color;\n"
                              "    }\n\n"
                              "    step Presentation: Presentation\n"
                              "    {\n"
                              "        presentation = presentation;\n"
                              "        color        = ExternalOverlay.color;\n"
                              "    }");
        }
    }
    return ok;
}
} // namespace zen::zrl::test
