#include "render/Renderer.hpp"

#include <algorithm>

namespace blackout::render
{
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
