# Blackout native mods

Install a package in its own folder under `mods/` beside `BLACK.exe`. Each folder contains `mod.json`, a Windows x64 `mod.dll`, and any assets the mod opens relative to the directory passed to its entry point. Enable packages in the native MODS menu. Choices persist by UUID. Enabling a mod also enables its required dependencies recursively. Optional dependencies keep their own selection. Disable dependents before disabling their provider. A live service lease held by another mod also keeps its provider in use.

Distributions can include modules under `mods/bundled/` beside the executable. To update a bundled module, place its newer package under `mods/` or import its `.bmod` and restart. The loader compares semantic versions for matching UUIDs and IDs, uses one package directory for both code and assets, and keeps the saved enable choice. The bundled copy wins a version tie. Removing the user copy restores the bundled version at the next launch. Required dependency ranges still apply to the selected versions. Equal versions are skipped. Importing a different version opens a native review, with one confirmation for the whole pack. The review shows upgrades, downgrades and enabled dependents that would be disabled at restart. An incompatible change to an always-active mod is refused. An approved downgrade selects that version at the next launch, including when a newer bundled copy is present. Subsequent updates install alongside the previous user version so an in-use DLL can finish its session.

Startup recognizes the boolean manifest field `is_runtime`. The host looks only at direct children of `mods/` and `mods/bundled/` and negotiates the selected DLL’s `BlackoutQueryRuntime` export using `<blackout/Runtime.hpp>`. The runtime registers its own package, loads the dependencies needed by its UI, and then initializes the remaining bundled and user modules in dependency order. Ordinary modules omit `is_runtime`.


The default base release bundles Blackout Runtime, Core, UI, Interface, Symbols, Audio, Display and I18N. To customize the bundle, configure CMake with a list such as `"-DBLACKOUT_BUNDLED_MODS=blackout-runtime;blackout-interface"`. Packaging includes their required dependencies. Configure with `-DBLACKOUT_BUNDLED_MODS=` to provide the runtime separately. The game needs one compatible runtime to start.

Use the directional buttons to browse the fullscreen MODS page. The highlighted mod’s information appears on the right. Confirm selects its actions in place. The top face button (Y on Xbox, Triangle on PlayStation, X on Nintendo) or T on a keyboard toggles it from the list.

The optional boolean `default_enabled` controls the initial selection. A saved user choice takes precedence. Set `requires_restart` to defer enable and disable changes until the next process launch. The menu reports pending restarts. Both fields default to false.

Set `"always_active": true` to keep a mod enabled in every game context. This overrides saved disable choices and enables its required dependency chain. The loader rejects disable requests from the menu and API. The flag defaults to false. Bundled Core, UI, Interface, Symbols, Audio, Display and I18N and their standalone packages set it. A newer override inherits this requirement from the bundled version. Missing dependencies or initialization errors still appear in the Mods menu.

Building a package target writes `<mod-id>@<version>.bmod` in the CMake build directory. Declare extra runtime files with `ASSETS` in `blackout_add_package`, using paths relative to the package’s `assets/` directory. Each archive contains `mod.json` and `mod.dll` at its root alongside the declared files. Blackout Mods bundles the package archives into `blackout-mods@<version>.bpack`.

