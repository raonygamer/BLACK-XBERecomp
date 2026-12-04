// The swizzle masks follow xemu's hw/xbox/nv2a/pgraph/swizzle.c,
// Copyright (c) 2015 Jannik Vogel, Copyright (c) 2013 espes, Copyright (c) 2007-2010 The
// Nouveau Project, licensed under the GNU LGPL 2 or later.

#include "nv2a/TextureFormat.hpp"

#include <algorithm>
#include <cstring>

namespace blackout::nv2a
{
    namespace
    {
        constexpr std::uint32_t argb(std::uint32_t a, std::uint32_t r, std::uint32_t g, std::uint32_t b) noexcept
        {
            return a << 24 | r << 16 | g << 8 | b;
        }

        // Widens an n-bit channel to 8 bits.
        constexpr std::uint32_t expand(std::uint32_t value, std::uint32_t bits) noexcept
        {
            return bits == 8 ? value : (value << (8 - bits)) | (value >> (2 * bits - 8));
        }

        std::uint32_t read(const std::byte* source, std::uint32_t bytes) noexcept
        {
            std::uint32_t value = 0;
            std::memcpy(&value, source, bytes);
            return value;
        }

        std::uint8_t clampByte(int value) noexcept
        {
            return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
        }

        std::uint32_t yuv(int y, int u, int v) noexcept
        {
            // BT.601 with studio range, as the console's overlay shows it.
            const int c = y - 16;
            const int d = u - 128;
            const int e = v - 128;
            const int r = (298 * c + 409 * e + 128) >> 8;
            const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            const int b = (298 * c + 516 * d + 128) >> 8;
            return argb(0xFF, clampByte(r), clampByte(g), clampByte(b));
        }

        std::uint32_t texel(TexelEncoding encoding, std::uint32_t value, std::span<const std::uint32_t> palette) noexcept
        {
            switch (encoding)
            {
            case TexelEncoding::Y8:
                return argb(0xFF, value, value, value);
            case TexelEncoding::AY8:
                return argb(value, value, value, value);
            case TexelEncoding::A8:
                return argb(value, 0xFF, 0xFF, 0xFF);
            case TexelEncoding::A8Y8:
                return argb(value >> 8, value & 0xFF, value & 0xFF, value & 0xFF);
            case TexelEncoding::G8B8:
                return argb(value >> 8, value & 0xFF, value >> 8, value & 0xFF);
            case TexelEncoding::R8B8:
                return argb(value >> 8, value >> 8, value & 0xFF, value & 0xFF);
            case TexelEncoding::A1R5G5B5:
                return argb(value & 0x8000 ? 0xFF : 0, expand(value >> 10 & 0x1F, 5), expand(value >> 5 & 0x1F, 5), expand(value & 0x1F, 5));
            case TexelEncoding::X1R5G5B5:
                return argb(0xFF, expand(value >> 10 & 0x1F, 5), expand(value >> 5 & 0x1F, 5), expand(value & 0x1F, 5));
            case TexelEncoding::A4R4G4B4:
                return argb(expand(value >> 12, 4), expand(value >> 8 & 0xF, 4), expand(value >> 4 & 0xF, 4), expand(value & 0xF, 4));
            case TexelEncoding::R5G6B5:
                return argb(0xFF, expand(value >> 11, 5), expand(value >> 5 & 0x3F, 6), expand(value & 0x1F, 5));
            case TexelEncoding::A8R8G8B8:
                return value;
            case TexelEncoding::X8R8G8B8:
                return value | 0xFF000000;
            case TexelEncoding::A8B8G8R8:
                return (value & 0xFF00FF00) | (value >> 16 & 0xFF) | (value & 0xFF) << 16;
            case TexelEncoding::B8G8R8A8:
                return argb(value & 0xFF, value >> 8 & 0xFF, value >> 16 & 0xFF, value >> 24);
            case TexelEncoding::R8G8B8A8:
                return argb(value & 0xFF, value >> 24, value >> 16 & 0xFF, value >> 8 & 0xFF);
            case TexelEncoding::I8:
                return value < palette.size() ? palette[value] : 0;
            default:
                return 0;
            }
        }

