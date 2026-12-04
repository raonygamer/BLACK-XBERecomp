#pragma once

#include "render/RenderTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// The renderer abstraction's vocabulary for drawing: shaders, textures, pipelines and draw
// calls. As with RenderTypes.hpp, nothing here names a graphics API.
namespace blackout::render
{
    // The resources every pipeline sees, at fixed bindings of one set: a uniform block
    // for the vertex stage, one for the fragment stage, and TextureSlots textures for the
    // fragment stage.
    namespace binding
    {
        constexpr std::uint32_t VertexUniforms = 0;
        constexpr std::uint32_t FragmentUniforms = 1;
        constexpr std::uint32_t FirstTexture = 2;
        constexpr std::uint32_t TextureSlots = 4;
        constexpr std::uint32_t MaxVertexAttributes = 16;
    }

    enum class ShaderStage : std::uint8_t
    {
        Vertex,
        Fragment
    };

    // A shader the backend owns, made from SPIR-V, the abstraction's one shader form.
    struct ShaderHandle
    {
        std::uint32_t Value = 0;

        explicit operator bool() const noexcept
        {
            return Value != 0;
        }

        friend bool operator==(const ShaderHandle&, const ShaderHandle&) = default;
    };

    // A texture the backend owns. Zero is no texture.
    struct TextureHandle
    {
        std::uint32_t Value = 0;

        explicit operator bool() const noexcept
        {
            return Value != 0;
        }

        friend bool operator==(const TextureHandle&, const TextureHandle&) = default;
    };

    enum class TextureType : std::uint8_t
    {
        Texture2D,
        // Six square faces, uploaded as layers 0 to 5.
        Cube,
        Volume
    };

    struct TextureDescription
    {
        TextureType Type = TextureType::Texture2D;
        Extent Size;
        // Slices of a volume.
        std::uint32_t Depth = 1;
        std::uint32_t Levels = 1;
        // BGRA8, or a block-compressed format where Capabilities::BlockCompression says so.
        Format PixelFormat = Format::BGRA8;
        // The title memory the texture stands for, for diagnostics.
        std::uint32_t TitleAddress = 0;
    };

    // The component types vertex attributes are stored as; all reach shaders as floats
    // except UInt32.
    enum class VertexComponent : std::uint8_t
    {
        Float32,
        // Normalized to 0 to 1.
        UNorm8,
        // Four normalized bytes stored blue, green, red, alpha, as D3DCOLOR is.
        UNorm8BGRA,
        // Normalized to -1 to 1.
        SNorm16,
        // Signed integers converted to floats.
        SInt16,
        UInt32
    };

    struct VertexFormat
    {
        VertexComponent Type = VertexComponent::Float32;
        // 1 to 4; UNorm8BGRA always has 4.
        std::uint8_t Count = 4;

        friend bool operator==(const VertexFormat&, const VertexFormat&) = default;
    };

    struct VertexAttribute
    {
        std::uint8_t Location = 0;
        std::uint8_t Binding = 0;
        VertexFormat Format;
        std::uint32_t Offset = 0;

        friend bool operator==(const VertexAttribute&, const VertexAttribute&) = default;
    };

    struct VertexBinding
    {
        std::uint32_t Stride = 0;

        friend bool operator==(const VertexBinding&, const VertexBinding&) = default;
    };

    enum class Topology : std::uint8_t
    {
        Points,
        Lines,
        LineStrip,
        Triangles,
        TriangleStrip,
        TriangleFan
    };

    enum class BlendFactor : std::uint8_t
    {
        Zero,
        One,
        SourceColor,
        InverseSourceColor,
        SourceAlpha,
        InverseSourceAlpha,
        DestinationAlpha,
        InverseDestinationAlpha,
        DestinationColor,
        InverseDestinationColor,
        SourceAlphaSaturate,
        ConstantColor,
        InverseConstantColor,
        ConstantAlpha,
        InverseConstantAlpha
    };

    enum class BlendOperation : std::uint8_t
    {
        Add,
        Subtract,
        ReverseSubtract,
        Minimum,
        Maximum
    };

    enum class CompareOperation : std::uint8_t
    {
        Never,
        Less,
        Equal,
        LessEqual,
        Greater,
        NotEqual,
        GreaterEqual,
        Always
    };

    enum class StencilOperation : std::uint8_t
    {
        Keep,
        Zero,
        Replace,
        IncrementClamp,
        DecrementClamp,
        Invert,
        IncrementWrap,
        DecrementWrap
    };

    enum class CullMode : std::uint8_t
    {
        None,
        Front,
        Back,
        FrontAndBack
    };

    // The winding of front faces in target pixels, whose y grows downward.
    enum class FrontFace : std::uint8_t
    {
        Clockwise,
        CounterClockwise
    };

