#include <atomic>
#include <blackout/HUDLayer.hpp>
#include <blackout/InputCapture.hpp>
#include <blackout/ModAPI.hpp>
#include <blackout/ModSettings.hpp>
#include <chrono>
#include <cstdio>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace
{
    using Clock = std::chrono::steady_clock;

    constexpr blackout::ModSetting s_Settings[]{
        blackout::ModSetting::toggle("visible", "SHOW TIMER", true),
        blackout::ModSetting::range("height", "TIMER HEIGHT", 40, 20, 440, 20),
    };
    using Settings = blackout::ModSettingsPage<s_Settings>;

    enum Row : std::size_t
    {
        Visible,
        Height
    };

    // events, drawing and keys arrive on different threads
    std::atomic<Clock::rep> s_Start{ 0 };
    std::atomic<bool> s_Playing{ false };
    std::atomic<bool> s_Hidden{ false };

    bool visible()
    {
        return s_Playing && !s_Hidden && Settings::enabled(Visible);
    }

    // HUD coordinates are in a frame 480 units high and canvas.Width units wide
    void draw(const blackout::HUDCanvas& canvas)
    {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - Clock::time_point(Clock::duration(s_Start.load())));
        char label[32];
        std::snprintf(label, sizeof(label), "%02lld:%02lld", static_cast<long long>(elapsed.count() / 60), static_cast<long long>(elapsed.count() % 60));
        constexpr float size = 18;
        const float width = canvas.measure(label, size);
        const float x = (canvas.Width - width) / 2;
        const float y = static_cast<float>(Settings::value(Height));
        canvas.rectangle(x - 8, y - 4, width + 16, size + 8, 0.0f, 0.5f);
        canvas.text(label, x, y, size, 1.0f, 1.0f);
    }

    // true consumes the key, so the game does not see it
    bool key(int virtualKey, bool repeated)
    {
        if (virtualKey != VK_F8)
            return false;
        if (!repeated)
            s_Hidden = !s_Hidden;
        return true;
    }
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*)
{
    if (!blackout::compatible(api))
        return false;
    static constexpr blackout::HUDLayer s_Layer{ visible, draw };
    static constexpr blackout::InputCapture s_Capture{ key, nullptr, nullptr, nullptr };
    return Settings::publish(*api, "LEVEL TIMER") &&
           api->publishService("hud.layer.level-timer", &s_Layer) &&
           api->publishService("input.capture.level-timer", &s_Capture);
}

BLACKOUT_EXPORT void BlackoutEvent(const blackout::EventInfo* event)
{
    if (event->Type == blackout::Event::LevelEntered)
        s_Start = Clock::now().time_since_epoch().count();
    if (event->Type == blackout::Event::Frame)
        s_Playing = event->Gameplay;
}
