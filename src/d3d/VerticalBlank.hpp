#pragma once

#include <bkrnl/Kernel.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace blackout::d3d
{
    // The display's vertical blank, as the library's GPU miniport kept it from its interrupt
    // (0x273C40): each one counts in the device, sets the device's vertical blank event, which
    // D3DDevice_BlockUntilVerticalBlank waits on, and lets a swap waiting for its turn go on.
    //
    // Nothing paces it yet but a host clock: startClock stands in for the console's display.
    // A source driven by a real display calls signal() from its own thread instead, once
    // presentation keeps running at the display's rate whether or not the title has drawn a
    // new frame; until then the title and such a display would wait on each other.
    class VerticalBlank
    {
    public:
        // The console's display, in NTSC and in PAL-60.
        static constexpr std::chrono::nanoseconds ConsolePeriod{ 1'000'000'000 / 60 };

        explicit VerticalBlank(bkrnl::Kernel& kernel);
        // Stops the clock. Waits in progress return.
        ~VerticalBlank();
        VerticalBlank(const VerticalBlank&) = delete;
        VerticalBlank& operator=(const VerticalBlank&) = delete;

        // Starts a host clock signalling every period, once the device exists.
        void startClock(std::chrono::nanoseconds period);

        // One vertical blank. Safe to call from any thread, once the device exists.
        void signal();

        // Vertical blanks so far.
        std::uint64_t count() const;

        // Waits until more than target vertical blanks have passed, and returns how many have.
        // Gives up after a few periods, so that a display that stops pacing, or shutdown,
        // cannot hold the title.
        std::uint64_t waitPast(std::uint64_t target);

    private:
        void runClock(std::stop_token stop, std::chrono::nanoseconds period);

        bkrnl::Kernel& m_Kernel;
        mutable std::mutex m_Mutex;
        std::condition_variable m_Signalled;
        std::uint64_t m_Count = 0;
        bool m_ReportedCallback = false;
        bool m_ReportedLateWait = false;
        std::jthread m_Clock;
    };
}
