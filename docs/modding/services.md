# Services

A service is a table of function pointers published under a versioned name. Runtime offers its features this way, and mods can offer theirs.

## Using a service

```cpp
#include <blackout/GameImage.hpp>
#include <blackout/ServiceRef.hpp>

blackout::ServiceRef<blackout::GameImage> image(*api, blackout::GameImageService);
if (image)
    api->log(image->GuestSHA1);
```

A `ServiceRef` pins the provider while it exists. Use a local for one call, or a member or file variable for the mod's lifetime and call `reset()` in `BlackoutUnload`. Always test it before use.

## Offering a service

The public header, which other mods compile against:

```cpp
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
```

The provider publishes a table with static storage:

```cpp
static constexpr example::SessionClock s_Service{ seconds };
return api->publishService(example::SessionClockService, &s_Service);
```

A consumer names the provider in `dependencies`, so it loads first and cannot be disabled underneath it. The [session clock](examples/session-clock) and [session report](examples/session-report) examples are a complete pair.

Version rules: the number at the end of the name stands for the table's layout. Publish a new name when the layout changes, and keep the old one while mods use it.

## Runtime's services

Headers live in `mod-sdk/include/blackout/`. Each declares its service name beside its interface. `blackout::ServiceDirectory` lists the services published under a prefix.

---

[Contents](README.md) · Previous: [HUD and input](hud-and-input.md) · Next: [Working with game memory](game-memory.md)
