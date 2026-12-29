#include "VisualOutput.h"

#include <cmath>
#include <cstdio>
#include <limits>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#    include <wincodec.h>
#endif

namespace zen::zrl::raster_host
{
namespace
{
char AsciiToLower(char ch)
{
    char lower = ch;
    if (ch >= 'A' && ch <= 'Z')
    {
        lower = static_cast<char>(ch - 'A' + 'a');
    }
    return lower;
}

bool EndsWithPngCaseInsensitive(std::string_view name)
{
    bool matches = false;
    if (name.size() >= 4u)
    {
        const size_t base = name.size() - 4u;
        matches           = name[base] == '.' && AsciiToLower(name[base + 1u]) == 'p' && AsciiToLower(name[base + 2u]) == 'n'
                         && AsciiToLower(name[base + 3u]) == 'g';
    }
    return matches;
}

bool ConvertRgbaToBgra(const HeapVector<uint8_t>& rgba, uint32_t expectedBytes, HeapVector<uint8_t>& outBgra)
{
    bool ok = (expectedBytes % 4u) == 0u && rgba.size() == static_cast<size_t>(expectedBytes);
    if (ok)
    {
        outBgra.resize(rgba.size());
        for (size_t i = 0u; i < rgba.size(); i += 4u)
        {
            outBgra[i + 0u] = rgba[i + 2u];
            outBgra[i + 1u] = rgba[i + 1u];
            outBgra[i + 2u] = rgba[i + 0u];
            outBgra[i + 3u] = rgba[i + 3u];
        }
    }
    return ok;
}

#ifdef _WIN32
template <typename T> class ComPtr
{
public:
    ComPtr() = default;

    ~ComPtr()
    {
        Reset();
    }

    ComPtr(const ComPtr&)            = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    void Reset()
    {
        if (m_ptr != nullptr)
        {
            m_ptr->Release();
            m_ptr = nullptr;
        }
    }

    T* Get() const
    {
        return m_ptr;
    }

    T* operator->() const
    {
        return m_ptr;
    }

    T** Put()
    {
        Reset();
        return &m_ptr;
    }

    explicit operator bool() const
    {
        return m_ptr != nullptr;
    }

private:
    T* m_ptr{nullptr};
};

class ScopedComInit
{
public:
    ScopedComInit()
    {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        m_shouldUninit   = SUCCEEDED(hr);
        m_ok             = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
    }

    ~ScopedComInit()
    {
        if (m_shouldUninit)
        {
            CoUninitialize();
        }
    }

    ScopedComInit(const ScopedComInit&)            = delete;
    ScopedComInit& operator=(const ScopedComInit&) = delete;

    bool IsOk() const
    {
        return m_ok;
    }

private:
    bool m_ok{false};
    bool m_shouldUninit{false};
};

bool Utf8ToWide(std::string_view utf8, std::wstring& outWide)
{
    bool ok = false;
    outWide.clear();
    if (!utf8.empty() && utf8.size() <= static_cast<size_t>(std::numeric_limits<int>::max()))
    {
        const int srcLen  = static_cast<int>(utf8.size());
        const int wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), srcLen, nullptr, 0);
        if (wideLen > 0)
        {
            outWide.resize(static_cast<size_t>(wideLen));
            const int written =
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), srcLen, outWide.data(), wideLen);
            ok = written == wideLen;
            if (!ok)
            {
                outWide.clear();
            }
        }
    }
    return ok;
}

bool GetNormalizedFullPathW(const std::wstring& path, std::wstring& outFullPath)
{
    bool ok = false;
    outFullPath.clear();
    const DWORD needed = GetFullPathNameW(path.c_str(), 0u, nullptr, nullptr);
    if (needed > 0u)
    {
        outFullPath.resize(static_cast<size_t>(needed));
        const DWORD written = GetFullPathNameW(path.c_str(), needed, outFullPath.data(), nullptr);
        if (written > 0u && written < needed)
        {
            outFullPath.resize(static_cast<size_t>(written));
            ok = true;
        }
        else
        {
            outFullPath.clear();
        }
    }
    return ok;
}

