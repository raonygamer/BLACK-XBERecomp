# Blackout

Blackout runs BLACK (2006, original Xbox) natively on PC by translating its code at run time with [bJIT](vendor/bJIT), on the Xbox kernel exports of [bKRNL](vendor/bKRNL).

This is the `bjit` branch, a fresh start: the goal for now is to get the game running at all. The previous static recompiler, with its Direct3D 12 renderer and the modding Runtime, is on the `xbev3` branch. This branch runs natively on Windows and Linux, and renders with Vulkan or OpenGL.

## Building

```sh
git submodule update --init --recursive
cmake --preset linux-release
cmake --build --preset linux-release
ctest --preset linux-release
```

Needs CMake 3.25, Ninja and GCC 14 or newer. SDL3 and the Khronos headers are submodules; on Linux, SDL3 needs the X11 or Wayland development headers to open a window. Vulkan needs a Vulkan 1.3 driver at run time, not the SDK.

## Running

```sh
out/build/linux-release/bin/blackout [path to BLACK's default.xbe]
```

Use your own copy of the game. Without a path, it runs the `default.xbe` beside the executable, with the disc's files around it. It opens a window, or renders offscreen where there is no display, and runs until it reaches something not implemented yet, and reports where it stopped. It plays the title's sound on the default audio device. `--storage <folder>` puts the console's hard disk elsewhere than the user data folder. `BLACKOUT_VULKAN_VALIDATION=1` turns on the Vulkan validation layer where it is installed.

## License

GPLv3, see [LICENSE](LICENSE). bJIT and bKRNL are MIT licensed, SDL3 is zlib licensed, and the Khronos headers are Apache-2.0 or MIT.

Read [AGENTS.md](AGENTS.md) and [CONVENTIONS.md](CONVENTIONS.md) before contributing.
