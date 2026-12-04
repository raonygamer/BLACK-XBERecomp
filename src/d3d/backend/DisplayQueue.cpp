#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "core/log.h"
#include "d3d/backend/DisplayQueue.hpp"

namespace gpu::d3d12
{

    namespace
    {

        // longer than a frame at any refresh rate worth showing, short enough to stay ahead of the title's streaming
        constexpr std::chrono::milliseconds s_Limit{ 100 };
        // while stalled, frames come no faster than this unless the title already runs slower
        constexpr std::chrono::milliseconds s_StalledPeriod{ 16 };
        // slots in close succession before the display counts as back: a throttled one still frees a slot now and then
        constexpr unsigned s_RecoverySlots = 3;

    } // namespace

    DisplayQueue::~DisplayQueue()
    {
        detach();
    }

    void DisplayQueue::detach()
    {
        if (m_Slot)
            CloseHandle(m_Slot);
        m_Slot = nullptr;
        m_Stalled = false;
    }

    void DisplayQueue::attach(IDXGISwapChain3& swap, UINT latency)
    {
        if (FAILED(swap.SetMaximumFrameLatency(latency)))
            return;
        m_Slot = swap.GetFrameLatencyWaitableObject();
    }

    bool DisplayQueue::acquire()
    {
        if (!m_Slot)
            return true;
        std::chrono::milliseconds timeout = s_Limit;
        if (m_Stalled)
        {
            const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - m_LastAttempt);
            timeout = since < s_StalledPeriod ? s_StalledPeriod - since : std::chrono::milliseconds{};
        }
        const DWORD result = WaitForSingleObject(m_Slot, static_cast<DWORD>(timeout.count()));
        const auto now = Clock::now();
        m_LastAttempt = now;
        if (result == WAIT_TIMEOUT)
        {
            if (!m_Stalled)
                stall(now);
            return false;
        }
        if (result != WAIT_OBJECT_0)
        {
            LOGE("d3d12: the frame latency wait failed (%lu), presenting without it", GetLastError());
            CloseHandle(m_Slot);
            m_Slot = nullptr;
            return true;
        }
        if (m_Stalled)
            recover(now);
        m_LastSlot = now;
        return true;
    }

    void DisplayQueue::stall(Clock::time_point now)
    {
        m_Stalled = true;
        m_Recovering = 0;
        m_StalledAt = now;
        LOGR("d3d12: the display stopped taking frames, running on without it");
    }

    void DisplayQueue::recover(Clock::time_point now)
    {
        m_Recovering = now - m_LastSlot < s_Limit ? m_Recovering + 1 : 1;
        if (m_Recovering < s_RecoverySlots)
            return;
        m_Stalled = false;
        LOGR("d3d12: the display takes frames again after %.1f s", std::chrono::duration<double>(now - m_StalledAt).count());
    }

} // namespace gpu::d3d12