std::string FormatHResultError(std::string_view action, std::string_view path, HRESULT hr)
{
    char buffer[128];
    std::snprintf(buffer, sizeof(buffer), " (HRESULT=0x%08lx)", static_cast<unsigned long>(hr));
    std::string message(action);
    if (!path.empty())
    {
        message += " '";
        message += path;
        message += "'";
    }
    message += buffer;
    return message;
}

bool WriteSinglePngWic(IWICImagingFactory*        factory,
                       std::string_view           outputPath,
                       uint32_t                   width,
                       uint32_t                   height,
                       const HeapVector<uint8_t>& rgbaPixels,
                       std::string&               outError)
{
    bool     ok     = false;
    uint32_t stride = 0u;
    uint32_t bytes  = 0u;
    if (factory == nullptr)
    {
        outError = "WIC imaging factory is null.";
    }
    else if (!ValidateImageByteSize(width, height, stride, bytes))
    {
        outError = "Invalid image dimensions for PNG output.";
    }
    else
    {
        HeapVector<uint8_t> bgraPixels;
        std::wstring        widePath;
        if (!ConvertRgbaToBgra(rgbaPixels, bytes, bgraPixels))
        {
            outError = "Target pixel buffer size does not match target dimensions.";
        }
        else if (!Utf8ToWide(outputPath, widePath))
        {
            outError = "Output PNG path is not valid UTF-8.";
        }
        else
        {
            ComPtr<IWICStream>            stream;
            ComPtr<IWICBitmapEncoder>     encoder;
            ComPtr<IWICBitmapFrameEncode> frame;
            WICPixelFormatGUID            pixelFormat = GUID_WICPixelFormat32bppBGRA;

            HRESULT hr                                = factory->CreateStream(stream.Put());
            if (FAILED(hr))
            {
                outError = FormatHResultError("WIC CreateStream failed for", outputPath, hr);
            }
            else if (FAILED(hr = stream->InitializeFromFilename(widePath.c_str(), GENERIC_WRITE)))
            {
                outError = FormatHResultError("Failed to open PNG output file", outputPath, hr);
            }
            else if (FAILED(hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.Put())))
            {
                outError = FormatHResultError("WIC CreateEncoder(PNG) failed for", outputPath, hr);
            }
            else if (FAILED(hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)))
            {
                outError = FormatHResultError("WIC encoder Initialize failed for", outputPath, hr);
            }
            else if (FAILED(hr = encoder->CreateNewFrame(frame.Put(), nullptr)))
            {
                outError = FormatHResultError("WIC CreateNewFrame failed for", outputPath, hr);
            }
            else if (FAILED(hr = frame->Initialize(nullptr)))
            {
                outError = FormatHResultError("WIC frame Initialize failed for", outputPath, hr);
            }
            else if (FAILED(hr = frame->SetSize(width, height)))
            {
                outError = FormatHResultError("WIC frame SetSize failed for", outputPath, hr);
            }
            else if (FAILED(hr = frame->SetPixelFormat(&pixelFormat)))
            {
                outError = FormatHResultError("WIC frame SetPixelFormat failed for", outputPath, hr);
            }
            else if (!IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA))
            {
                outError = "WIC PNG encoder negotiated an unexpected pixel format.";
            }
            else if (FAILED(hr = frame->WritePixels(height, stride, bytes, bgraPixels.data())))
            {
                outError = FormatHResultError("WIC frame WritePixels failed for", outputPath, hr);
            }
            else if (FAILED(hr = frame->Commit()))
            {
                outError = FormatHResultError("WIC frame Commit failed for", outputPath, hr);
            }
            else if (FAILED(hr = encoder->Commit()))
            {
                outError = FormatHResultError("WIC encoder Commit failed for", outputPath, hr);
            }
            else
            {
                ok = true;
            }
        }
    }
    return ok;
}

struct PreviewTile
{
    std::wstring        label;
    uint32_t            width{0u};
    uint32_t            height{0u};
    HeapVector<uint8_t> bgraPixels;
};

struct PreviewWindowState
{
    HeapVector<PreviewTile> tiles;
};

constexpr wchar_t kPreviewWindowClass[] = L"ZenRenderLangRasterHostPreviewWindow";
constexpr int     kPreviewMargin        = 16;
constexpr int     kPreviewGap           = 16;
constexpr int     kPreviewLabelHeight   = 24;

