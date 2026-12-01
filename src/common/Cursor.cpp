// The game menus' cursor: cursor.png or cursor.dds beside the exe, untinted, its top-left pixel on the pointer. Its
// visible part is sized, not the image, so padding and resolution don't matter: the longer side is 17 units of the 480
// line page. Without a file the system arrow stays.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "app/app.h"
#include "common/Aspect.hpp"
#include "common/Menu.hpp"
#include "core/log.h"

using Microsoft::WRL::ComPtr;

namespace app
{

    namespace
    {

        constexpr float s_PageHeight = 480.0f;
        constexpr float s_VisibleSize = 17.0f;
        constexpr uint32_t s_VisibleAlpha = 32; // a fainter pixel is edge fringe, not part of the shape
        constexpr UINT s_PixelBytes = 4;        // BGRA
        constexpr const wchar_t* s_Files[] = { L"cursor.png", L"cursor.dds" };

        ComPtr<IWICImagingFactory> s_Wic;
        ComPtr<IWICBitmap> s_Image; // premultiplied BGRA
        UINT s_Extent = 0;          // the longer side of the visible part, image pixels
        bool s_Read = false;
        HCURSOR s_Cursor = nullptr;
        HCURSOR s_Previous = nullptr;
        int s_Height = 0; // the frame height g_cursor is sized for

        // the visible part's bounds in image pixels, end exclusive; empty when no pixel is visible
        struct VisibleBox
        {
            UINT X0;
            UINT Y0;
            UINT X1;
            UINT Y1;
        };

        VisibleBox measureVisible(UINT w, UINT h)
        {
            std::vector<uint32_t> pixels(size_t(w) * h);
            s_Image->CopyPixels(nullptr, w * s_PixelBytes, UINT(pixels.size() * s_PixelBytes), reinterpret_cast<BYTE*>(pixels.data()));
            VisibleBox box{ w, h, 0, 0 };
            for (UINT y = 0; y < h; y++)
            {
                for (UINT x = 0; x < w; x++)
                {
                    if (pixels[size_t(y) * w + x] >> 24 < s_VisibleAlpha)
                        continue;
                    box.X0 = std::min(box.X0, x);
                    box.X1 = std::max(box.X1, x + 1);
                    box.Y0 = std::min(box.Y0, y);
                    box.Y1 = std::max(box.Y1, y + 1);
                }
            }
            return box;
        }

