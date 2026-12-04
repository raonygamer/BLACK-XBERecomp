# Project layout and manifest

A mod is a folder holding `mod.json`, a Windows x64 `mod.dll` and any files the mod ships.

## Build file

```cmake
cmake_minimum_required(VERSION 3.25)
project(my-mod LANGUAGES CXX)

set(BLACKOUT_SDK "/path/to/mod-sdk" CACHE PATH "The mod-sdk folder beside BLACK.exe, or a Blackout Runtime checkout")
include("${BLACKOUT_SDK}/cmake/BlackoutSDK.cmake")

blackout_add_package(my-mod
    src/Mod.cpp
    src/timer/Timer.cpp
    ASSETS translations/menu.json
    FILES LICENSE)
```

| Argument | Meaning |
| --- | --- |
| first names | C++ sources |
| `ASSETS` | files under `assets/`, installed at the same relative path |
| `FILES` | files beside `mod.json`, such as a license |
| `RUNTIME_FILES` | full paths of libraries to place beside `mod.dll` |

The module is the CMake target `my-mod-module`, so `target_include_directories(my-mod-module PRIVATE …)` and `target_link_libraries` work as usual.

## Manifest

```json
{
  "schema_version": 1,
  "api_version": 2,
  "id": "mission-tools",
  "uuid": "06f806a5-bd7e-48d7-81ff-777ff93ea87b",
  "name": "Mission Tools",
  "version": "1.0.0",
  "author": "Your name",
  "description": "Adds mission scripting callbacks.",
  "activation": "gameplay",
  "always_active": false,
  "default_enabled": false,
  "requires_restart": false,
  "dependencies": [
    {"id": "blackout-runtime", "version": "^2.19.0"}
  ]
}
```

| Field | Meaning |
| --- | --- |
| `schema_version`, `api_version` | `1` and `2` |
| `id`, `uuid` | the readable name and the permanent identity |
| `name`, `author`, `description` | shown on the Mods page |
| `version` | semantic version |
| `activation` | `always` (default), `frontend` or `gameplay` |
| `default_enabled` | initial choice, `false` by default. A saved player choice wins |
| `always_active` | keeps the mod and its required dependencies enabled |
| `requires_restart` | applies enable and disable at the next start. Use it when the mod changes state it cannot undo |
| `dependencies` | list of `{"id", "version", "optional"}` |

Keep the UUID stable across releases. Choose a unique named ID of up to 64 lowercase ASCII letters, digits and single internal hyphens, beginning with a letter. Either identifier resolves to the same package. A dependency can specify its provider using `id` or `uuid`. Older manifests that put their UUID in `id` remain supported. Ambiguous IDs and duplicate UUIDs block activation. A missing or incompatible required dependency blocks the consumer. Compatible optional dependencies load first when their ordering permits it.

Ranges accept exact versions, comparators, caret, tilde, wildcard, space-separated intersections and alternatives joined by `||`. Activation accepts `always` (default), `frontend` or `gameplay`.

## Source layout

Small mods can live in `src/Mod.cpp`. As one grows, give each responsibility a class in a feature folder, such as `src/timer/Timer.hpp` and `Timer.cpp`, and keep `Mod.cpp` to the exported functions. The official mods follow [these C++ conventions](https://github.com/raonygamer/blackout-legacy/blob/main/CONVENTIONS.md).

---

[Contents](README.md) · Previous: [Getting started](getting-started.md) · Next: [Lifecycle and events](lifecycle.md)
