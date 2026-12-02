#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <mutex>

#include "app/app.h"

namespace app
{

    Settings& Get()
    {
        static Settings s_S;
        return s_S;
    }

    // Both SDK startup callbacks run before the runtime provider owns or applies settings.
    void Load()
    {
    }

    void LogSettings()
    {
    }

    Mode Desktop()
    {
        HMONITOR mon = MonitorFromWindow(static_cast<HWND>(Window()), MONITOR_DEFAULTTOPRIMARY);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &dm))
            return { dm.dmPelsWidth, dm.dmPelsHeight };
        return { uint32_t(GetSystemMetrics(SM_CXSCREEN)), uint32_t(GetSystemMetrics(SM_CYSCREEN)) };
    }

    Mode Output()
    {
        const Settings& s = Get();
        if (s.width && s.height)
            return { s.width, s.height };
        return Desktop();
    }

    bool Widescreen()
    {
        // asked per frame and per HUD quad: the desktop mode lookup only runs when the resolution setting changes
        static std::atomic<uint64_t> s_Key{ ~0ull };
        static std::atomic<bool> s_Wide{ true };
        const Settings& s = Get();
        uint64_t k = uint64_t(s.width) << 32 | s.height;
        if (s_Key.exchange(k) != k)
        {
            Mode m = Output();
            s_Wide = m.width * 2 >= m.height * 3; // 3:2 or wider
        }
        return s_Wide;
    }

    // Output for every frame: the desktop mode lookup reads the registry, so it runs again only when the resolution
    // setting or the window's monitor changes
    Mode cachedOutput()
    {
        struct Key
        {
            uint32_t Width;
            uint32_t Height;
            HMONITOR Monitor;
            bool operator==(const Key&) const = default;
        };

        static std::mutex s_Lock;
        static Key s_Key{};
        static Mode s_Mode{};
        const Settings& s = Get();
        Key now{ s.width, s.height, MonitorFromWindow(static_cast<HWND>(Window()), MONITOR_DEFAULTTOPRIMARY) };
        std::lock_guard<std::mutex> guard(s_Lock);
        if (!(now == s_Key) || !s_Mode.height)
        {
            s_Key = now;
            s_Mode = Output();
        }
        return s_Mode;
    }

    float RenderScale(uint32_t guest_height)
    {
        float h = cachedOutput().height * (Get().render_percent / 100.0f);
        return guest_height ? std::max(h / guest_height, 0.1f) : 1.0f;
    }

} // namespace app