        // Spreads value's bits over the set bits of mask.
        std::uint32_t spread(std::uint32_t value, std::uint32_t mask) noexcept
        {
            std::uint32_t result = 0;
            for (std::uint32_t bit = 1; mask; bit <<= 1)
            {
                const std::uint32_t lowest = mask & (~mask + 1);
                if (value & bit)
                {
                    result |= lowest;
                }
                mask &= mask - 1;
            }
            return result;
        }

        // The four colors of a DXT block's color half.
        void blockColors(std::uint32_t color0, std::uint32_t color1, bool punchThrough, std::uint32_t (&colors)[4]) noexcept
        {
            const auto unpack = [](std::uint32_t c, int (&rgb)[3])
            {
                rgb[0] = static_cast<int>(expand(c >> 11, 5));
                rgb[1] = static_cast<int>(expand(c >> 5 & 0x3F, 6));
                rgb[2] = static_cast<int>(expand(c & 0x1F, 5));
            };
            int a[3];
            int b[3];
            unpack(color0, a);
            unpack(color1, b);
            colors[0] = argb(0xFF, a[0], a[1], a[2]);
            colors[1] = argb(0xFF, b[0], b[1], b[2]);
            if (!punchThrough || color0 > color1)
            {
                colors[2] = argb(0xFF, (2 * a[0] + b[0]) / 3, (2 * a[1] + b[1]) / 3, (2 * a[2] + b[2]) / 3);
                colors[3] = argb(0xFF, (a[0] + 2 * b[0]) / 3, (a[1] + 2 * b[1]) / 3, (a[2] + 2 * b[2]) / 3);
            }
            else
            {
                colors[2] = argb(0xFF, (a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2);
                colors[3] = 0;
            }
        }

        void decodeBlocks(TexelEncoding encoding, const std::byte* source, std::uint32_t width, std::uint32_t height, std::uint32_t* out)
        {
            const std::uint32_t blockBytes = encoding == TexelEncoding::DXT1 ? 8 : 16;
            const std::uint32_t blocksWide = (width + 3) / 4;
            const std::uint32_t blocksHigh = (height + 3) / 4;
            for (std::uint32_t by = 0; by < blocksHigh; by++)
            {
                for (std::uint32_t bx = 0; bx < blocksWide; bx++)
                {
                    const std::byte* block = source + (by * blocksWide + bx) * blockBytes;
                    const std::byte* colorHalf = encoding == TexelEncoding::DXT1 ? block : block + 8;
                    std::uint32_t colors[4];
                    blockColors(read(colorHalf, 2), read(colorHalf + 2, 2), encoding == TexelEncoding::DXT1, colors);
                    const std::uint32_t indices = read(colorHalf + 4, 4);
                    std::uint32_t alphas[8] = {};
                    std::uint64_t alphaBits = 0;
                    if (encoding == TexelEncoding::DXT5)
                    {
                        const std::uint32_t a0 = static_cast<std::uint32_t>(block[0]);
                        const std::uint32_t a1 = static_cast<std::uint32_t>(block[1]);
                        alphas[0] = a0;
                        alphas[1] = a1;
                        for (std::uint32_t i = 1; i < 7; i++)
                        {
                            alphas[i + 1] = a0 > a1 ? ((7 - i) * a0 + i * a1) / 7 : i < 5 ? ((5 - i) * a0 + i * a1) / 5
                                                                                          : (i == 5 ? 0 : 255);
                        }
                        std::memcpy(&alphaBits, block + 2, 6);
                    }
                    else if (encoding == TexelEncoding::DXT3)
                    {
                        std::memcpy(&alphaBits, block, 8);
                    }
                    for (std::uint32_t y = 0; y < 4; y++)
                    {
                        for (std::uint32_t x = 0; x < 4; x++)
                        {
                            const std::uint32_t px = bx * 4 + x;
                            const std::uint32_t py = by * 4 + y;
                            if (px >= width || py >= height)
                            {
                                continue;
                            }
                            const std::uint32_t i = y * 4 + x;
                            std::uint32_t color = colors[indices >> (i * 2) & 3];
                            if (encoding == TexelEncoding::DXT3)
                            {
                                color = (color & 0xFFFFFF) | expand(static_cast<std::uint32_t>(alphaBits >> (i * 4) & 0xF), 4) << 24;
                            }
                            else if (encoding == TexelEncoding::DXT5)
                            {
                                color = (color & 0xFFFFFF) | alphas[alphaBits >> (i * 3) & 7] << 24;
                            }
                            out[py * width + px] = color;
                        }
                    }
                }
            }
        }
    }

