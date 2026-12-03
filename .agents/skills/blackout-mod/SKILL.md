---
name: blackout-mod
description: Create, change, build or debug a native C++ mod for Blackout, or update the modding guide and examples. Use for anything touching mod.json, BlackoutLoad, the blackout SDK headers, mod settings pages, HUD layers, hooks, probes or .bmod packages.
---

# Blackout mods in this checkout

Read and follow [the mod skill](../../../packages/blackout-runtime/templates/skill/SKILL.md). Here the SDK folder is `packages/blackout-runtime`, the guide is [docs/modding](../../../docs/modding/README.md) and the examples are in `docs/modding/examples`.

When an SDK header or the loader changes, update the guide, the examples and the skill in the same change, and build the examples:

```sh
cmake -S docs/modding/examples -B out/build/examples -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/xwin.cmake"
cmake --build out/build/examples
```
