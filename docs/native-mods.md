# Blackout native mods

Install a package in its own folder under `mods/` beside `BLACK.exe`. Each folder contains `mod.json`, a Windows x64 `mod.dll`, and any assets the mod opens relative to the directory passed to its entry point. Enable packages in the native MODS menu. Choices persist by UUID. Enabling a mod also enables its required dependencies recursively. Optional dependencies keep their own selection. Disable dependents before disabling their provider. A live service lease held by another mod also keeps its provider in use.

Use the directional buttons to browse the fullscreen MODS page. The highlighted mod’s information appears on the right. Confirm selects its actions in place. The top face button (Y on Xbox, Triangle on PlayStation, X on Nintendo) or T on a keyboard toggles it from the list.

The optional boolean `defaultEnabled` controls the initial selection. A saved user choice takes precedence. Set `requiresRestart` to defer enable and disable changes until the next process launch. The menu reports pending restarts. Both fields default to false.

## Package identity

```json
{
  "schemaVersion": 1,
  "apiVersion": 2,
  "id": "mission-tools",
  "uuid": "06f806a5-bd7e-48d7-81ff-777ff93ea87b",
  "name": "Mission Tools",
  "version": "1.0.0",
  "author": "Your name",
  "description": "Adds mission scripting callbacks.",
  "activation": "gameplay",
  "defaultEnabled": false,
  "requiresRestart": false,
  "dependencies": [
    {"id": "blackout-core", "version": "^1.0.0"},
    {"id": "blackout-ui", "version": ">=1.0.0 <2.0.0", "optional": true}
  ]
}
```

Keep the UUID stable across releases. Choose a unique named ID of up to 64 lowercase ASCII letters, digits and single internal hyphens, beginning with a letter. Either identifier resolves to the same package. A dependency can specify its provider using `id` or `uuid`. Older manifests that put their UUID in `id` remain supported. Ambiguous IDs and duplicate UUIDs block activation. A missing or incompatible required dependency blocks the consumer. Compatible optional dependencies load first when their ordering permits it.

Ranges accept exact versions, comparators, caret, tilde, wildcard, space-separated intersections and alternatives joined by `||`. Activation accepts `always` (default), `frontend` or `gameplay`.

## Native interface

Compile with C++23 and include `<blackout/ModAPI.hpp>`. The packaged SDK also contains `<blackout/Context.hpp>` for guest register access. Export `BlackoutLoad`. Optional exports are `BlackoutEvent` and `BlackoutUnload`.

```cpp
#include <blackout/ModAPI.hpp>

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*) {
    if (!api || api->Version != blackout::APIVersion || api->Size < sizeof(*api)) return false;
    api->Log("Mission Tools loaded");
    return true;
}
```

Enumerate `Symbols` or call `FindSymbol`. Guest addresses and `sub_XXXXXXXX` names belong to a specific game executable. Check `ImageSHA1` for address-specific changes. `RegisterHook` returns an ownership handle and the original guest function trampoline. `PatchGuest` optionally checks expected guest data before writing. Call `Unregister` with the owning mod and handle to remove either registration. Make registration changes from lifecycle callbacks. A function hook intercepts translated code. A guest memory patch edits data.

Use `PublishService` to expose an interface and `AcquireService` to obtain a lease on it. Release each lease with `ReleaseService` when finished. `LoadedVersion` accepts a UUID or a named ID.

Events cover enable, before-disable, frame, gameplay and level transitions, focus transitions, changes to other mods, and shutdown. Stop work and release references during teardown. The host withdraws hooks and services and waits for outstanding calls and leases before final unload. Clients must respect the threading and lifetime rules of the service they acquire.