void PaintPreviewContent(HDC hdc, int clientW, int clientH, const PreviewWindowState& state)
{
    const RECT   fullRect{0, 0, clientW, clientH};
    const HBRUSH bgBrush = CreateSolidBrush(RGB(24, 26, 30));
    if (bgBrush != nullptr)
    {
        FillRect(hdc, &fullRect, bgBrush);
        DeleteObject(bgBrush);
    }

    const size_t tileCount = state.tiles.size();
    if (tileCount > 0u)
    {
        const int margin = (clientW >= 80 && clientH >= 80) ? kPreviewMargin : 4;
        const int gap    = (clientW >= 80) ? kPreviewGap : 4;
        const int labelH = (clientH >= 80) ? kPreviewLabelHeight : 0;
        const int count  = static_cast<int>(tileCount);
        const int availW = clientW - 2 * margin - (count - 1) * gap;
        const int availH = clientH - 2 * margin - labelH;

        if (availW > 0 && availH > 0)
        {
            double totalAspect = 0.0;
            for (const PreviewTile& tile : state.tiles)
            {
                totalAspect += static_cast<double>(tile.width) / static_cast<double>(tile.height);
            }

            if (totalAspect > 0.0)
            {
                const double rowHByH = static_cast<double>(availH);
                const double rowHByW = static_cast<double>(availW) / totalAspect;
                const double rowH    = (rowHByH < rowHByW) ? rowHByH : rowHByW;

                int drawH            = static_cast<int>(std::floor(rowH));
                if (drawH < 1)
                {
                    drawH = 1;
                }
                if (drawH > availH)
                {
                    drawH = availH;
                }

                HeapVector<int> drawWidths;
                drawWidths.reserve(tileCount);
                int totalDrawW = (count - 1) * gap;
                for (const PreviewTile& tile : state.tiles)
                {
                    const double aspect = static_cast<double>(tile.width) / static_cast<double>(tile.height);
                    int          drawW  = static_cast<int>(std::floor(rowH * aspect));
                    if (drawW < 1)
                    {
                        drawW = 1;
                    }
                    drawWidths.push_back(drawW);
                    totalDrawW += drawW;
                }

                const int     imgY        = margin + labelH + (availH - drawH) / 2;
                int           curX        = (clientW - totalDrawW) / 2;
                const HBRUSH  borderBrush = CreateSolidBrush(RGB(64, 68, 76));
                const HGDIOBJ oldFont     = SelectObject(hdc, GetStockObject(DEFAULT_GUI_FONT));
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, RGB(212, 218, 226));

                for (size_t i = 0u; i < tileCount; ++i)
                {
                    const PreviewTile& tile  = state.tiles[i];
                    const int          drawW = drawWidths[i];

                    if (labelH > 0)
                    {
                        RECT labelRect{curX, imgY - labelH, curX + drawW, imgY - 4};
                        DrawTextW(hdc, tile.label.c_str(), -1, &labelRect,
                                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    }

                    if (borderBrush != nullptr)
                    {
                        const RECT borderRect{curX - 1, imgY - 1, curX + drawW + 1, imgY + drawH + 1};
                        FrameRect(hdc, &borderRect, borderBrush);
                    }

                    BITMAPINFO bmi{};
                    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth       = static_cast<LONG>(tile.width);
                    bmi.bmiHeader.biHeight      = -static_cast<LONG>(tile.height);
                    bmi.bmiHeader.biPlanes      = 1u;
                    bmi.bmiHeader.biBitCount    = 32u;
                    bmi.bmiHeader.biCompression = BI_RGB;

                    if (drawW >= static_cast<int>(tile.width) && drawH >= static_cast<int>(tile.height))
                    {
                        SetStretchBltMode(hdc, COLORONCOLOR);
                    }
                    else
                    {
                        SetStretchBltMode(hdc, HALFTONE);
                        SetBrushOrgEx(hdc, 0, 0, nullptr);
                    }

                    StretchDIBits(hdc, curX, imgY, drawW, drawH, 0, 0, static_cast<int>(tile.width),
                                  static_cast<int>(tile.height), tile.bgraPixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);

                    curX += drawW + gap;
                }

                if (oldFont != nullptr)
                {
                    SelectObject(hdc, oldFont);
                }
                if (borderBrush != nullptr)
                {
                    DeleteObject(borderBrush);
                }
            }
        }
    }
}

