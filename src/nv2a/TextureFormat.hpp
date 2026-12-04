#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// The NV2A's texture formats, and their conversion to the formats the renderer takes:
// four 8-bit channels, blue first, or the block-compressed formats as they are.
namespace blackout::nv2a
{
    enum class TextureLayout : std::uint8_t
    {
        // Texels in Morton order, sized in powers of two, with mipmaps.
        Swizzled,
        // Rows a pitch apart, any size, one level; the NV2A addresses them in texels.
        Linear,
        // 4 by 4 blocks of DXT1, DXT3 or DXT5, in rows, with mipmaps.
        Compressed
    };

    enum class TexelEncoding : std::uint8_t
    {
        Y8,
        AY8,
        A8,
        A8Y8,
        G8B8,
        R8B8,
        A1R5G5B5,
        X1R5G5B5,
        A4R4G4B4,
        R5G6B5,
        A8R8G8B8,
        X8R8G8B8,
        A8B8G8R8,
        B8G8R8A8,
        R8G8B8A8,
        // An 8-bit index into an A8R8G8B8 palette.
        I8,
        // Two pixels in four bytes: Y0 Cb Y1 Cr (YUY2), and Cb Y0 Cr Y1 (UYVY).
        YUY2,
        UYVY,
        DXT1,
        DXT3,
        DXT5
    };

    struct TextureFormatInfo
    {
        TextureLayout Layout;
        TexelEncoding Encoding;
        // Bytes a texel, or a block for compressed formats; YUV formats count two pixels.
        std::uint32_t Bytes;
    };

    // The NV097_SET_TEXTURE_FORMAT color format's description, where it is one the
    // conversion supports.
    std::optional<TextureFormatInfo> textureFormatInfo(std::uint32_t color) noexcept;

    // The bytes of one level of one face: rows of blocks for compressed formats, rows of
    // texels otherwise, and for volumes all slices.
    std::size_t levelBytes(const TextureFormatInfo& info, std::uint32_t width, std::uint32_t height, std::uint32_t depth) noexcept;

    // Converts a level read from title memory to four 8-bit channels, blue first, row
    // after row with no padding. Swizzled levels are unswizzled; linear ones read rows
    // pitch bytes apart. palette holds the A8R8G8B8 entries of indexed formats.
    void decodeLevel(const TextureFormatInfo& info, std::span<const std::byte> source, std::uint32_t width, std::uint32_t height, std::uint32_t depth, std::uint32_t pitch, std::span<const std::uint32_t> palette, std::vector<std::uint32_t>& out);

    // The Morton offsets of each coordinate of a swizzled level of the given size: the
    // texel (x, y, z) is at x + y + z of the returned masks' spread values. Exposed for
    // tests.
    struct SwizzleMasks
    {
        std::uint32_t X = 0;
        std::uint32_t Y = 0;
        std::uint32_t Z = 0;
    };

    SwizzleMasks swizzleMasks(std::uint32_t width, std::uint32_t height, std::uint32_t depth) noexcept;
}
