#pragma once
#include <cstdint>

namespace example
{
    // The interface other mods compile against. Keep a published layout as it is: a change takes a new service version.
    struct SessionClock
    {
        std::uint64_t (*Seconds)();

        std::uint64_t seconds() const
        {
            return Seconds();
        }
    };

    inline constexpr char SessionClockService[] = "session-clock.time.1";
}
