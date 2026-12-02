#include "app/Presentation.hpp"
#include "app/WindowOutput.hpp"
#include "app/app.h"
#include <atomic>
#include <chrono>
#include <thread>
#include <windows.h>

namespace app
{
    namespace
    {
        std::atomic<float> s_FrameRate{};
        std::atomic<std::uint32_t> s_RenderPercent{ Get().render_percent }, s_Limit{ Get().fps_cap };
        std::atomic<bool> s_VSync{ Get().vsync };
        std::atomic<bool> s_RequestedHDR{}, s_HDRAvailable{};

        std::uint32_t refreshRate()
        {
            static ULONGLONG s_NextQuery{};
            static std::uint32_t s_Rate{};
            if (auto now = GetTickCount64(); now >= s_NextQuery)
            {
                s_NextQuery = now + 1000;
                MONITORINFOEXW monitor{};
                monitor.cbSize = sizeof(monitor);
                DEVMODEW mode{};
                mode.dmSize = sizeof(mode);
                const bool found = GetMonitorInfoW(MonitorFromWindow(static_cast<HWND>(Window()), MONITOR_DEFAULTTOPRIMARY), &monitor) &&
                                   EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode);
                s_Rate = found && mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 0;
            }
            return s_Rate;
        }

    }

    void recordFrameRate(float fps)
    {
        s_FrameRate.store(fps, std::memory_order_relaxed);
    }

    void recordHDRSupport(bool supported)
    {
        s_HDRAvailable.store(supported, std::memory_order_relaxed);
    }

    float renderFraction()
    {
        return s_RenderPercent.load(std::memory_order_relaxed) / 100.0f;
    }

    bool verticalSync()
    {
        return s_VSync.load(std::memory_order_relaxed);
    }

    void pacePresentation()
    {
        using Clock = std::chrono::steady_clock;
        static auto s_NextFrame = Clock::now();
        auto limit = s_Limit.load(std::memory_order_relaxed);
        if (limit == kFpsCapRefresh)
            limit = refreshRate();
        const auto now = Clock::now();
        if (!limit)
        {
            s_NextFrame = now;
            return;
        }
        const auto period = std::chrono::nanoseconds(1'000'000'000ull / limit);
        s_NextFrame += period;
        if (s_NextFrame < now - period)
            s_NextFrame = now;
        while (Clock::now() + std::chrono::milliseconds(2) < s_NextFrame)
            Sleep(1);
        while (Clock::now() < s_NextFrame)
            std::this_thread::yield();
    }

    bool requestedHDR()
    {
        return s_RequestedHDR.load(std::memory_order_relaxed);
    }

    const blackout::PresentationTiming& presentationTiming()
    {
        static constexpr blackout::PresentationTiming s_Timing{ []
        {
            return s_FrameRate.load(std::memory_order_relaxed);
        } };
        return s_Timing;
    }

    const blackout::Presentation& presentation()
    {
        static constexpr blackout::Presentation s_Operations{
            WindowOutput::request,
            [](std::uint32_t scale, std::uint32_t limit, bool vsync, bool hdr)
        {
            s_RenderPercent.store(scale, std::memory_order_relaxed);
            s_Limit.store(limit, std::memory_order_relaxed);
            s_VSync.store(vsync, std::memory_order_relaxed);
            s_RequestedHDR.store(hdr, std::memory_order_relaxed);
        },
            []
        {
            return s_HDRAvailable.load(std::memory_order_relaxed);
        }
        };
        return s_Operations;
    }
}