LRESULT CALLBACK PreviewWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    LRESULT result = 0;
    if (msg == WM_NCCREATE)
    {
        const CREATESTRUCTW* createInfo = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        if (createInfo != nullptr)
        {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createInfo->lpCreateParams));
        }
        result = DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    else if (msg == WM_ERASEBKGND)
    {
        result = 1;
    }
    else if (msg == WM_GETMINMAXINFO)
    {
        MINMAXINFO* minMax = reinterpret_cast<MINMAXINFO*>(lParam);
        if (minMax != nullptr)
        {
            minMax->ptMinTrackSize.x = 240;
            minMax->ptMinTrackSize.y = 180;
        }
    }
    else if (msg == WM_SIZE)
    {
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    else if (msg == WM_KEYDOWN)
    {
        if (wParam == VK_ESCAPE)
        {
            DestroyWindow(hwnd);
        }
    }
    else if (msg == WM_CLOSE)
    {
        DestroyWindow(hwnd);
    }
    else if (msg == WM_DESTROY)
    {
        PostQuitMessage(0);
    }
    else if (msg == WM_PAINT)
    {
        PAINTSTRUCT               ps{};
        const HDC                 hdc   = BeginPaint(hwnd, &ps);
        const PreviewWindowState* state = reinterpret_cast<const PreviewWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        RECT                      clientRect{};
        if (hdc != nullptr && state != nullptr && GetClientRect(hwnd, &clientRect))
        {
            const int clientW = clientRect.right - clientRect.left;
            const int clientH = clientRect.bottom - clientRect.top;
            if (clientW > 0 && clientH > 0)
            {
                const HDC     memDc  = CreateCompatibleDC(hdc);
                const HBITMAP memBmp = (memDc != nullptr) ? CreateCompatibleBitmap(hdc, clientW, clientH) : nullptr;
                if (memDc != nullptr && memBmp != nullptr)
                {
                    const HGDIOBJ oldBmp = SelectObject(memDc, memBmp);
                    PaintPreviewContent(memDc, clientW, clientH, *state);
                    BitBlt(hdc, 0, 0, clientW, clientH, memDc, 0, 0, SRCCOPY);
                    SelectObject(memDc, oldBmp);
                }
                else
                {
                    PaintPreviewContent(hdc, clientW, clientH, *state);
                }
                if (memBmp != nullptr)
                {
                    DeleteObject(memBmp);
                }
                if (memDc != nullptr)
                {
                    DeleteDC(memDc);
                }
            }
        }
        EndPaint(hwnd, &ps);
    }
    else
    {
        result = DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return result;
}

std::string BuildPreviewTitleUtf8(std::string_view titleContext, const HeapVector<VisualTarget>& targets)
{
    std::string title("ZenRenderLangRasterHost");
    if (!titleContext.empty())
    {
        title += " - ";
        title += titleContext;
    }

    if (!targets.empty())
    {
        bool     uniformExtent = true;
        uint32_t commonW       = targets[0u].width;
        uint32_t commonH       = targets[0u].height;
        for (size_t i = 1u; i < targets.size(); ++i)
        {
            if (targets[i].width != commonW || targets[i].height != commonH)
            {
                uniformExtent = false;
                break;
            }
        }

        title += " (";
        if (targets.size() == 1u)
        {
            title += targets[0u].name.empty() ? "target0" : targets[0u].name;
        }
        else
        {
            title                   += std::to_string(targets.size());
            title                   += " targets: ";
            const size_t shownNames  = (targets.size() < 4u) ? targets.size() : 4u;
            for (size_t i = 0u; i < shownNames; ++i)
            {
                if (i > 0u)
                {
                    title += ", ";
                }
                title += targets[i].name.empty() ? ("target" + std::to_string(i)) : targets[i].name;
            }
            if (targets.size() > shownNames)
            {
                title += ", ...";
            }
        }

        if (uniformExtent)
        {
            title += " | ";
            title += std::to_string(commonW);
            title += "x";
            title += std::to_string(commonH);
        }
        title += ")";
    }

    title += " [Esc to close]";
    return title;
}

void ComputeInitialWindowRect(const PreviewWindowState& state, int& outX, int& outY, int& outW, int& outH)
{
    RECT workArea{0, 0, 1280, 720};
    SystemParametersInfoW(SPI_GETWORKAREA, 0u, &workArea, 0u);
    const int workW    = workArea.right - workArea.left;
    const int workH    = workArea.bottom - workArea.top;
    const int maxWinW  = (workW > 480) ? ((workW * 85) / 100) : 480;
    const int maxWinH  = (workH > 320) ? ((workH * 85) / 100) : 320;

    double totalAspect = 0.0;
    double maxTileH    = 0.0;
    double sumTileW    = 0.0;
    for (const PreviewTile& tile : state.tiles)
    {
        totalAspect += static_cast<double>(tile.width) / static_cast<double>(tile.height);
        if (static_cast<double>(tile.height) > maxTileH)
        {
            maxTileH = static_cast<double>(tile.height);
        }
        sumTileW += static_cast<double>(tile.width);
    }

    double displayRowH = maxTileH;
    if (displayRowH < 240.0 && sumTileW < 480.0 && displayRowH > 0.0)
    {
        double boost = 240.0 / displayRowH;
        if (boost > 4.0)
        {
            boost = 4.0;
        }
        displayRowH *= boost;
    }

    const int count = static_cast<int>(state.tiles.size());
    int clientW     = 2 * kPreviewMargin + (count - 1) * kPreviewGap + static_cast<int>(std::lround(displayRowH * totalAspect));
    int clientH     = 2 * kPreviewMargin + kPreviewLabelHeight + static_cast<int>(std::lround(displayRowH));
    if (clientW < 360)
    {
        clientW = 360;
    }
    if (clientH < 240)
    {
        clientH = 240;
    }

    RECT rect{0, 0, clientW, clientH};
    AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0u);
    outW = rect.right - rect.left;
    outH = rect.bottom - rect.top;
    if (outW > maxWinW)
    {
        outW = maxWinW;
    }
    if (outH > maxWinH)
    {
        outH = maxWinH;
    }

    outX = workArea.left + (workW - outW) / 2;
    outY = workArea.top + (workH - outH) / 2;
}
#endif
} // namespace