## Package identity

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
    api->log("Mission Tools loaded");
    return true;
}
```

Enumerate `Symbols` or call `findSymbol`. Guest addresses and `sub_XXXXXXXX` names belong to a specific game executable. Check `ImageSHA1` for address-specific changes. `registerHook` returns an ownership handle and the original guest function trampoline. `patchGuest` optionally checks expected guest data before writing. Call `unregister` with the handle to remove either registration. Make registration changes from lifecycle callbacks. A function hook intercepts translated code. A guest memory patch edits data.

On hosts providing `game.image.1`, `ModAPI::ImageSHA1` identifies the executable passed to the guest loader. The service in `<blackout/GameImage.hpp>` also exposes the player's original executable hash (`SourceSHA1`), the loaded hash (`GuestSHA1`) and the host's build target (`TargetSHA1`). The US-targeted host converts the supported European executable to the US layout before boot. Use `GuestSHA1` for function addresses and `SourceSHA1` when identifying the disc revision. Older hosts exposed the build target through `ModAPI::ImageSHA1`.

Use `publishService` to expose an interface and `acquireService` to obtain a lease on it. Release each lease with `releaseService` when finished. `loadedVersion` accepts a UUID or a named ID.

Events cover enable, before-disable, frame, gameplay and level transitions, focus transitions, changes to other mods, and shutdown. Stop work and release references during teardown. The host withdraws hooks and services and waits for outstanding calls and leases before final unload. Clients must respect the threading and lifetime rules of the service they acquire.

## Input capture

Publish a `blackout::InputCapture` from `<blackout/InputCapture.hpp>` under `input.capture.<mod-id>` to handle an overlay or alternate control mode. The host offers key presses and relative mouse movement to active providers in service-name order until one consumes the event. Keyboard rebinding has priority. Use the repeat flag to distinguish a new key press from a held key.

`BlocksGame` suppresses player input while the tool is active. `ShowsCursor` requests the window cursor. These queries can run on different threads from the event handlers, so synchronize shared state and keep the callbacks short. Individual callbacks may be null.

## Guest pointers and heap storage

Include `<blackout/GAllocator.hpp>` and call `blackout::BindGuestMemory(*api)` once in `BlackoutLoad`, before publishing services. It returns false on hosts that do not expose the guest memory extension. Existing API v2 mods retain the same table prefix.

`GPointer<T>` occupies four bytes, including in guest structure definitions. Use nested `GPointer` fields for guest pointer-to-pointer layouts. `address()` returns the Xbox address and `resolve()` returns the corresponding native pointer. Null resolves to null. Dereference, arrow, indexing, comparisons, increment, decrement and element-wise arithmetic work like pointers within a live allocation. Resolution does not check whether the guest has mapped or freed the address.

```cpp
// After binding the API and initializing the game heap.
auto words = blackout::GAllocator::allocate<std::uint32_t>(4);
if (words) {
    words[2] = 42;
    blackout::GAllocator::free(words);
}
```

`allocate(bytes)` returns a `GPointer<void>`. The typed overload takes an element count and returns raw storage with the guest CRT's alignment. The caller manages object construction and destruction if needed. Once the guest CRT initializes its process heap, guest threads execute heap operations directly. Native mod threads submit them to a guest-context worker and wait for completion. Allocation returns null on failure and freeing null succeeds. Only free or resize the base address of a live block from the same guest CRT.

Use `GAllocator::reallocate(p, count)` to resize a typed allocation by element count, or pass a `GPointer<void>` to resize in bytes. A successful resize can move the block. Keep your original pointer until a nonzero-size resize succeeds. Passing a null pointer delegates to guest malloc. Resizing an existing block to zero delegates to guest free.

## Guest function pointers and layouts

Include `<blackout/GFunction.hpp>` for a four-byte callable guest address. For example, `GFunction<std::uint32_t(GPointer<const char>)>` represents a routine taking a guest string pointer. Invoke it on a guest thread. The bridge supports ordinary x86 stack arguments, integer and pointer results in EAX or EDX:EAX, and floating-point results in x87 ST(0). Use fixed-width integers for guest types. For a register-argument routine, use `function.withRegisters({{blackout::GuestRegister::ECX, object.address()}}, arg)` to set ECX and pass `arg` on the guest stack. The bridge restores the caller’s register state on return. Functions passing structures by value still require an ABI-specific adapter. An unavailable guest context or unresolved address raises `std::runtime_error`.

Include `<blackout/Padding.hpp>` for unknown bytes in a named game layout. `Padding<N>::recast<T>(offset)` returns a pointer when the entire field fits and the address satisfies its alignment. Only dereference it for a live object of the requested type. Use `read<T>(offset)` and `write<T>(offset, value)` for unaligned fields. Both check bounds and throw `std::out_of_range` on overflow.

## Registering function aliases

During `BlackoutLoad` or a lifecycle callback, a mod can publish a case-sensitive name for a known guest function. For example, on the US executable:

```cpp
auto handle = api->registerSymbol("loadGameMovie", "__imp__sub_000D3620", "sub_000D3620");
if (!handle) return false;
auto movie = api->findSymbol("loadGameMovie"); // movie->GuestAddress == 0x000D3620
```

The member function checks whether the host provides alias registration and returns zero when unavailable. All mods can look up active aliases through `findSymbol`. The `Symbols` array enumerates the built-in table. Registration returns zero for an occupied name or an unknown or non-function target. The original name remains available. Pass the handle to `api->unregister(handle)` for early removal. Blackout also removes the mod’s registrations on retirement, including failed initialization.

`registerSymbol(simpleName, mangledName, target)` accepts a guest address or an existing function name as the target. Both spellings become visible together under one handle. A collision on either spelling rejects the registration. Omit the mangled argument for a single name. Blackout uses the exact supplied spelling, including C++ decoration. The Blackout Symbols package supplies the movie example above. Declare a dependency on `blackout-symbols` to use its names during initialization.

Include `<blackout/GPointer.hpp>` to use `symbol->toPointer<T>()` for a guest address, or `<blackout/GFunction.hpp>` to use `symbol->toFunction<Signature>()`. Data symbols yield an empty function pointer. The caller supplies the verified signature and calling convention.
