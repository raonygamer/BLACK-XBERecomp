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

Needs CMake 3.25, Ninja and GCC 14 or newer.

## Running

```sh
out/build/linux-release/bin/Blackout <path to BLACK's default.xbe>
```

Use your own copy of the game. It runs until it reaches something not implemented yet, currently a kernel export bKRNL lacks, and reports where it stopped.

## License

GPLv3, see [LICENSE](LICENSE). bJIT and bKRNL are MIT licensed.

Read [AGENTS.md](AGENTS.md) and [CONVENTIONS.md](CONVENTIONS.md) before contributing.
