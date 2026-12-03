# Making Blackout mods

Blackout mods are native C++23 libraries that run inside the game. The SDK gives them saved option pages, HUD drawing, input, translations, movie and texture replacement, services shared between mods, and access to the running Xbox code.

**New here?** Follow [Getting started](getting-started.md). It ends with your mod in the game.

## Guide

| Page | Covers |
| --- | --- |
| [Getting started](getting-started.md) | create, build and install a first mod |
| [Project layout and manifest](project-and-manifest.md) | build file, manifest fields and versions |
| [Lifecycle and events](lifecycle.md) | exports, events, threads and cleanup |
| [Settings and mod data](settings-and-data.md) | option pages and files your mod writes |
| [Translations, movies and fonts](translations-and-assets.md) | translated text, replacement movies and fonts |
| [HUD and input](hud-and-input.md) | drawing on screen and reacting to keys |
| [Textures](textures.md) | replacing textures, dumping them and making them in code |
| [Services](services.md) | using Runtime and sharing features between mods |
| [Working with game memory](game-memory.md) | guest pointers, allocation, functions and structures |
| [Hooks, probes and callbacks](hooks.md) | changing how the running game behaves |
| [Packaging and installing](packaging.md) | what ships, how players install it, updates |
| [Troubleshooting](troubleshooting.md) | what to check when something fails |
| [Writing a Runtime provider](runtime-providers.md) | the host boundary, for Runtime replacements |

## Examples

[Eight small mods](examples/README.md), from a settings page to a pair that shares a service.

## Working with an AI assistant

Projects made by `new_mod.py` carry a `blackout-mod` skill for Claude Code and Codex. Open the project folder in either and ask for the feature you want.

## Reference

- SDK headers: `mod-sdk/include/blackout/`
- [Localization](https://github.com/raonygamer/blackout-runtime/blob/main/docs/localization.md) and [fonts](https://github.com/raonygamer/blackout-runtime/blob/main/docs/fonts.md)
- [Official mods](https://github.com/raonygamer/blackout-mods), larger working programs
