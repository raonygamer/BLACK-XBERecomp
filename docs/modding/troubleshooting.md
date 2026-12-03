# Troubleshooting

Start with `logs/black.log` beside `BLACK.exe`. Lines starting `Mods:` report loading, and everything passed to `api->log` appears there.

| Symptom | Cause and fix |
| --- | --- |
| The mod is not listed | `mod.json` could not be read, or the folder is not directly inside `mods/`. Check the log |
| Failed to initialize | `BlackoutLoad` returned `false` or threw. Log before each early return |
| "Requires …" | a dependency is missing, disabled or outside the version range |
| "Waiting for gameplay" or "frontend" | the manifest's `activation` is waiting for that context |
| Nothing happens after enabling | the mod has `requires_restart` |
| A settings page is missing | `publish` returned `false`, or the array has no rows |
| A key shows instead of its text | the localization asset is not listed in `ASSETS`, or the key does not start with your ID |
| Two mods fight over one address | only change an address you need, and say in your description which mods conflict |
| The game closes when the mod acts | an address or layout is wrong for this executable, or a callback uses the wrong stack cleanup |
| The old version still loads | the game keeps the highest version of a UUID. Raise the version |
| CMake cannot find the SDK | set `-DBLACKOUT_SDK=/path/to/mod-sdk` |

The Development mod adds a free camera, mission selection and tools that help when reproducing a problem.

---

[Contents](README.md) · Previous: [Packaging and installing](packaging.md) · Next: [Writing a Runtime provider](runtime-providers.md)
