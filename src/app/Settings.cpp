#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>

#include "app/Presentation.hpp"
#include "app/WindowOutput.hpp"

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
        const auto output = WindowOutput::dimensions();
        return output.height && std::uint64_t(output.width) * 2 >= std::uint64_t(output.height) * 3;
    }

    float RenderScale(uint32_t guest_height)
    {
        float h = WindowOutput::dimensions().height * renderFraction();
        return guest_height ? std::max(h / guest_height, 0.1f) : 1.0f;
    }

} // namespace app
