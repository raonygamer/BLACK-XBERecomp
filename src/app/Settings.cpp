// the settings file beside the exe
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <sstream>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "core/log.h"

namespace app
{

    namespace
    {

        std::filesystem::path file()
        {
            return ExeDir() / kGame.settings;
        }

    } // namespace

    Settings& Get()
    {
        static Settings s_S;
        return s_S;
    }

    void Load()
    {
        Settings& s = Get();
        toml::table t;
        try
        {
            t = toml::parse_file(file().string());
        }
        catch (...)
        {
            return;
        }
        s.join_ip = t["join_ip"].value_or(s.join_ip);
        for (const Option& o : kGame.options)
        {
            if (o.flag)
                *o.flag = t[o.key].value_or(*o.flag);
            else
                *o.value = t[o.key].value_or(*o.value);
        }
        if (kGame.load)
            kGame.load(&t);
    }

    namespace
    {

        toml::table table()
        {
            const Settings& s = Get();
            toml::table t{ { "join_ip", s.join_ip } };
            for (const Option& o : kGame.options)
            {
                if (o.flag)
                    t.insert(o.key, *o.flag);
                else
                    t.insert(o.key, int64_t(*o.value));
            }
            if (kGame.save)
                kGame.save(&t);
            return t;
        }

    } // namespace

    void Save()
    {
        std::ofstream f(file());
        f << table() << "\n";
    }

    void LogSettings()
    {
        std::ostringstream text;
        text << table();
        std::istringstream lines(text.str());
        LOGR("Settings:");
        for (std::string line; std::getline(lines, line);)
            if (!line.empty())
                LOGR("  %s", line.c_str());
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
