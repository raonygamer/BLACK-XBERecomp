#pragma once

#include "nv2a/Kelvin.hpp"
#include "nv2a/MethodDecoder.hpp"
#include "nv2a/PrimitiveAssembly.hpp"
#include "nv2a/ShaderCache.hpp"
#include "nv2a/Surface.hpp"
#include "nv2a/TextureCache.hpp"
#include "render/Renderer.hpp"
#include "shader/nv2a/ShaderInterface.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace blackout::nv2a
{
    struct ClearRequest
    {
        bool Color = false;
        bool Depth = false;
        bool Stencil = false;
        // A8R8G8B8.
        std::uint32_t ColorValue = 0;
        // From 0 to 1.
        float DepthValue = 1.0f;
        std::uint8_t StencilValue = 0;
        render::Rect Area;
    };

    // The NV2A-style layer: what the console's GPU does with the state the Direct3D
    // replacement and the title's methods give it, rendered through the renderer
    // abstraction. Surfaces become render targets, and draws and clears into the same ones
    // form a pass. Draws are translated from the Kelvin state into shaders, textures,
    // pipeline state and uniforms, and their vertices are read from title memory as they
    // are recorded.
    //
    // Not thread-safe: the Direct3D replacement serializes its calls.
    class GPU final : public MethodSink
    {
    public:
        explicit GPU(render::Renderer& renderer);
        ~GPU();
        GPU(const GPU&) = delete;
        GPU& operator=(const GPU&) = delete;

        render::Renderer& renderer() noexcept
        {
            return m_Renderer;
        }

        const Kelvin& kelvin() const noexcept
        {
            return m_Kelvin;
        }

        // Applies methods the title's Direct3D library wrote. Returns the words used; see
        // decodeMethods.
        DecodeResult execute(std::span<const std::uint32_t> words);

        void method(std::uint32_t subchannel, std::uint32_t method, std::uint32_t value) override;

        // Binds the surfaces later draws and clears render into, ending the pass when they
        // change. Either may be absent. The Direct3D replacement decides them, as it
        // decides what is rendered where; the surface methods the library pushes are its
        // view of the hardware and are not read.
        void setSurfaces(const ColorSurface& color, const ZetaSurface& zeta);

        // The surface the next present shows, which passes into it are marked as drawing.
        void setBackBuffer(bjit::Address address) noexcept
        {
            m_BackBuffer = address;
        }

        void clear(const ClearRequest& request);
        // Ends the frame, showing source.
        void present(const ColorSurface& source);

    private:
        struct TargetKey
        {
            bjit::Address Address;
            std::uint32_t Width;
            std::uint32_t Height;
            std::uint32_t Format;

            friend bool operator==(const TargetKey&, const TargetKey&) = default;
        };

        struct TargetKeyHash
        {
            std::size_t operator()(const TargetKey& key) const noexcept;
        };

        // Where a primitive's vertices come from.
        enum class VertexSource : std::uint8_t
        {
            None,
            // Arrays, drawn in order from ranges or through indices.
            Arrays,
            // Whole vertices written into the methods.
            Inline,
            // Vertices made of the inline attribute values, one per position written.
            Immediate
        };

        struct ArrayRange
        {
            std::uint32_t First;
            std::uint32_t Count;
        };

        render::TargetHandle colorTarget(const ColorSurface& surface);
        render::TargetHandle zetaTarget(const ZetaSurface& surface);
        render::TargetHandle target(const TargetKey& key, render::Format format);
        // A color target the title drew into at address, for a texture over its memory.
        const TargetKey* targetAt(bjit::Address address) const;
        void beginPass();
        void clearFromMethods();

        void beginPrimitive(Primitive primitive);
        void endPrimitive();
        void addImmediateVertex();
        // Records the primitive gathered since the begin.
        void draw();
        // Fills the call's textures and the fragment shader key's texture kinds.
        void bindTextures(render::DrawCall& call, shader::nv2a::FragmentShaderKey& key, shader::nv2a::FragmentConstants& constants);
        void fillState(render::DrawCall& call) const;
        shader::nv2a::FragmentShaderKey fragmentKey() const;
        void fillFragmentConstants(shader::nv2a::FragmentConstants& constants) const;
        void fillVertexConstants(shader::nv2a::VertexConstants& constants) const;

        render::Renderer& m_Renderer;
        Kelvin m_Kelvin;
        ShaderCache m_Shaders;
        TextureCache m_Textures;
        ColorSurface m_Color;
        ZetaSurface m_Zeta;
        bjit::Address m_BackBuffer = 0;
        std::unordered_map<TargetKey, render::TargetHandle, TargetKeyHash> m_Targets;
        bool m_ReportedSubchannel = false;

        // The primitive being gathered.
        Primitive m_Primitive = Primitive::None;
        VertexSource m_Source = VertexSource::None;
        std::vector<ArrayRange> m_Ranges;
        std::vector<std::uint32_t> m_Elements;
        std::vector<std::uint32_t> m_InlineWords;
        std::vector<Kelvin::Vector> m_ImmediateVertices;

        // Scratch kept between draws, so that draws do not allocate.
        std::vector<std::uint32_t> m_Sequence;
        std::vector<std::uint32_t> m_Indices;
        shader::nv2a::VertexConstants m_VertexConstants{};
        shader::nv2a::FragmentConstants m_FragmentConstants{};
        std::uint64_t m_VertexConstantsVersion = 0;
        std::uint64_t m_PassGeneration = 1;
        // The open pass's targets and size.
        render::TargetHandle m_PassColor;
        render::TargetHandle m_PassDepth;
        render::Extent m_PassSize;
    };
}
