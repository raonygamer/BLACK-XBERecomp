#include <blackout/ModAPI.hpp>
#include <chrono>
#include <example/SessionClock.hpp>

namespace
{
    std::chrono::steady_clock::time_point s_Start;

    std::uint64_t seconds()
    {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - s_Start).count();
    }
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*)
{
    if (!blackout::compatible(api))
        return false;
    s_Start = std::chrono::steady_clock::now();
    static constexpr example::SessionClock s_Service{ seconds };
    return api->publishService(example::SessionClockService, &s_Service);
}
