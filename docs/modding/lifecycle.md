# Lifecycle and events

## Exported functions

| Export | Required | When |
| --- | --- | --- |
| `bool BlackoutLoad(const blackout::ModAPI* api, const char* directory)` | yes | once, when the mod starts. `directory` is the mod's folder in UTF-8 |
| `void BlackoutEvent(const blackout::EventInfo* event)` | no | for each event below |
| `void BlackoutUnload()` | no | before the DLL is released |

## Events

| Event | Meaning |
| --- | --- |
| `Enabled` | this mod finished loading |
| `BeforeDisable` | this mod is about to be disabled |
| `Frame` | once per game frame |
| `GameplayEntered`, `GameplayLeft` | a mission started or ended |
| `LevelEntered`, `LevelLeft` | the level changed |
| `FocusGained`, `FocusLost` | the window changed focus |
| `ModEnabled`, `ModDisabled` | another mod changed. `ModID` names it |
| `Shutdown` | the game is closing |

`EventInfo` also carries `Gameplay`, `Focused` and `Level` for the current moment.

```cpp
BLACKOUT_EXPORT void BlackoutEvent(const blackout::EventInfo* event)
{
    if (event->Type == blackout::Event::Frame && event->Gameplay)
        update(event->Level);
}
```

## Threads

Events arrive on the game's thread. Drawing, window input and menu callbacks can arrive on others. Share state through `std::atomic` or a mutex and keep callbacks short. Long work, such as decoding or reading large files, belongs on a thread of your own that you stop and join in `BlackoutUnload`.

## Cleaning up

Events cover enable, before-disable, frame, gameplay and level transitions, focus transitions, changes to other mods, and shutdown. Stop work and release references during teardown. The runtime withdraws hooks, guest callbacks and published services. Outstanding calls and service leases keep the DLL resident until final unload. Clients must respect the threading and lifetime rules of the service they acquire.

Hooks, probes, callbacks, aliases and published services are withdrawn for you. Release your own threads, files and service leases:

```cpp
blackout::ServiceRef<blackout::NativeOptions> s_Options; // acquired in BlackoutLoad

BLACKOUT_EXPORT void BlackoutUnload()
{
    s_Options.reset();
}
```

## The host API

| Member | Use |
| --- | --- |
| `api->log(text)` | write a line to `logs/black.log` |
| `api->ID`, `api->Directory` | this mod's name and folder |
| `api->loadedVersion(id)` | the version of a loaded mod, or null |
| `api->publishService`, `acquireService`, `releaseService` | [services](services.md) |
| `api->findSymbol`, `registerHook`, `patchGuest`, `unregister` | [hooks](hooks.md) |
| `api->readGuest`, `invokeGuest` | [game memory](game-memory.md) |
| `api->requestEnabled(bool)` | enable or disable this mod |

---

[Contents](README.md) · Previous: [Project layout and manifest](project-and-manifest.md) · Next: [Settings and mod data](settings-and-data.md)