    std::optional<TextureFormatInfo> textureFormatInfo(std::uint32_t color) noexcept
    {
        using enum TextureLayout;
        using enum TexelEncoding;
        switch (color)
        {
        case 0x00:
            return TextureFormatInfo{ Swizzled, Y8, 1 };
        case 0x01:
            return TextureFormatInfo{ Swizzled, AY8, 1 };
        case 0x02:
            return TextureFormatInfo{ Swizzled, A1R5G5B5, 2 };
        case 0x03:
            return TextureFormatInfo{ Swizzled, X1R5G5B5, 2 };
        case 0x04:
            return TextureFormatInfo{ Swizzled, A4R4G4B4, 2 };
        case 0x05:
            return TextureFormatInfo{ Swizzled, R5G6B5, 2 };
        case 0x06:
            return TextureFormatInfo{ Swizzled, A8R8G8B8, 4 };
        case 0x07:
            return TextureFormatInfo{ Swizzled, X8R8G8B8, 4 };
        case 0x0B:
            return TextureFormatInfo{ Swizzled, I8, 1 };
        case 0x0C:
            return TextureFormatInfo{ Compressed, DXT1, 8 };
        case 0x0E:
            return TextureFormatInfo{ Compressed, DXT3, 16 };
        case 0x0F:
            return TextureFormatInfo{ Compressed, DXT5, 16 };
        case 0x10:
            return TextureFormatInfo{ Linear, A1R5G5B5, 2 };
        case 0x11:
            return TextureFormatInfo{ Linear, R5G6B5, 2 };
        case 0x12:
            return TextureFormatInfo{ Linear, A8R8G8B8, 4 };
        case 0x13:
            return TextureFormatInfo{ Linear, Y8, 1 };
        case 0x17:
            return TextureFormatInfo{ Linear, G8B8, 2 };
        case 0x19:
            return TextureFormatInfo{ Swizzled, A8, 1 };
        case 0x1A:
            return TextureFormatInfo{ Swizzled, A8Y8, 2 };
        case 0x1B:
            return TextureFormatInfo{ Linear, AY8, 1 };
        case 0x1C:
            return TextureFormatInfo{ Linear, X1R5G5B5, 2 };
        case 0x1D:
            return TextureFormatInfo{ Linear, A4R4G4B4, 2 };
        case 0x1E:
            return TextureFormatInfo{ Linear, X8R8G8B8, 4 };
        case 0x1F:
            return TextureFormatInfo{ Linear, A8, 1 };
        case 0x20:
            return TextureFormatInfo{ Linear, A8Y8, 2 };
        case 0x24:
            return TextureFormatInfo{ Linear, YUY2, 4 };
        case 0x25:
            return TextureFormatInfo{ Linear, UYVY, 4 };
        case 0x28:
            return TextureFormatInfo{ Swizzled, G8B8, 2 };
        case 0x29:
            return TextureFormatInfo{ Swizzled, R8B8, 2 };
        case 0x3A:
            return TextureFormatInfo{ Swizzled, A8B8G8R8, 4 };
        case 0x3B:
            return TextureFormatInfo{ Swizzled, B8G8R8A8, 4 };
        case 0x3C:
            return TextureFormatInfo{ Swizzled, R8G8B8A8, 4 };
        case 0x3F:
            return TextureFormatInfo{ Linear, A8B8G8R8, 4 };
        case 0x40:
            return TextureFormatInfo{ Linear, B8G8R8A8, 4 };
        case 0x41:
            return TextureFormatInfo{ Linear, R8G8B8A8, 4 };
        default:
            return std::nullopt;
        }
    }

    std::size_t levelBytes(const TextureFormatInfo& info, std::uint32_t width, std::uint32_t height, std::uint32_t depth) noexcept
    {
        if (info.Layout == TextureLayout::Compressed)
        {
            return std::size_t{ (width + 3) / 4 } * ((height + 3) / 4) * info.Bytes * depth;
        }
        if (info.Encoding == TexelEncoding::YUY2 || info.Encoding == TexelEncoding::UYVY)
        {
            return std::size_t{ (width + 1) / 2 } * height * info.Bytes * depth;
        }
        return std::size_t{ width } * height * depth * info.Bytes;
    }

