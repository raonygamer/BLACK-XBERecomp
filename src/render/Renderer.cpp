#include "render/Renderer.hpp"

#include <algorithm>

namespace blackout::render
{
    std::size_t hashOf(const PipelineDescription& description) noexcept
    {
        // FNV-1a over the fields; the attributes and bindings past their counts are left
        // out, as equality still compares them.
        std::uint64_t hash = 14695981039346656037ull;
        const auto mix = [&hash](std::uint64_t value)
        {
            for (int i = 0; i < 8; i++)
            {
                hash = (hash ^ (value & 0xFF)) * 1099511628211ull;
                value >>= 8;
            }
        };
        mix(description.VertexShader.Value | std::uint64_t{ description.FragmentShader.Value } << 32);
        mix(static_cast<std::uint64_t>(description.PrimitiveTopology) | std::uint64_t{ description.AttributeCount } << 8 | std::uint64_t{ description.BindingCount } << 16 |
            static_cast<std::uint64_t>(description.ColorFormat) << 24 | static_cast<std::uint64_t>(description.DepthFormat) << 32);
        for (std::uint32_t i = 0; i < description.AttributeCount; i++)
        {
            const VertexAttribute& attribute = description.Attributes[i];
            mix(attribute.Location | attribute.Binding << 8 | static_cast<std::uint64_t>(attribute.Format.Type) << 16 | std::uint64_t{ attribute.Format.Count } << 24 |
                std::uint64_t{ attribute.Offset } << 32);
        }
        for (std::uint32_t i = 0; i < description.BindingCount; i++)
        {
            mix(description.Bindings[i].Stride);
        }
        const BlendState& blend = description.Blend;
        mix(static_cast<std::uint64_t>(blend.Enable) | static_cast<std::uint64_t>(blend.SourceColor) << 8 | static_cast<std::uint64_t>(blend.DestinationColor) << 16 |
            static_cast<std::uint64_t>(blend.SourceAlpha) << 24 | static_cast<std::uint64_t>(blend.DestinationAlpha) << 32 |
            static_cast<std::uint64_t>(blend.ColorOperation) << 40 | static_cast<std::uint64_t>(blend.AlphaOperation) << 48 | std::uint64_t{ blend.WriteMask } << 56);
        return static_cast<std::size_t>(hash);
    }

    void Renderer::addObserver(PassObserver& observer)
    {
        if (std::ranges::find(m_Observers, &observer) == m_Observers.end())
        {
            m_Observers.push_back(&observer);
        }
    }

    void Renderer::removeObserver(PassObserver& observer)
    {
        std::erase(m_Observers, &observer);
    }

    void Renderer::beginFrame()
    {
        m_FrameOpen = true;
        m_PassCount = 0;
        onFrameBegin(m_Frame);
        for (PassObserver* observer : m_Observers)
        {
            observer->frameBegin(*this, m_Frame);
        }
    }

    void Renderer::beginPass(TargetHandle color, TargetHandle depth, Extent size, bool backBuffer)
    {
        endPass();
        if (!m_FrameOpen)
        {
            beginFrame();
        }
        m_Pass = PassInfo{
            .Frame = m_Frame.Index,
            .Index = m_PassCount++,
            .Color = color,
            .Depth = depth,
            .Size = size,
            .BackBuffer = backBuffer,
        };
        for (PassObserver* observer : m_Observers)
        {
            observer->passBegin(*this, *m_Pass);
        }
        onPassBegin(*m_Pass);
    }

    void Renderer::endPass()
    {
        if (!m_Pass)
        {
            return;
        }
        const PassInfo pass = *m_Pass;
        onPassEnd(pass);
        m_Pass.reset();
        for (PassObserver* observer : m_Observers)
        {
            observer->passEnd(*this, pass);
        }
    }

    void Renderer::clear(const ClearValues& values)
    {
        if (m_Pass)
        {
            onClear(*m_Pass, values);
        }
    }

    void Renderer::draw(const DrawCall& call)
    {
        if (m_Pass && call.Count != 0)
        {
            onDraw(*m_Pass, call);
        }
    }

    void Renderer::present(TargetHandle source, Extent size)
    {
        endPass();
        if (!m_FrameOpen)
        {
            beginFrame();
        }
        const PresentInfo present{ .Frame = m_Frame.Index, .Source = source, .Size = size };
        for (PassObserver* observer : m_Observers)
        {
            observer->present(*this, present);
        }
        onPresent(present);
        for (PassObserver* observer : m_Observers)
        {
            observer->frameEnd(*this, m_Frame);
        }
        m_FrameOpen = false;
        m_Frame.Index++;
    }
}
