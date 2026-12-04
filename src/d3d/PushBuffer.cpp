#include "d3d/PushBuffer.hpp"

#include "Log.hpp"

#include <algorithm>
#include <span>

namespace blackout::d3d
{
    PushBuffer::PushBuffer(bkrnl::Kernel& kernel, nv2a::GPU& gpu) :
        m_Kernel(kernel),
        m_GPU(gpu)
    {
    }

    PushBuffer::~PushBuffer()
    {
        if (m_Base)
        {
            m_Kernel.freeContiguous(m_Base);
        }
    }

    bool PushBuffer::allocate(std::uint32_t size)
    {
        const std::uint32_t rounded = (std::max(size, 2 * Slack) + 0xFFF) & ~0xFFFu;
        const bjit::Address base = m_Kernel.allocateContiguous(rounded);
        if (!base)
        {
            return false;
        }
        if (m_Base)
        {
            m_Kernel.freeContiguous(m_Base);
        }
        m_Base = base;
        m_Size = rounded;
        m_Read = base;
        return true;
    }

    void PushBuffer::execute(bjit::Address push)
    {
        if (push < m_Read || push > limit())
        {
            logLine("d3d: the push pointer {:#010x} left the push buffer {:#010x} to {:#010x}", push, m_Base, limit());
            m_Read = push;
            return;
        }
        const std::span words(bjit::toPointer<const std::uint32_t>(m_Read), (push - m_Read) / 4);
        const nv2a::DecodeResult result = m_GPU.execute(words);
        if (result.Unsupported)
        {
            if (!m_ReportedUnsupported)
            {
                logLine("d3d: skipped push buffer word {:#010x}, a jump or call", words[result.Consumed]);
                m_ReportedUnsupported = true;
            }
            m_Read = push;
            return;
        }
        m_Read += static_cast<std::uint32_t>(result.Consumed * 4);
    }

    bjit::Address PushBuffer::makeSpace(bjit::Address push, std::uint32_t bytes)
    {
        execute(push);
        if (m_Read != push)
        {
            logLine("d3d: {} bytes of an incomplete method were dropped", push - m_Read);
        }
        if (bytes > m_Size - Slack && !allocate(bytes + Slack))
        {
            logLine("d3d: no memory for a {}-byte push buffer", bytes + Slack);
        }
        m_Read = m_Base;
        return m_Base;
    }
}
