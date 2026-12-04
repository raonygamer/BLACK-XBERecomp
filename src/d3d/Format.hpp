#pragma once

#include "nv2a/Surface.hpp"

#include <cstdint>

namespace blackout::d3d
{
    // The XDK's D3DFORMAT values the frame buffers use. Swizzled formats have linear
    // counterparts, which render targets are.
    enum class Format : std::uint32_t
    {
        A1R5G5B5 = 0x02,
        X1R5G5B5 = 0x03,
        R5G6B5 = 0x05,
        A8R8G8B8 = 0x06,
        X8R8G8B8 = 0x07,
        LIN_A1R5G5B5 = 0x10,
        LIN_R5G6B5 = 0x11,
        LIN_A8R8G8B8 = 0x12,
        LIN_X1R5G5B5 = 0x1C,
        LIN_X8R8G8B8 = 0x1E,
        D24S8 = 0x2A,
        F24S8 = 0x2B,
        D16 = 0x2C,
        F16 = 0x2D,
        LIN_D24S8 = 0x2E,
        LIN_F24S8 = 0x2F,
        LIN_D16 = 0x30,
        LIN_F16 = 0x31
    };

    // The linear counterpart of a swizzled format; linear formats are their own.
    constexpr Format linearFormat(Format format) noexcept
    {
        switch (format)
        {
        case Format::A1R5G5B5:
            return Format::LIN_A1R5G5B5;
        case Format::X1R5G5B5:
            return Format::LIN_X1R5G5B5;
        case Format::R5G6B5:
            return Format::LIN_R5G6B5;
        case Format::A8R8G8B8:
            return Format::LIN_A8R8G8B8;
        case Format::X8R8G8B8:
            return Format::LIN_X8R8G8B8;
        case Format::D24S8:
            return Format::LIN_D24S8;
        case Format::F24S8:
            return Format::LIN_F24S8;
        case Format::D16:
            return Format::LIN_D16;
        case Format::F16:
            return Format::LIN_F16;
        default:
            return format;
        }
    }

    // Bytes a pixel of a frame buffer format takes; 0 for formats frame buffers do not use.
    constexpr std::uint32_t bytesPerPixel(Format format) noexcept
    {
        switch (linearFormat(format))
        {
        case Format::LIN_A1R5G5B5:
        case Format::LIN_X1R5G5B5:
        case Format::LIN_R5G6B5:
        case Format::LIN_D16:
        case Format::LIN_F16:
            return 2;
        case Format::LIN_A8R8G8B8:
        case Format::LIN_X8R8G8B8:
        case Format::LIN_D24S8:
        case Format::LIN_F24S8:
            return 4;
        default:
            return 0;
        }
    }

    // The NV2A surface format a color format renders as; None for formats that are not.
    constexpr nv2a::ColorFormat colorSurfaceFormat(Format format) noexcept
    {
        switch (linearFormat(format))
        {
        case Format::LIN_A1R5G5B5:
        case Format::LIN_X1R5G5B5:
            return nv2a::ColorFormat::X1R5G5B5_Z1R5G5B5;
        case Format::LIN_R5G6B5:
            return nv2a::ColorFormat::R5G6B5;
        case Format::LIN_A8R8G8B8:
            return nv2a::ColorFormat::A8R8G8B8;
        case Format::LIN_X8R8G8B8:
            return nv2a::ColorFormat::X8R8G8B8_Z8R8G8B8;
        default:
            return nv2a::ColorFormat::None;
        }
    }

    // The NV2A zeta format a depth format renders as; None for formats that are not.
    // Floating-point depth renders as fixed-point for now.
    constexpr nv2a::ZetaFormat zetaSurfaceFormat(Format format) noexcept
    {
        switch (linearFormat(format))
        {
        case Format::LIN_D16:
        case Format::LIN_F16:
            return nv2a::ZetaFormat::Z16;
        case Format::LIN_D24S8:
        case Format::LIN_F24S8:
            return nv2a::ZetaFormat::Z24S8;
        default:
            return nv2a::ZetaFormat::None;
        }
    }
}
