#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace blackout::shader::nv2a
{
    // One vertex program instruction: four words of NV2A microcode.
    using VertexInstruction = std::array<std::uint32_t, 4>;

    // The fog functions of NV097_SET_FOG_MODE, by what they compute.
    enum class FogFunction : std::uint8_t
    {
        None,
        Linear,
        Exponential,
        ExponentialSquared,
        LinearAbsolute,
        ExponentialAbsolute,
        ExponentialSquaredAbsolute
    };

    // Where the fixed-function pipeline takes its fog distance from (NV097_SET_FOG_GEN_MODE).
    enum class FogSource : std::uint8_t
    {
        SpecularAlpha,
        Radial,
        Planar,
        AbsolutePlanar,
        FogCoordinate
    };

    // How an attribute's data reaches the vertex shader.
    enum class AttributeDecode : std::uint8_t
    {
        // Floats, or normalized integers the vertex fetch converts.
        Plain,
        // Read as four components, of which the fourth is another's: w is 1.
        ForceW1,
        // NV2A CMP: three signed normalized components packed 11:11:10 in a uint.
        Packed
    };

    // Everything that changes the code of a vertex shader, and nothing else: constants
    // and inline attribute values are uniforms.
    struct VertexShaderKey
    {
        // A vertex program, rather than the fixed-function pipeline.
        bool Program = false;
        bool FlatShading = false;
        FogFunction Fog = FogFunction::None;
        // Fixed function only.
        FogSource FogFrom = FogSource::SpecularAlpha;
        // Fixed function only: a bit per stage whose texture matrix applies.
        std::uint8_t TextureMatrices = 0;
        // Attributes an array supplies; the rest read their inline value.
        std::uint16_t ArrayInputs = 0;
        std::array<AttributeDecode, 16> Decode{};
        // The program, from its start slot to its final instruction.
        std::vector<VertexInstruction> Instructions;

        friend bool operator==(const VertexShaderKey&, const VertexShaderKey&) = default;
    };

    struct VertexShaderKeyHash
    {
        std::size_t operator()(const VertexShaderKey& key) const noexcept;
    };

    // The attributes a vertex shader for key reads, a bit each; ArrayInputs and Decode
    // need only cover these.
    std::uint16_t vertexShaderInputs(const VertexShaderKey& key);

    // The program's instructions from start up to and including the one marked final; all
    // of them if none is.
    std::vector<VertexInstruction> vertexProgram(std::span<const VertexInstruction> slots, std::uint32_t start);

    // Translates a vertex program or the fixed-function state to a SPIR-V vertex shader
    // that writes the varyings of ShaderInterface.hpp.
    std::vector<std::uint32_t> translateVertexShader(const VertexShaderKey& key);
}