bool IsVisualOutputSupported()
{
#ifdef _WIN32
    const bool supported = true;
#else
    const bool supported = false;
#endif
    return supported;
}

bool IsInteractiveStdout()
{
    bool interactive = false;
#ifdef _WIN32
    const HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != nullptr && hOut != INVALID_HANDLE_VALUE && GetFileType(hOut) == FILE_TYPE_CHAR)
    {
        DWORD consoleMode = 0u;
        interactive       = GetConsoleMode(hOut, &consoleMode) != 0;
    }
#endif
    return interactive;
}

bool ValidateImageByteSize(uint32_t width, uint32_t height, uint32_t& outStride, uint32_t& outByteCount)
{
    bool ok      = false;
    outStride    = 0u;
    outByteCount = 0u;
    if (width > 0u && height > 0u && width <= 0x7FFFFFFFu && height <= 0x7FFFFFFFu)
    {
        const uint64_t stride64 = static_cast<uint64_t>(width) * 4ull;
        const uint64_t bytes64  = stride64 * static_cast<uint64_t>(height);
        if (stride64 <= 0xFFFFFFFFull && bytes64 <= 0xFFFFFFFFull
            && bytes64 <= static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
        {
            outStride    = static_cast<uint32_t>(stride64);
            outByteCount = static_cast<uint32_t>(bytes64);
            ok           = true;
        }
    }
    return ok;
}

bool ValidatePngOutputPath(std::string_view outputPath, std::string_view zrlPath, std::string& outError)
{
    bool ok = false;
    outError.clear();
    if (outputPath.empty())
    {
        outError = "--output requires a non-empty .png file path.";
    }
    else
    {
        const size_t           lastSep  = outputPath.find_last_of("/\\");
        const std::string_view fileName = (lastSep == std::string_view::npos) ? outputPath : outputPath.substr(lastSep + 1u);
        if (fileName.size() <= 4u || !EndsWithPngCaseInsensitive(fileName))
        {
            outError = "--output path must end with .png and include a non-empty filename.";
        }
        else
        {
            const std::string_view stem = fileName.substr(0u, fileName.size() - 4u);
            if (stem == "." || stem == "..")
            {
                outError = "--output filename stem cannot be '.' or '..'.";
            }
            else if (!zrlPath.empty() && outputPath == zrlPath)
            {
                outError = "--output path must not overwrite the input .zrl file.";
            }
            else
            {
                ok = true;
#ifdef _WIN32
                std::wstring wideOut;
                if (!Utf8ToWide(outputPath, wideOut))
                {
                    outError = "--output path is not valid UTF-8.";
                    ok       = false;
                }
                else
                {
                    const DWORD attrs = GetFileAttributesW(wideOut.c_str());
                    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u)
                    {
                        outError = "--output path refers to an existing directory.";
                        ok       = false;
                    }
                    else if (!zrlPath.empty())
                    {
                        std::wstring wideZrl;
                        std::wstring fullOut;
                        std::wstring fullZrl;
                        if (Utf8ToWide(zrlPath, wideZrl) && GetNormalizedFullPathW(wideOut, fullOut)
                            && GetNormalizedFullPathW(wideZrl, fullZrl) && _wcsicmp(fullOut.c_str(), fullZrl.c_str()) == 0)
                        {
                            outError = "--output path must not overwrite the input .zrl file.";
                            ok       = false;
                        }
                    }
                }
#endif
            }
        }
    }
    return ok;
}