    SwizzleMasks swizzleMasks(std::uint32_t width, std::uint32_t height, std::uint32_t depth) noexcept
    {
        SwizzleMasks masks;
        std::uint32_t bit = 1;
        for (std::uint32_t i = 1; i < width || i < height || i < depth; i <<= 1)
        {
            if (i < width)
            {
                masks.X |= bit;
                bit <<= 1;
            }
            if (i < height)
            {
                masks.Y |= bit;
                bit <<= 1;
            }
            if (i < depth)
            {
                masks.Z |= bit;
                bit <<= 1;
            }
        }
        return masks;
    }

    void decodeLevel(const TextureFormatInfo& info, std::span<const std::byte> source, std::uint32_t width, std::uint32_t height, std::uint32_t depth, std::uint32_t pitch, std::span<const std::uint32_t> palette, std::vector<std::uint32_t>& out)
    {
        out.assign(std::size_t{ width } * height * depth, 0);
        if (info.Layout == TextureLayout::Compressed)
        {
            if (source.size() >= levelBytes(info, width, height, 1))
            {
                decodeBlocks(info.Encoding, source.data(), width, height, out.data());
            }
            return;
        }
        if (info.Encoding == TexelEncoding::YUY2 || info.Encoding == TexelEncoding::UYVY)
        {
            const bool yuy2 = info.Encoding == TexelEncoding::YUY2;
            for (std::uint32_t y = 0; y < height; y++)
            {
                if (std::size_t{ y } * pitch + std::size_t{ (width + 1) / 2 } * 4 > source.size())
                {
                    break;
                }
                for (std::uint32_t x = 0; x < width; x += 2)
                {
                    const std::uint32_t pair = read(source.data() + std::size_t{ y } * pitch + std::size_t{ x / 2 } * 4, 4);
                    const int b0 = pair & 0xFF;
                    const int b1 = pair >> 8 & 0xFF;
                    const int b2 = pair >> 16 & 0xFF;
                    const int b3 = pair >> 24;
                    const int y0 = yuy2 ? b0 : b1;
                    const int y1 = yuy2 ? b2 : b3;
                    const int u = yuy2 ? b1 : b0;
                    const int v = yuy2 ? b3 : b2;
                    out[std::size_t{ y } * width + x] = yuv(y0, u, v);
                    if (x + 1 < width)
                    {
                        out[std::size_t{ y } * width + x + 1] = yuv(y1, u, v);
                    }
                }
            }
            return;
        }
        const std::uint32_t bytes = info.Bytes;
        if (info.Layout == TextureLayout::Linear)
        {
            for (std::uint32_t y = 0; y < height; y++)
            {
                if (std::size_t{ y } * pitch + std::size_t{ width } * bytes > source.size())
                {
                    break;
                }
                const std::byte* row = source.data() + std::size_t{ y } * pitch;
                for (std::uint32_t x = 0; x < width; x++)
                {
                    out[std::size_t{ y } * width + x] = texel(info.Encoding, read(row + x * bytes, bytes), palette);
                }
            }
            return;
        }
        if (source.size() < levelBytes(info, width, height, depth))
        {
            return;
        }
        const SwizzleMasks masks = swizzleMasks(width, height, depth);
        for (std::uint32_t z = 0; z < depth; z++)
        {
            const std::uint32_t zOffset = spread(z, masks.Z);
            for (std::uint32_t y = 0; y < height; y++)
            {
                const std::uint32_t yOffset = spread(y, masks.Y);
                std::uint32_t xOffset = 0;
                std::uint32_t* row = out.data() + (std::size_t{ z } * height + y) * width;
                for (std::uint32_t x = 0; x < width; x++)
                {
                    const std::size_t offset = std::size_t{ xOffset | yOffset | zOffset } * bytes;
                    row[x] = texel(info.Encoding, read(source.data() + offset, bytes), palette);
                    // The next x's spread offset: add one through the mask's bits.
                    xOffset = (xOffset - masks.X) & masks.X;
                }
            }
        }
    }
}
