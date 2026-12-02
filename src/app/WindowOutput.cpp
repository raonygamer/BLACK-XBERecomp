#include "WindowOutput.hpp"
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <algorithm>
#include <atomic>
#include <bit>
#include <optional>
#include <utility>
#include <windows.h>

namespace app
{
    namespace
    {
        constexpr UINT s_ApplyDisplay = WM_APP + 1; // SDK window-thread display dispatch

        HMONITOR findMonitor(const std::string& device)
        {
            struct Search
            {
                const std::string& Device;
                HMONITOR Result{};
            } search{ device };

            if (!device.empty())
                EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL
                {
                    auto& search = *reinterpret_cast<Search*>(data);
                    MONITORINFOEXA info{};
                    info.cbSize = sizeof(info);
                    if (GetMonitorInfoA(monitor, &info) && search.Device == info.szDevice)
                        search.Result = monitor;
                    return !search.Result;
                }, reinterpret_cast<LPARAM>(&search));
            return search.Result ? search.Result : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
        }

    }

    struct WindowOutput::State
    {
        struct Placement
        {
            std::string Device;
            DisplayMode Mode;
            std::uint32_t Width, Height;
        };

        std::optional<Placement> Pending;
        std::mutex PendingLock;
        std::atomic<std::uint64_t> Dimensions{};
        bool Applying{};
        HMONITOR CurrentMonitor{};

        void publish(HWND window)
        {
            CurrentMonitor = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
            Dimensions.store(std::bit_cast<std::uint64_t>(Output()), std::memory_order_relaxed);
        }

        void apply(HWND window)
        {
            if (Applying)
                return;
            std::optional<Placement> request;
            {
                std::lock_guard lock(PendingLock);
                request = std::exchange(Pending, std::nullopt);
            }
            if (!request)
                return;
            Applying = true;
            auto& settings = Get();
            const auto target = findMonitor(request->Device);
            if (target && target != MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY))
            {
                // Let the SDK release its exclusive mode on the old output, while that output still owns the window.
                if (settings.display_mode == DisplayMode::Fullscreen && settings.width && settings.height)
                {
                    settings.display_mode = DisplayMode::Borderless;
                    SendMessageW(window, s_ApplyDisplay, 0, 0);
                }
                MONITORINFO info{ sizeof(info) };
                if (GetMonitorInfoW(target, &info))
                {
                    const RECT& area = info.rcMonitor;
                    SetWindowPos(window, nullptr, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            settings.display_mode = request->Mode;
            settings.width = request->Width;
            settings.height = request->Height;
            Applying = false;
            publish(window);
        }

        void request(const blackout::WindowPlacement& placement)
        {
            {
                std::lock_guard lock(PendingLock);
                const bool posted = Pending.has_value();
                Pending.emplace(placement.Monitor ? placement.Monitor : "", static_cast<DisplayMode>(placement.Mode), placement.Width, placement.Height);
                if (posted)
                    return;
            }
            ApplyDisplay();
        }
    };

    WindowOutput::State WindowOutput::s_State;

    void WindowOutput::request(const blackout::WindowPlacement& placement)
    {
        s_State.request(placement);
    }

    void WindowOutput::message(void* handle, std::uint32_t message)
    {
        const auto window = static_cast<HWND>(handle);
        if (message == s_ApplyDisplay)
            s_State.apply(window);
        else if (!s_State.Applying && (message == WM_DISPLAYCHANGE || message == WM_CREATE || (message == WM_MOVE && MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY) != s_State.CurrentMonitor)))
            s_State.publish(window);
    }

    Mode WindowOutput::dimensions()
    {
        return std::bit_cast<Mode>(s_State.Dimensions.load(std::memory_order_relaxed));
    }

    float WindowOutput::aspect()
    {
        const auto size = dimensions();
        return std::max(static_cast<float>(size.width) / std::max(size.height, 1u), 4.0f / 3.0f);
    }
}