std::string MakeTargetOutputPath(std::string_view baseOutputPath, size_t targetIndex)
{
    std::string result;
    if (targetIndex == 0u || baseOutputPath.size() <= 4u)
    {
        result = std::string(baseOutputPath);
    }
    else
    {
        const size_t extPos = baseOutputPath.size() - 4u;
        result.assign(baseOutputPath.substr(0u, extPos));
        result.push_back('-');
        result += std::to_string(targetIndex);
        result.append(baseOutputPath.substr(extPos));
    }
    return result;
}

bool SaveTargetsAsPng(const HeapVector<VisualTarget>& targets,
                      std::string_view                baseOutputPath,
                      std::string_view                zrlPath,
                      std::string&                    outError)
{
    bool ok = false;
    outError.clear();
#ifdef _WIN32
    if (targets.empty())
    {
        outError = "Pipeline produced no image targets to write.";
    }
    else
    {
        HeapVector<std::string> resolvedPaths;
        resolvedPaths.reserve(targets.size());
        bool inputsValid = true;
        for (size_t i = 0u; inputsValid && i < targets.size(); ++i)
        {
            const VisualTarget& target     = targets[i];
            const std::string   targetPath = MakeTargetOutputPath(baseOutputPath, i);
            uint32_t            stride     = 0u;
            uint32_t            bytes      = 0u;
            if (!ValidatePngOutputPath(targetPath, zrlPath, outError))
            {
                inputsValid = false;
            }
            else if (!ValidateImageByteSize(target.width, target.height, stride, bytes)
                     || target.rgbaPixels.size() != static_cast<size_t>(bytes))
            {
                outError    = "Invalid dimensions or pixel buffer size for target '" + target.name + "'.";
                inputsValid = false;
            }
            else
            {
                resolvedPaths.push_back(targetPath);
            }
        }

        if (inputsValid)
        {
            ScopedComInit com;
            if (!com.IsOk())
            {
                outError = "CoInitializeEx failed for WIC PNG encoder.";
            }
            else
            {
                ComPtr<IWICImagingFactory> factory;
                const HRESULT              hr =
                    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.Put()));
                if (FAILED(hr))
                {
                    outError = FormatHResultError("Failed to create WIC imaging factory", "", hr);
                }
                else
                {
                    ok = true;
                    for (size_t i = 0u; ok && i < targets.size(); ++i)
                    {
                        const VisualTarget& target     = targets[i];
                        const std::string&  targetPath = resolvedPaths[i];
                        ok = WriteSinglePngWic(factory.Get(), targetPath, target.width, target.height, target.rgbaPixels,
                                               outError);
                        if (ok)
                        {
                            std::printf("[Output:%zu] target=%s path=%s extent=%ux%u fnv=0x%016llx\n", i, target.name.c_str(),
                                        targetPath.c_str(), target.width, target.height,
                                        static_cast<unsigned long long>(target.hash));
                        }
                    }
                }
            }
        }
    }
