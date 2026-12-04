#include "d3d/VerticalBlank.hpp"

#include "Log.hpp"
#include "d3d/D3DLayout.hpp"

#include <atomic>
#include <cstddef>

namespace blackout::d3d
{
    namespace
    {
        // How long a swap waits for a vertical blank before going on without one.
        constexpr std::chrono::milliseconds s_LongestWait{ 100 };
    }

    VerticalBlank::VerticalBlank(bkrnl::Kernel& kernel) :
        m_Kernel(kernel)
    {
    }

    VerticalBlank::~VerticalBlank()
    {
        m_Clock = {};
    }

    void VerticalBlank::startClock(std::chrono::nanoseconds period)
    {
        m_Clock = std::jthread([this, period](std::stop_token stop)
        {
            runClock(stop, period);
        });
    }

    void VerticalBlank::signal()
    {
        auto& device = *bjit::toPointer<layout::Device>(layout::Device::Instance);
        std::atomic_ref(device.VerticalBlankCount).fetch_add(1, std::memory_order_relaxed);
        m_Kernel.setEventObject(layout::Device::Instance + offsetof(layout::Device, VerticalBlankEvent));
        bool reportCallback = false;
        {
            std::scoped_lock lock(m_Mutex);
            m_Count++;
            // The callback is title code, which only a title thread can run; BLACK never
            // sets one.
            if (!m_ReportedCallback && std::atomic_ref(device.VerticalBlankCallback).load(std::memory_order_relaxed))
            {
                m_ReportedCallback = reportCallback = true;
            }
        }
        m_Signalled.notify_all();
        if (reportCallback)
        {
            logLine("d3d: the title set a vertical blank callback, which is not called");
        }
    }

    std::uint64_t VerticalBlank::count() const
    {
        std::scoped_lock lock(m_Mutex);
        return m_Count;
    }

    std::uint64_t VerticalBlank::waitPast(std::uint64_t target)
    {
        std::unique_lock lock(m_Mutex);
        if (!m_Signalled.wait_for(lock, s_LongestWait, [&]
        {
            return m_Count > target;
        }) &&
            !m_ReportedLateWait)
        {
            m_ReportedLateWait = true;
            logLine("d3d: no vertical blank came for {} ms; swaps go on without one", s_LongestWait.count());
        }
        return m_Count;
    }

    void VerticalBlank::runClock(std::stop_token stop, std::chrono::nanoseconds period)
    {
        using Clock = std::chrono::steady_clock;
        auto next = Clock::now() + period;
        while (!stop.stop_requested())
        {
            std::this_thread::sleep_until(next);
            signal();
            next += period;
            // After a stall, such as the process being stopped, the display goes on from
            // now rather than catching up with blanks that never were.
            if (const auto now = Clock::now(); next < now)
            {
                next = now + period;
            }
        }
    }
}