        void readCursorFile()
        {
            s_Read = true;
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            for (const wchar_t* name : s_Files)
            {
                auto path = ExeDir() / name;
                std::error_code ec;
                if (!std::filesystem::exists(path, ec))
                    continue;
                ComPtr<IWICBitmapDecoder> decoder;
                ComPtr<IWICBitmapFrameDecode> frame;
                ComPtr<IWICFormatConverter> converter;
                HRESULT hr = S_OK;
                if (!s_Wic)
                    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&s_Wic));
                if (SUCCEEDED(hr))
                {
                    hr = s_Wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder);
                }
                if (SUCCEEDED(hr))
                    hr = decoder->GetFrame(0, &frame);
                if (SUCCEEDED(hr))
                    hr = s_Wic->CreateFormatConverter(&converter);
                if (SUCCEEDED(hr))
                {
                    hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
                }
                if (SUCCEEDED(hr))
                    hr = s_Wic->CreateBitmapFromSource(converter.Get(), WICBitmapCacheOnLoad, &s_Image);
                UINT w = 0;
                UINT h = 0;
                if (SUCCEEDED(hr))
                    hr = s_Image->GetSize(&w, &h);
                if (FAILED(hr))
                {
                    s_Image.Reset();
                    LOGW("cursor: %s could not be read (%08X), trying the next", path.string().c_str(), unsigned(hr));
                    continue;
                }
                VisibleBox v = measureVisible(w, h);
                s_Extent = v.X1 > v.X0 ? std::max(v.X1 - v.X0, v.Y1 - v.Y0) : std::max(w, h);
                LOGI("cursor: %s, %ux%u, visible %u..%u x %u..%u", path.string().c_str(), w, h, v.X0, v.X1, v.Y0, v.Y1);
                return;
            }
        }

        // premultiplied to straight alpha, as cursor bitmaps want it
        void unpremultiply(std::vector<uint32_t>& pixels)
        {
            for (uint32_t& p : pixels)
            {
                uint32_t a = p >> 24;
                if (!a || a == 255)
                    continue;
                uint32_t c = 0;
                for (int s = 0; s < 24; s += 8) c |= std::min(255u, ((p >> s & 0xFF) * 255 + a / 2) / a) << s;
                p = a << 24 | c;
            }
        }

        // a top down 32 bit cursor, its hot spot the top left pixel
        HCURSOR cursorFromPixels(const std::vector<uint32_t>& pixels, UINT cw, UINT ch)
        {
            BITMAPV5HEADER header{};
            header.bV5Size = sizeof(header);
            header.bV5Width = LONG(cw);
            header.bV5Height = -LONG(ch);
            header.bV5Planes = 1;
            header.bV5BitCount = 32;
            header.bV5Compression = BI_BITFIELDS;
            header.bV5RedMask = 0x00FF0000;
            header.bV5GreenMask = 0x0000FF00;
            header.bV5BlueMask = 0x000000FF;
            header.bV5AlphaMask = 0xFF000000;
            void* bits = nullptr;
            HDC dc = GetDC(nullptr);
            HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
            ReleaseDC(nullptr, dc);
            if (!color || !bits)
                return nullptr;
            std::copy(pixels.begin(), pixels.end(), static_cast<uint32_t*>(bits));
            HBITMAP mask = CreateBitmap(int(cw), int(ch), 1, 1, nullptr);
            ICONINFO info{ FALSE, 0, 0, mask, color };
            HCURSOR cursor = CreateIconIndirect(&info);
            DeleteObject(color);
            if (mask)
                DeleteObject(mask);
            return cursor;
        }

        // the image scaled to the frame
        HCURSOR build(int frame_height)
        {
            UINT w = 0;
            UINT h = 0;
            s_Image->GetSize(&w, &h);
            float scale = frame_height * s_VisibleSize / s_PageHeight / float(s_Extent);
            UINT cw = std::max(1u, UINT(std::lround(w * scale)));
            UINT ch = std::max(1u, UINT(std::lround(h * scale)));
            ComPtr<IWICBitmapScaler> scaler;
            std::vector<uint32_t> pixels(size_t(cw) * ch);
            BYTE* bytes = reinterpret_cast<BYTE*>(pixels.data());
            if (FAILED(s_Wic->CreateBitmapScaler(&scaler)))
                return nullptr;
            if (FAILED(scaler->Initialize(s_Image.Get(), cw, ch, WICBitmapInterpolationModeHighQualityCubic)))
                return nullptr;
            if (FAILED(scaler->CopyPixels(nullptr, cw * s_PixelBytes, UINT(pixels.size() * s_PixelBytes), bytes)))
                return nullptr;
            unpremultiply(pixels);
            return cursorFromPixels(pixels, cw, ch);
        }

    } // namespace

    void* cursorImage()
    {
        static HCURSOR s_Arrow = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
        if (!s_Read)
            readCursorFile();
        RECT r;
        HWND hwnd = static_cast<HWND>(Window());
        if (!s_Image || !hwnd || !GetClientRect(hwnd, &r))
            return s_Arrow;
        // the frame is shown in the middle of the window
        float aspect = game::aspect();
        int frame_height = int(std::min(float(r.bottom), r.right / aspect));
        if (frame_height <= 0)
            return s_Arrow;
        if (frame_height != s_Height || !s_Cursor)
        {
            HCURSOR cursor = build(frame_height);
            if (!cursor)
                return s_Arrow;
            // the one on screen goes a rebuild later, never while it is shown
            if (s_Previous)
                DestroyCursor(s_Previous);
            s_Previous = s_Cursor;
            s_Cursor = cursor;
            s_Height = frame_height;
        }
        return s_Cursor;
    }

} // namespace app
