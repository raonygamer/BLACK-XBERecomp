#pragma once

#include <bjit/Memory.hpp>

#include <cstdint>

namespace blackout::nv2a
{
    // The color formats of NV097_SET_SURFACE_FORMAT. The Z and O variants differ in what
    // the unused bits are written as: zero or one.
    enum class ColorFormat : std::uint8_t
    {
        None = 0,
        X1R5G5B5_Z1R5G5B5 = 1,
        X1R5G5B5_O1R5G5B5 = 2,
        R5G6B5 = 3,
        X8R8G8B8_Z8R8G8B8 = 4,
        X8R8G8B8_O8R8G8B8 = 5,
        X1A7R8G8B8_Z1A7R8G8B8 = 6,
        X1A7R8G8B8_O1A7R8G8B8 = 7,
        A8R8G8B8 = 8,
        B8 = 9,
        G8B8 = 10
    };

    enum class ZetaFormat : std::uint8_t
    {
        None = 0,
        Z16 = 1,
        Z24S8 = 2
    };

    // Where a surface lives in title memory, and its shape.
    struct SurfaceMemory
    {
        bjit::Address Address = 0;
        std::uint32_t Pitch = 0;
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;

        friend bool operator==(const SurfaceMemory&, const SurfaceMemory&) = default;
    };

    struct ColorSurface
    {
        SurfaceMemory Memory;
        ColorFormat Format = ColorFormat::None;

        friend bool operator==(const ColorSurface&, const ColorSurface&) = default;
    };

    struct ZetaSurface
    {
        SurfaceMemory Memory;
        ZetaFormat Format = ZetaFormat::None;

        friend bool operator==(const ZetaSurface&, const ZetaSurface&) = default;
    };
}
