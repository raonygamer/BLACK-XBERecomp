// The swap chain's frame slots, so a display that stops taking frames cannot stall the title
#pragma once
#include <chrono>
#include <dxgi1_4.h>

namespace gpu::d3d12
{

    class DisplayQueue
    {
    public:
        DisplayQueue() = default;
        DisplayQueue(const DisplayQueue&) = delete;
        DisplayQueue& operator=(const DisplayQueue&) = delete;
        ~DisplayQueue();

        // takes over the pacing of a swap chain created with the frame latency waitable flag
        void attach(IDXGISwapChain3& swap, UINT latency);

        // lets go of the attached swap chain, which is about to be released
        void detach();

        // true when a frame can be presented without blocking. Each true answer takes one slot, so present after it.
        // Without a waitable swap chain the answer is always true and Present itself waits.
        bool acquire();

    private:
        using Clock = std::chrono::steady_clock;

        void stall(Clock::time_point now);
        void recover(Clock::time_point now);

        HANDLE m_Slot = nullptr;
        bool m_Stalled = false;
        unsigned m_Recovering = 0;
        Clock::time_point m_StalledAt{};
        Clock::time_point m_LastAttempt{};
        Clock::time_point m_LastSlot{};
    };

} // namespace gpu::d3d12
