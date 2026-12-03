# Example mods

Every example is a complete mod. They start disabled: enable the one you want on the Mods page.

| Example | Shows | Try it |
| --- | --- | --- |
| [hello-settings](hello-settings/src/Mod.cpp) | an options page with a switch, a tab holding a slider and a choice, and translated labels | open Options → MOD SETTINGS, change a value and read `logs/black.log` |
| [level-timer](level-timer/src/Mod.cpp) | HUD drawing, a key binding and settings across threads | start a level. F8 hides the timer |
| [movie-pack](movie-pack/src/Mod.cpp) | replacing movies without writing playback code | add MP4 files to `assets/videos/` and build again |
| [texture-swap](texture-swap/src/Mod.cpp) | texture packs, dumping and textures made in code | open Options → MOD SETTINGS → TEXTURE SWAP |
| [no-reload-blur](no-reload-blur/src/Mod.cpp) | checking the executable and changing game behaviour with a probe | reload a weapon. Disable the Graphics mod first, which uses the same address |
| [guest-callback](guest-callback/src/Mod.cpp) | hooks, guest memory and a callback from the game into the mod | read the log for `Guest example passed` |
| [session-clock](session-clock/src/Mod.cpp) | publishing a service with a public header | enable together with session-report |
| [session-report](session-report/src/Mod.cpp) | depending on another mod and using its service | finish or quit a level and read the log |

## Build them

From this folder:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

On Linux add `-DCMAKE_TOOLCHAIN_FILE=` followed by the full path of the SDK's `cmake/toolchains/xwin.cmake`. The packages appear in `build/`. Build one with `cmake --build build --target level-timer`.

To start your own mod from an example, create a project with `new_mod.py`, then copy the example's `src/` and `assets/` into it and match the `blackout_add_package` line.

---

[Contents](../README.md)
