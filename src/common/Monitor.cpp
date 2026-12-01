#include "common/Monitor.hpp"

#include "app/app.h"
#include <iterator>
#include <mutex>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "common/Aspect.hpp"
#include "common/Options.hpp"

namespace game
{

    namespace
    {

        // the setting, copied under the panel's lock
        std::string monitor()
        {
            std::lock_guard lock(app::UiLock());
            return opt().Monitor;
        }

        // the primary for empty or one not connected
        HMONITOR monitorHandle(const std::string& device)
        {
            struct Find
            {
                std::wstring Device;
                HMONITOR Found;
            } find{ std::wstring(device.begin(), device.end()), nullptr };
            auto match = [](HMONITOR mon, HDC, LPRECT, LPARAM p) -> BOOL
            {
                auto* f = reinterpret_cast<Find*>(p);
                MONITORINFOEXW mi{};
                mi.cbSize = sizeof(mi);
                if (GetMonitorInfoW(mon, &mi) && f->Device == mi.szDevice)
                    f->Found = mon;
                return !f->Found;
            };
            if (!device.empty())
                EnumDisplayMonitors(nullptr, nullptr, match, LPARAM(&find));
            return find.Found ? find.Found : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        }

        // the host restores a fullscreen mode only on the window's monitor, so the one left behind is restored here
        void ensureDesktopMode(HMONITOR mon)
        {
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            DEVMODEW current{};
            current.dmSize = sizeof(current);
            DEVMODEW desktop{};
            desktop.dmSize = sizeof(desktop);
            if (!GetMonitorInfoW(mon, &mi))
                return;
            if (!EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &current))
                return;
            if (!EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &desktop))
                return;
            if (current.dmPelsWidth == desktop.dmPelsWidth && current.dmPelsHeight == desktop.dmPelsHeight)
                return;
            ChangeDisplaySettingsExW(mi.szDevice, nullptr, nullptr, 0, nullptr);
        }

    } // namespace

    void updateWindowMonitor(void* window)
    {
        HWND hwnd = static_cast<HWND>(window);
        HMONITOR target = monitorHandle(monitor());
        HMONITOR current = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
        if (target == current)
            return;
        // first: restoring the left monitor's mode can shift the target's rect
        ensureDesktopMode(current);
        MONITORINFO mi{ sizeof(mi) };
        if (!GetMonitorInfoW(target, &mi))
            return;
        const RECT& m = mi.rcMonitor;
        SetWindowPos(hwnd, nullptr, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_NOZORDER | SWP_NOACTIVATE);
        MonitorMoves++;
    }

    void updateSplashMonitor()
    {
        // the splash is made on this thread, before the game window
        auto match = [](HWND hwnd, LPARAM p) -> BOOL
        {
            wchar_t name[64] = L"";
            GetClassNameW(hwnd, name, int(std::size(name)));
            std::wstring splash = std::wstring(app::kGame.name) + L"Splash"; // splash.cpp's window class
            if (splash != name)
                return TRUE;
            *reinterpret_cast<HWND*>(p) = hwnd;
            return FALSE;
        };
        HWND splash = nullptr;
        EnumThreadWindows(GetCurrentThreadId(), match, LPARAM(&splash));
        if (!splash)
            return;
        RECT r{};
        MONITORINFO mi{ sizeof(mi) };
        if (!GetWindowRect(splash, &r) || !GetMonitorInfoW(monitorHandle(monitor()), &mi))
            return;
        const RECT& m = mi.rcMonitor;
        int x = m.left + (m.right - m.left - (r.right - r.left)) / 2;
        int y = m.top + (m.bottom - m.top - (r.bottom - r.top)) / 2;
        SetWindowPos(splash, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

} // namespace game
