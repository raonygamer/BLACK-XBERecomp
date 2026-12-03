# Getting started

This page takes you from nothing to a mod running in the game.

## What you need

- Blackout installed, with the `mod-sdk` folder beside `BLACK.exe`
- Python 3 and CMake 3.25 or newer
- A C++23 compiler. On Windows, Visual Studio with the C++ workload. On Linux, LLVM, Ninja or Make, and an [xwin](https://github.com/Jake-Shadle/xwin) SDK with `XWIN_ROOT` set to it

## Create the project

From the `mod-sdk` folder:

```sh
python tools/new_mod.py my-mod --name "My Mod" --author "Your name" --out ../my-mod
```

The ID takes lowercase letters, digits and single hyphens. The tool gives the mod its own UUID and records where the SDK is.

```text
my-mod/
  CMakeLists.txt     what to build and package
  mod.json           identity, version and dependencies
  src/Mod.cpp        the whole program
  .claude/skills/    guidance for Claude Code
  .agents/skills/    the same guidance for Codex
```

## Build

On Windows, from a Visual Studio developer prompt in the folder above the project:

```sh
cmake -S my-mod -B my-mod/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build my-mod/build
```

On Linux add the SDK's toolchain file to the first command:

```sh
-DCMAKE_TOOLCHAIN_FILE=/path/to/mod-sdk/cmake/toolchains/xwin.cmake
```

The result is `my-mod/build/my-mod@1.0.0.bmod`.

## Install and try it

1. Start the game and open **Options → Mods → Import**.
2. Choose the `.bmod` file.
3. Open **Options → MOD SETTINGS**. The new mod has its own page with a switch and a slider.
4. Start a level, then look in `logs/black.log` for `Hello from my-mod`.

While developing, you can copy `my-mod/build/mods/my-mod/` straight into the game's `mods/` folder instead of importing. Close the game before replacing a DLL.

## Read the program

```cpp
#include <blackout/ModAPI.hpp>
#include <blackout/ModSettings.hpp>

namespace
{
    // the rows of this mod's page under Options > MOD SETTINGS, saved between sessions
    constexpr blackout::ModSetting s_Settings[]{
        blackout::ModSetting::toggle("greeting", "GREETING", true),
        blackout::ModSetting::range("strength", "STRENGTH", 100, 50, 150, 10, "%"),
    };
    using Settings = blackout::ModSettingsPage<s_Settings>;

    const blackout::ModAPI* s_API{};
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*)
{
    if (!blackout::compatible(api))
        return false;
    s_API = api;
    return Settings::publish(*api, "MY MOD");
}

BLACKOUT_EXPORT void BlackoutEvent(const blackout::EventInfo* event)
{
    if (event->Type == blackout::Event::LevelEntered && Settings::enabled(0))
        s_API->log("Hello from my-mod");
}
```

- `BlackoutLoad` runs once. Return `false` to report that the mod could not start.
- `blackout::compatible(api)` checks that the host speaks this SDK's API. Make it the first line.
- `api` stays valid until the mod unloads, so it can be kept.
- `BlackoutEvent` is optional and reports frames, levels and other changes.

## Where to go next

Open the [example mods](examples/README.md), each small enough to read in a minute.

---

[Contents](README.md) · Next: [Project layout and manifest](project-and-manifest.md)
