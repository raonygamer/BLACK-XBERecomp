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
        std::wstring ExclusiveDevice;
        bool RestorePosted{};

        void publish(HWND window)
        {
            CurrentMonitor = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
            Dimensions.store(std::bit_cast<std::uint64_t>(Output()), std::memory_order_relaxed);
        }

        void leaveExclusive()
        {
            if (!ExclusiveDevice.empty())
            {
                auto device = std::exchange(ExclusiveDevice, {});
                ChangeDisplaySettingsExW(device.c_str(), nullptr, nullptr, 0, nullptr);
            }
        }

        void place(HWND window, HMONITOR monitor)
        {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (!GetMonitorInfoW(monitor, &info))
                return;

            auto& settings = Get();
            DEVMODEW desktop{};
            desktop.dmSize = sizeof(desktop);
            if (settings.display_mode == DisplayMode::Fullscreen && settings.width && settings.height &&
                EnumDisplaySettingsW(info.szDevice, ENUM_REGISTRY_SETTINGS, &desktop) &&
                (settings.width != desktop.dmPelsWidth || settings.height != desktop.dmPelsHeight))
            {
                DEVMODEW mode{};
                mode.dmSize = sizeof(mode);
                mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
                mode.dmPelsWidth = settings.width;
                mode.dmPelsHeight = settings.height;
                if (ChangeDisplaySettingsExW(info.szDevice, &mode, nullptr, CDS_FULLSCREEN, nullptr) == DISP_CHANGE_SUCCESSFUL)
                {
                    ExclusiveDevice = info.szDevice;
                    GetMonitorInfoW(monitor, &info);
                }
            }
            const bool windowed = settings.display_mode == DisplayMode::Windowed;
            const DWORD style = windowed ? WS_OVERLAPPEDWINDOW : WS_POPUP;
            RECT area = info.rcMonitor;
            if (windowed)
            {
                const LONG clientWidth = settings.width && settings.height ? static_cast<LONG>(settings.width) : area.right - area.left;
                const LONG clientHeight = settings.width && settings.height ? static_cast<LONG>(settings.height) : area.bottom - area.top;
                area = { 0, 0, clientWidth, clientHeight };
                AdjustWindowRect(&area, style, FALSE);
                const LONG w = area.right - area.left, h = area.bottom - area.top;
                const auto& work = info.rcWork;
                const LONG x = work.left + (work.right - work.left - w) / 2, y = work.top + (work.bottom - work.top - h) / 2;
                area = { x, y, x + w, y + h };
            }
            SetWindowLongPtrW(window, GWL_STYLE, style | (IsWindowVisible(window) ? WS_VISIBLE : 0));
            SetWindowPos(window, HWND_NOTOPMOST, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_FRAMECHANGED);
        }

        void apply(HWND window)
        {
            if (Applying)
                return;
            Applying = true;
            std::optional<Placement> request;
            {
                std::lock_guard lock(PendingLock);
                request = std::exchange(Pending, std::nullopt);
            }
            const auto target = request ? findMonitor(request->Device) : MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
            leaveExclusive();
            if (request)
            {
                auto& settings = Get();
                settings.display_mode = request->Mode;
                settings.width = request->Width;
                settings.height = request->Height;
            }
            place(window, target);
            publish(window);
            Applying = false;
            RestorePosted = false;
        }

        void activate(HWND window, bool active, bool relaunching)
        {
            if (Applying || relaunching)
                return;
            if (!active && !ExclusiveDevice.empty())
            {
                leaveExclusive();
                ShowWindow(window, SW_MINIMIZE);
            }
            else if (active && ExclusiveDevice.empty() && !RestorePosted && Get().display_mode == DisplayMode::Fullscreen && Get().width && Get().height && IsWindowVisible(window))
            {
                RestorePosted = true;
                ApplyDisplay();
            }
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
        if (!s_State.Applying && (message == WM_DISPLAYCHANGE || message == WM_CREATE || (message == WM_MOVE && MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY) != s_State.CurrentMonitor)))
            s_State.publish(window);
    }

    void WindowOutput::apply(void* window)
    {
        s_State.apply(static_cast<HWND>(window));
    }

    void WindowOutput::activate(void* window, bool active, bool relaunching)
    {
        s_State.activate(static_cast<HWND>(window), active, relaunching);
    }

    void WindowOutput::release()
    {
        s_State.leaveExclusive();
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
