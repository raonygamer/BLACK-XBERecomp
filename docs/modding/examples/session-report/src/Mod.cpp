#include <blackout/ModAPI.hpp>
#include <blackout/ServiceRef.hpp>
#include <cstdio>
#include <example/SessionClock.hpp>

namespace
{
    const blackout::ModAPI* s_API{};
    // held while the mod is loaded, so the provider stays resident
    blackout::ServiceRef<example::SessionClock> s_Clock;
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*)
{
    if (!blackout::compatible(api))
        return false;
    s_API = api;
    s_Clock = { *api, example::SessionClockService };
    return static_cast<bool>(s_Clock);
}

BLACKOUT_EXPORT void BlackoutEvent(const blackout::EventInfo* event)
{
    if (event->Type != blackout::Event::LevelLeft || !s_Clock)
        return;
    char message[64];
    std::snprintf(message, sizeof(message), "played %llu seconds this session", static_cast<unsigned long long>(s_Clock->seconds()));
    s_API->log(message);
}

BLACKOUT_EXPORT void BlackoutUnload()
{
    s_Clock.reset();
}
