#include "nv2a/GPU.hpp"

#include "Log.hpp"

#include <algorithm>

namespace blackout::nv2a
{
    namespace
    {
        // Every color format renders into 8-bit channels for now; R5G6B5 and the 1555
        // formats gain precision, B8 and G8B8 waste space.
        render::Format renderFormat(ColorFormat)
        {
            return render::Format::BGRA8;
        }

        render::Format renderFormat(ZetaFormat format)
        {
            return format == ZetaFormat::Z16 ? render::Format::Depth16 : render::Format::Depth24Stencil8;
        }

        bool hasMemory(const SurfaceMemory& memory)
        {
            return memory.Address != 0 && memory.Width != 0 && memory.Height != 0;
        }
    }

    std::size_t GPU::TargetKeyHash::operator()(const TargetKey& key) const noexcept
    {
        std::size_t hash = key.Address;
        hash = hash * 0x9E3779B97F4A7C15ull ^ (std::size_t(key.Width) << 32 | key.Height);
        return hash * 0x9E3779B97F4A7C15ull ^ key.Format;
    }

    GPU::GPU(render::Renderer& renderer) :
        m_Renderer(renderer)
    {
    }

    GPU::~GPU()
    {
        m_Renderer.endPass();
        for (const auto& [key, handle] : m_Targets)
        {
            m_Renderer.destroyTarget(handle);
        }
    }

    DecodeResult GPU::execute(std::span<const std::uint32_t> words)
    {
        return decodeMethods(words, m_Kelvin);
    }

    render::TargetHandle GPU::target(const TargetKey& key, render::Format format)
    {
        if (const auto it = m_Targets.find(key); it != m_Targets.end())
        {
            return it->second;
        }
        const render::TargetDescription description{
            .Size = { key.Width, key.Height },
            .PixelFormat = format,
            .TitleAddress = key.Address,
        };
        const render::TargetHandle handle = m_Renderer.createTarget(description);
        if (!handle)
        {
            logLine("nv2a: no render target for the surface at {:#010x} ({}x{})", key.Address, key.Width, key.Height);
        }
        // Failures are kept too, so that they are not retried at every draw.
        m_Targets.emplace(key, handle);
        return handle;
    }

    render::TargetHandle GPU::colorTarget(const ColorSurface& surface)
    {
        if (surface.Format == ColorFormat::None || !hasMemory(surface.Memory))
        {
            return {};
        }
        const TargetKey key{ surface.Memory.Address, surface.Memory.Width, surface.Memory.Height, static_cast<std::uint32_t>(surface.Format) };
        return target(key, renderFormat(surface.Format));
    }

    render::TargetHandle GPU::zetaTarget(const ZetaSurface& surface)
    {
        if (surface.Format == ZetaFormat::None || !hasMemory(surface.Memory))
        {
            return {};
        }
        // Zeta formats are kept apart from color ones at the same address.
        const TargetKey key{ surface.Memory.Address, surface.Memory.Width, surface.Memory.Height, 0x100u | static_cast<std::uint32_t>(surface.Format) };
        return target(key, renderFormat(surface.Format));
    }

    void GPU::setSurfaces(const ColorSurface& color, const ZetaSurface& zeta)
    {
        if (color == m_Color && zeta == m_Zeta)
        {
            return;
        }
        m_Renderer.endPass();
        m_Color = color;
        m_Zeta = zeta;
    }

    void GPU::beginPass()
    {
        if (m_Renderer.inPass())
        {
            return;
        }
        const render::TargetHandle color = colorTarget(m_Color);
        const render::TargetHandle depth = zetaTarget(m_Zeta);
        // A pass covers what both its targets have.
        render::Extent size;
        if (color && depth)
        {
            size = { std::min(m_Color.Memory.Width, m_Zeta.Memory.Width), std::min(m_Color.Memory.Height, m_Zeta.Memory.Height) };
        }
        else if (color)
        {
            size = { m_Color.Memory.Width, m_Color.Memory.Height };
        }
        else if (depth)
        {
            size = { m_Zeta.Memory.Width, m_Zeta.Memory.Height };
        }
        else
        {
            return;
        }
        m_Renderer.beginPass(color, depth, size, color && m_Color.Memory.Address == m_BackBuffer);
    }

    void GPU::clear(const ClearRequest& request)
    {
        beginPass();
        if (!m_Renderer.inPass())
        {
            return;
        }
        render::ClearValues values{
            .Color = request.Color,
            .Depth = request.Depth,
            .Stencil = request.Stencil,
            .DepthValue = request.DepthValue,
            .StencilValue = request.StencilValue,
            .Area = request.Area,
        };
        // A8R8G8B8 to red, green, blue and alpha.
        for (int channel = 0; channel < 3; channel++)
        {
            values.ColorValue[channel] = static_cast<float>(request.ColorValue >> (16 - channel * 8) & 0xFF) / 255.0f;
        }
        values.ColorValue[3] = static_cast<float>(request.ColorValue >> 24) / 255.0f;
        m_Renderer.clear(values);
    }

    void GPU::present(const ColorSurface& source)
    {
        m_Renderer.present(colorTarget(source), { source.Memory.Width, source.Memory.Height });
    }
}