    struct BlendState
    {
        bool Enable = false;
        BlendFactor SourceColor = BlendFactor::One;
        BlendFactor DestinationColor = BlendFactor::Zero;
        BlendFactor SourceAlpha = BlendFactor::One;
        BlendFactor DestinationAlpha = BlendFactor::Zero;
        BlendOperation ColorOperation = BlendOperation::Add;
        BlendOperation AlphaOperation = BlendOperation::Add;
        // Red, green, blue and alpha in bits 0 to 3.
        std::uint8_t WriteMask = 0xF;

        friend bool operator==(const BlendState&, const BlendState&) = default;
    };

    // What a backend compiles into a pipeline. Backends cache pipelines by it.
    struct PipelineDescription
    {
        ShaderHandle VertexShader;
        ShaderHandle FragmentShader;
        Topology PrimitiveTopology = Topology::Triangles;
        std::uint8_t AttributeCount = 0;
        std::uint8_t BindingCount = 0;
        std::array<VertexAttribute, binding::MaxVertexAttributes> Attributes{};
        std::array<VertexBinding, binding::MaxVertexAttributes> Bindings{};
        BlendState Blend;
        // The pass's formats, Unknown where it has no such target.
        Format ColorFormat = Format::Unknown;
        Format DepthFormat = Format::Unknown;

        friend bool operator==(const PipelineDescription&, const PipelineDescription&) = default;
    };

    std::size_t hashOf(const PipelineDescription& description) noexcept;

    struct StencilState
    {
        bool Enable = false;
        StencilOperation Fail = StencilOperation::Keep;
        StencilOperation DepthFail = StencilOperation::Keep;
        StencilOperation Pass = StencilOperation::Keep;
        CompareOperation Compare = CompareOperation::Always;
        std::uint8_t Reference = 0;
        std::uint8_t CompareMask = 0xFF;
        std::uint8_t WriteMask = 0xFF;
    };

    // State a draw sets without a pipeline of its own.
    struct DrawState
    {
        bool DepthTest = false;
        bool DepthWrite = false;
        CompareOperation DepthCompare = CompareOperation::LessEqual;
        StencilState Stencil;
        CullMode Cull = CullMode::None;
        FrontFace Front = FrontFace::CounterClockwise;
        // Constant and slope-scaled depth offsets, in depth buffer units, where enabled.
        bool DepthBias = false;
        float DepthBiasConstant = 0.0f;
        float DepthBiasSlope = 0.0f;
        std::array<float, 4> BlendConstant{};
        // In target pixels; the viewport maps clip space onto it.
        Rect Viewport;
        Rect Scissor;
    };

    enum class Filter : std::uint8_t
    {
        Nearest,
        Linear
    };

    enum class MipmapMode : std::uint8_t
    {
        // Level 0 only.
        None,
        Nearest,
        Linear
    };

    enum class AddressMode : std::uint8_t
    {
        Repeat,
        MirroredRepeat,
        ClampToEdge,
        ClampToBorder
    };

    struct SamplerDescription
    {
        Filter Minify = Filter::Linear;
        Filter Magnify = Filter::Linear;
        MipmapMode Mipmap = MipmapMode::None;
        AddressMode U = AddressMode::Repeat;
        AddressMode V = AddressMode::Repeat;
        AddressMode W = AddressMode::Repeat;
        float LevelBias = 0.0f;
        // Opaque white border rather than transparent black.
        bool WhiteBorder = false;

        friend bool operator==(const SamplerDescription&, const SamplerDescription&) = default;
    };

    // A texture slot's contents: a texture, a render target, or neither, which reads as
    // transparent black.
    struct TextureBinding
    {
        TextureHandle Texture;
        TargetHandle Target;
        SamplerDescription Sampler;
        // The type the shader samples the slot as, so that an empty slot can still be
        // bound to it.
        TextureType Type = TextureType::Texture2D;
    };

    // A uniform block's contents for one draw. Draws that give the same nonzero Version as
    // the draw before them reuse its copy instead of copying again.
    struct UniformData
    {
        std::span<const std::byte> Bytes;
        std::uint64_t Version = 0;
    };

    struct DrawCall
    {
        PipelineDescription Pipeline;
        DrawState State;
        // Each binding's vertices; the backend copies them while recording.
        std::array<std::span<const std::byte>, binding::MaxVertexAttributes> Vertices{};
        // Indices into the vertices, 16 or 32 bits each; empty for a draw of Count vertices
        // in order.
        std::span<const std::byte> Indices;
        bool WideIndices = false;
        std::uint32_t Count = 0;
        UniformData VertexUniforms;
        UniformData FragmentUniforms;
        std::array<TextureBinding, binding::TextureSlots> Textures{};
    };
}
