#pragma once

#include <array>
#include <cstdint>

// What the shaders translated from the NV2A's state share with the NV2A layer that fills
// their constants and the renderer that binds them: descriptor bindings, the locations
// between stages, and the uniform blocks' layouts (std140, vec4 arrays only).
namespace blackout::shader::nv2a
{
    using Vec4 = std::array<float, 4>;

    constexpr std::uint32_t AttributeCount = 16;
    constexpr std::uint32_t ConstantRegisters = 192;
    constexpr std::uint32_t TextureStages = 4;
    constexpr std::uint32_t CombinerStages = 8;

    constexpr std::uint32_t VertexConstantsBinding = 0;
    constexpr std::uint32_t FragmentConstantsBinding = 1;
    // Texture stage i binds at FirstTextureBinding + i.
    constexpr std::uint32_t FirstTextureBinding = 2;

    // The vertex shader's outputs and the fragment shader's inputs.
    enum Varying : std::uint32_t
    {
        DiffuseVarying = 0,
        SpecularVarying = 1,
        BackDiffuseVarying = 2,
        BackSpecularVarying = 3,
        // Texture coordinates of stage i at FirstTextureVarying + i.
        FirstTextureVarying = 4,
        FogVarying = 8
    };

    // The vertex shader's constants.
    struct VertexConstants
    {
        // The transform constants, which the fixed-function matrices share.
        std::array<Vec4, ConstantRegisters> Constants;
        // The value of each attribute no array supplies.
        std::array<Vec4, AttributeCount> InlineAttributes;
        // The target's width and height in pixels, the reciprocal of the depth range's
        // maximum, and 0.
        Vec4 Surface;
        // The fog parameters: the bias and the scale of the fog mode's function.
        Vec4 Fog;

        // The members in order, as vec4 array lengths.
        static constexpr std::array<std::uint32_t, 4> Members = { ConstantRegisters, AttributeCount, 1, 1 };
    };

    static_assert(sizeof(VertexConstants) == (ConstantRegisters + AttributeCount + 2) * 16);

    // The fragment shader's constants.
    struct FragmentConstants
    {
        // Each combiner stage's two constant colors; the final combiner's after them.
        std::array<Vec4, CombinerStages> Factor0;
        std::array<Vec4, CombinerStages> Factor1;
        std::array<Vec4, 2> FinalFactor;
        Vec4 FogColor;
        // The alpha test's reference, from 0 to 255, in x.
        Vec4 AlphaReference;
        // Per stage: what texel coordinates multiply by to become normalized, for textures
        // the NV2A addresses in texels.
        std::array<Vec4, TextureStages> TextureScale;
        // Per stage: the bump environment matrix (00, 01, 10, 11), then the luminance
        // scale and offset in x and y.
        std::array<Vec4, TextureStages> BumpMatrix;
        std::array<Vec4, TextureStages> BumpLuminance;

        static constexpr std::array<std::uint32_t, 8> Members = { CombinerStages, CombinerStages, 2, 1, 1, TextureStages, TextureStages, TextureStages };
    };

    static_assert(sizeof(FragmentConstants) == (2 * CombinerStages + 2 + 2 + 3 * TextureStages) * 16);

    // The transform constants the fixed-function state lives in, as the NV2A's vertex
    // processor keeps it (xemu's NV_IGRAPH_XF_XFCTX_* layout).
    namespace transform
    {
        constexpr std::uint32_t CompositeMatrix = 0x00;
        constexpr std::uint32_t ProjectionMatrix = 0x04;
        // Model view matrix i at ModelViewMatrix + i * 8, its inverse at + 4.
        constexpr std::uint32_t ModelViewMatrix = 0x08;
        constexpr std::uint32_t FogPlane = 0x39;
        constexpr std::uint32_t ViewportScale = 0x3A;
        constexpr std::uint32_t ViewportOffset = 0x3B;
        // Texture matrix i at TextureMatrix + i * 8.
        constexpr std::uint32_t TextureMatrix = 0x44;
    }
}
