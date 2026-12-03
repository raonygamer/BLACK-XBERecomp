# Packaging and installing

## The package

Building a mod writes `<id>@<version>.bmod`, a ZIP holding `mod.json`, `mod.dll` and the declared files. A `.bpack` holds several `.bmod` files.

## Installing

Install a package in its own folder under `mods/` beside `BLACK.exe`. Each folder contains `mod.json`, a Windows x64 `mod.dll`, and any assets the mod opens relative to the directory passed to its entry point. Enable packages in the native MODS menu. Choices persist by UUID. Enabling a mod also enables its required dependencies recursively. Optional dependencies keep their own selection. Disable dependents before disabling their provider. A live service lease held by another mod also keeps its provider in use.

Distributions can include modules under `mods/bundled/` beside the executable. To update a bundled module, place its newer package under `mods/` or import its `.bmod` and restart. The loader compares semantic versions for matching UUIDs and IDs, uses one package directory for both code and assets, and keeps the saved enable choice. The bundled copy wins a version tie. Removing the user copy restores the bundled version at the next launch. Required dependency ranges still apply to the selected versions. Equal versions are skipped. Importing a different version opens a native review, with one confirmation for the whole pack. The review shows upgrades, downgrades and enabled dependents that would be disabled at restart. An incompatible change to an always-active mod is refused. An approved downgrade selects that version at the next launch, including when a newer bundled copy is present. Subsequent updates install alongside the previous user version so an in-use DLL can finish its session.

## Releasing an update

1. Raise `version` in `mod.json`.
2. Keep the `uuid` and the setting keys.
3. Raise the dependency range when you start using something newer.
4. Build and publish the new `.bmod`.

The optional boolean `default_enabled` controls the initial selection. A saved user choice takes precedence. Set `requires_restart` to defer enable and disable changes until the next process launch. The menu reports pending restarts. Both fields default to false.

Set `"always_active": true` to keep a mod enabled in every game context. This overrides saved disable choices and enables its required dependency chain. The loader rejects disable requests from the menu and API. The flag defaults to false. The bundled Runtime sets it. A newer override inherits this requirement from the bundled version. Missing dependencies or initialization errors still appear in the Mods menu.

## Without CMake

From an x64 Visual Studio developer prompt:

```bat
cl /nologo /std:c++latest /EHsc /MD /LD /I"C:\Games\Black\mod-sdk\include" Mod.cpp /link /OUT:mod.dll
```

Copy `mod.dll` and `mod.json` into `mods/<id>/`.

---

[Contents](README.md) · Previous: [Hooks, probes and callbacks](hooks.md) · Next: [Troubleshooting](troubleshooting.md)