#else
    (void)targets;
    (void)baseOutputPath;
    (void)zrlPath;
    outError = "--output PNG writing is only supported on Windows.";
#endif
    return ok;
}

bool ShowTargetsPreviewWindow(std::string_view titleContext, const HeapVector<VisualTarget>& targets, std::string& outError)
{
    bool ok = false;
    outError.clear();
#ifdef _WIN32
    if (targets.empty())
    {
        outError = "Pipeline produced no image targets to preview.";
    }
    else
    {
        PreviewWindowState state;
        state.tiles.reserve(targets.size());
        bool tilesOk = true;
        for (size_t i = 0u; tilesOk && i < targets.size(); ++i)
        {
            const VisualTarget& target = targets[i];
            uint32_t            stride = 0u;
            uint32_t            bytes  = 0u;
            PreviewTile         tile;
            tile.width                  = target.width;
            tile.height                 = target.height;

            const std::string labelUtf8 = (target.name.empty() ? ("target" + std::to_string(i)) : target.name) + " ("
                                        + std::to_string(target.width) + "x" + std::to_string(target.height) + ")";
            if (!ValidateImageByteSize(target.width, target.height, stride, bytes)
                || !ConvertRgbaToBgra(target.rgbaPixels, bytes, tile.bgraPixels))
            {
                outError = "Invalid dimensions or pixel buffer size for preview target.";
                tilesOk  = false;
            }
            else if (!Utf8ToWide(labelUtf8, tile.label))
            {
                tile.label = L"target";
                state.tiles.push_back(std::move(tile));
            }
            else
            {
                state.tiles.push_back(std::move(tile));
            }
        }

        if (tilesOk)
        {
            const std::string titleUtf8 = BuildPreviewTitleUtf8(titleContext, targets);
            std::wstring      titleWide;
            if (!Utf8ToWide(titleUtf8, titleWide))
            {
                titleWide = L"ZenRenderLangRasterHost [Esc to close]";
            }

            const HINSTANCE hInstance = GetModuleHandleW(nullptr);
            WNDCLASSEXW     wc{};
            wc.cbSize            = sizeof(WNDCLASSEXW);
            wc.style             = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc       = PreviewWindowProc;
            wc.hInstance         = hInstance;
            wc.hCursor           = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            wc.lpszClassName     = kPreviewWindowClass;

            const ATOM classAtom = RegisterClassExW(&wc);
            if (classAtom == 0u)
            {
                outError = "RegisterClassExW failed for preview window.";
            }
            else
            {
                int winX = CW_USEDEFAULT;
                int winY = CW_USEDEFAULT;
                int winW = 640;
                int winH = 360;
                ComputeInitialWindowRect(state, winX, winY, winW, winH);

                const HWND hwnd = CreateWindowExW(0u, kPreviewWindowClass, titleWide.c_str(), WS_OVERLAPPEDWINDOW, winX, winY,
                                                  winW, winH, nullptr, nullptr, hInstance, &state);
                if (hwnd == nullptr)
                {
                    outError = "CreateWindowExW failed for preview window.";
                }
                else
                {
                    std::printf("[Preview] showing %zu target(s) (close window or press Esc to exit)\n", targets.size());
                    std::fflush(stdout);
                    ShowWindow(hwnd, SW_SHOW);
                    UpdateWindow(hwnd);

                    MSG  msg{};
                    BOOL msgRes = 0;
                    while ((msgRes = GetMessageW(&msg, nullptr, 0u, 0u)) > 0)
                    {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    if (msgRes == -1)
                    {
                        outError = "GetMessageW failed in preview window loop.";
                    }
                    else
                    {
                        ok = true;
                    }
                }
                UnregisterClassW(kPreviewWindowClass, hInstance);
            }
        }
    }
#else
    (void)titleContext;
    (void)targets;
    outError = "--show preview window is only supported on Windows.";
#endif
    return ok;
}
} // namespace zen::zrl::raster_host
