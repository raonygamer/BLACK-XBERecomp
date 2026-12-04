#pragma once

#include <cstdint>
#include <string>

// The vocabulary of the renderer abstraction. Nothing here names a graphics API: backends
// translate it to their own.
namespace blackout::render
{
    enum class BackendKind : std::uint8_t
    {
        Vulkan,
        OpenGL,
        // Renders nothing; keeps the title running where no backend is available.
        Null
    };

    // What the backend in use can do. Features that only some backends or devices have,
    // such as ray tracing or an upscaler, are reported here and used only where they are.
    struct Capabilities
    {
        BackendKind Backend = BackendKind::Null;
        std::string DeviceName;
        std::uint32_t MaxTargetSize = 0;
        // Textures in BC1, BC2 and BC3, which the console calls DXT1 to DXT5.
        bool BlockCompression = false;
        // Depth beyond the clip volume is clamped rather than clipped.
        bool DepthClamp = false;
    };

    // The pixel formats of render targets.
    enum class Format : std::uint8_t
    {
        Unknown,
        // 8 bits a channel, blue in the lowest byte, as the console's A8R8G8B8.
        BGRA8,
        Depth24Stencil8,
        Depth16,
        // Texture formats only, in 4 by 4 blocks of 8 or 16 bytes.
        BC1,
        BC2,
        BC3
    };

    constexpr bool isDepth(Format format) noexcept
    {
        return format == Format::Depth24Stencil8 || format == Format::Depth16;
    }

    constexpr bool isBlockCompressed(Format format) noexcept
    {
        return format == Format::BC1 || format == Format::BC2 || format == Format::BC3;
    }

    struct Extent
    {
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;

        friend bool operator==(const Extent&, const Extent&) = default;
    };

    struct Rect
    {
        std::int32_t X = 0;
        std::int32_t Y = 0;
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;
    };

    // A render target the backend owns. Zero is no target.
    struct TargetHandle
    {
        std::uint32_t Value = 0;

        explicit operator bool() const noexcept
        {
            return Value != 0;
        }

        friend bool operator==(const TargetHandle&, const TargetHandle&) = default;
    };

    struct TargetDescription
    {
        Extent Size;
        Format PixelFormat = Format::Unknown;
        // The title memory the target stands for, such as a surface's data, for
        // diagnostics and for observers that relate targets to the title's resources.
        std::uint32_t TitleAddress = 0;
    };

    struct ClearValues
    {
        // Which parts to clear.
        bool Color = false;
        bool Depth = false;
        bool Stencil = false;
        // Red, green, blue and alpha, from 0 to 1.
        float ColorValue[4] = {};
        float DepthValue = 1.0f;
        std::uint8_t StencilValue = 0;
        // The area to clear, in target pixels.
        Rect Area;
    };
}
