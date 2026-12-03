#include <blackout/LocalizationAssets.hpp>
#include <blackout/ModAPI.hpp>
#include <blackout/ModSettings.hpp>
#include <cstdio>

namespace
{
    constexpr const char* s_Voices[]{ "SOFT", "LOUD" };

    // Labels are localization keys from assets/translations/menu.json. Plain text works too.
    constexpr blackout::ModSetting s_Settings[]{
        blackout::ModSetting::toggle("greeting", "hello-settings/greeting", true),
        blackout::ModSetting::tab("sound", "hello-settings/sound"),
        blackout::ModSetting::range("volume", "hello-settings/volume", 80, 0, 100, 10, "%"),
        blackout::ModSetting::choice("voice", "hello-settings/voice", s_Voices),
    };
    using Settings = blackout::ModSettingsPage<s_Settings>;

    enum Row : std::size_t
    {
        Greeting,
        Sound,
        Volume,
        Voice
    };

    const blackout::ModAPI* s_API{};

    void report()
    {
        char message[96];
        std::snprintf(message, sizeof(message), "volume %d%%, voice %s", Settings::value(Volume), s_Voices[Settings::value(Voice)]);
        s_API->log(message);
    }

    // runs on the menu thread after a value changes
    void changed(std::size_t)
    {
        report();
    }
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*)
{
    if (!blackout::compatible(api))
        return false;
    s_API = api;
    return blackout::LocalizationAssets::publish(*api, "assets/translations/menu.json") &&
           Settings::publish(*api, "HELLO SETTINGS", changed);
}

BLACKOUT_EXPORT void BlackoutEvent(const blackout::EventInfo* event)
{
    if (event->Type == blackout::Event::LevelEntered && Settings::enabled(Greeting))
        report();
}
