#pragma once

#include "nv2a/Kelvin.hpp"
#include "nv2a/Surface.hpp"
#include "render/Renderer.hpp"

#include <cstdint>
#include <span>
#include <unordered_map>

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
    // form a pass.
    //
    // Not thread-safe: the Direct3D replacement serializes its calls.
    class GPU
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

        // Binds the surfaces later draws and clears render into, ending the pass when they
        // change. Either may be absent.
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

        render::TargetHandle colorTarget(const ColorSurface& surface);
        render::TargetHandle zetaTarget(const ZetaSurface& surface);
        render::TargetHandle target(const TargetKey& key, render::Format format);
        void beginPass();

        render::Renderer& m_Renderer;
        Kelvin m_Kelvin;
        ColorSurface m_Color;
        ZetaSurface m_Zeta;
        bjit::Address m_BackBuffer = 0;
        std::unordered_map<TargetKey, render::TargetHandle, TargetKeyHash> m_Targets;
    };
}
