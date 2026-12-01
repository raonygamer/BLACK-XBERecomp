#pragma once
#include <cstddef>
#include <cstdint>
#include <dxgiformat.h>

namespace blackout
{
    struct FrameImage
    {
        DXGI_FORMAT Format;
        std::uint32_t Width, Height, RowBytes;
        const std::uint8_t* Pixels;
    };

    enum class FrameSource : std::uint8_t
    {
        None,
        Input,
        Image,
        Pass
    };
    struct FrameBinding
    {
        FrameSource Source{};
        std::size_t Index{};
    };
    struct FramePass
    {
        const char *Vertex, *Pixel;
        // UNKNOWN inherits the input format. Pass references must precede this pass.
        DXGI_FORMAT Output;
        FrameBinding Textures[3];
        bool Clear;
    };
    struct FrameProgram
    {
        const char* HLSL;
        const FramePass* Passes;
        std::size_t PassCount;
        const FrameImage* Images;
        std::size_t ImageCount;
    };
    // The selected immutable program stays valid while the provider is leased.
    // b1 contains inverse width, inverse height, width and height. The last pass is presented.
    struct FrameEffect
    {
        const FrameProgram* (*Select)();
        const FrameProgram* select() const
        {
            return Select();
        }
    };
    inline constexpr char FrameEffectService[] = "render.frame.effect.1";
}
