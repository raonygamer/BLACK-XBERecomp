# Blackout native mods

## Your first mod

You need Python 3, CMake 3.25 or newer and a C++23 compiler. On Windows that is Visual Studio's C++ workload. On Linux it is LLVM with an [xwin](https://github.com/Jake-Shadle/xwin) SDK, `XWIN_ROOT` set to it.

From the `mod-sdk` folder beside `BLACK.exe`:

```sh
python tools/new_mod.py my-mod --name "My Mod" --author "Your name" --out ../my-mod
cmake -S ../my-mod -B ../my-mod/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build ../my-mod/build
```

On Linux add `-DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/xwin.cmake"` to the first `cmake` line. Import `my-mod/build/my-mod@1.0.0.bmod` from **Options → Mods → Import**. The new mod has its own page under Options with a switch and a slider, both saved between sessions, and writes a line to `logs/black.log` when a level starts. `src/Mod.cpp` is the whole program.

### Settings

`<blackout/ModSettings.hpp>` turns a list into a saved options page:

```cpp
constexpr const char* s_Colours[]{ "AMBER", "GREEN" };
constexpr blackout::ModSetting s_Settings[]{
    blackout::ModSetting::toggle("glow", "GLOW", true),
    blackout::ModSetting::range("strength", "STRENGTH", 100, 50, 150, 10, "%"),
    blackout::ModSetting::choice("colour", "COLOUR", s_Colours),
};
using Settings = blackout::ModSettingsPage<s_Settings>;

// in BlackoutLoad
Settings::publish(*api, "MY MOD");
// anywhere, from any thread
if (Settings::enabled(0))
    draw(Settings::value(1));
```

Keys are members of the mod's `preferences.json`. Labels are menu text or localization keys. Pass a function as the third argument of `publish` to hear about changes.

### Common tasks

| Task | Start with |
| --- | --- |
| Check the host in `BlackoutLoad` | `blackout::compatible(api)` |
| Use a Runtime or mod service | `blackout::ServiceRef<T>`, local for a call or a member for the mod's lifetime |
| Replace movies | Put MP4 files named after the retail movies in `assets/videos/` and return `blackout::MovieFolder::publish(*api, directory)` from `BlackoutLoad` |
| Translate menu text | `blackout::LocalizationAssets::publish(*api, "assets/translations/menu.json")` |
| Add assets to the package | `blackout_add_package(my-mod src/Mod.cpp ASSETS videos/intro.mp4)` |
| Change the running game | Hooks, probes and guest pointers, described below |

Install a package in its own folder under `mods/` beside `BLACK.exe`. Each folder contains `mod.json`, a Windows x64 `mod.dll`, and any assets the mod opens relative to the directory passed to its entry point. Enable packages in the native MODS menu. Choices persist by UUID. Enabling a mod also enables its required dependencies recursively. Optional dependencies keep their own selection. Disable dependents before disabling their provider. A live service lease held by another mod also keeps its provider in use.

Distributions can include modules under `mods/bundled/` beside the executable. To update a bundled module, place its newer package under `mods/` or import its `.bmod` and restart. The loader compares semantic versions for matching UUIDs and IDs, uses one package directory for both code and assets, and keeps the saved enable choice. The bundled copy wins a version tie. Removing the user copy restores the bundled version at the next launch. Required dependency ranges still apply to the selected versions. Equal versions are skipped. Importing a different version opens a native review, with one confirmation for the whole pack. The review shows upgrades, downgrades and enabled dependents that would be disabled at restart. An incompatible change to an always-active mod is refused. An approved downgrade selects that version at the next launch, including when a newer bundled copy is present. Subsequent updates install alongside the previous user version so an in-use DLL can finish its session.

Startup recognizes the boolean manifest field `is_runtime`. The host looks only at direct children of `mods/` and `mods/bundled/` and negotiates the selected DLL’s `BlackoutQueryRuntime` export using `<blackout/Runtime.hpp>`. A provider can supply the optional ABI 7 `AcceptsPackage` callback to validate its directory before startup. When validation fails, the host logs the reason and tries the next candidate. Providers built against the original ABI 7 table remain supported. The selected provider registers its own package and initializes its subsystems before ordinary dependent modules. Ordinary modules omit `is_runtime`.


The default release bundles Runtime 2.x at `mods/bundled/blackout-runtime/`. It publishes the original subsystem service identifiers directly from its DLL. Configure with `-DBLACKOUT_BUNDLED_MODS=` to supply the provider separately. A launch without a compatible provider shows a warning and allows the player to continue.

A runtime manifest can list former package UUIDs in `supersedes`. Runtime skips these legacy directories during discovery, including separately installed copies. New consumers declare their dependency on `blackout-runtime` and acquire only the services they use.

Use the directional buttons to browse the fullscreen MODS page. The highlighted mod’s information appears on the right. Confirm selects its actions in place. The top face button (Y on Xbox, Triangle on PlayStation, X on Nintendo) or T on a keyboard toggles it from the list.

The optional boolean `default_enabled` controls the initial selection. A saved user choice takes precedence. Set `requires_restart` to defer enable and disable changes until the next process launch. The menu reports pending restarts. Both fields default to false.

Set `"always_active": true` to keep a mod enabled in every game context. This overrides saved disable choices and enables its required dependency chain. The loader rejects disable requests from the menu and API. The flag defaults to false. The bundled Runtime sets it. A newer override inherits this requirement from the bundled version. Missing dependencies or initialization errors still appear in the Mods menu.

Building a package target writes `<mod-id>@<version>.bmod` in the CMake build directory. Declare extra runtime files with `ASSETS` in `blackout_add_package`, using paths relative to the package’s `assets/` directory. Each archive contains `mod.json` and `mod.dll` at its root alongside the declared files. Blackout Mods bundles the package archives into `blackout-mods@<version>.bpack`.

## Mod data and preferences

Acquire `blackout::ModDataService` from `<blackout/ModData.hpp>` and call `visit(*api, context, callback)` to obtain your module’s writable directory. Runtime creates `data/mods/<mod-id>/` under the game directory and uses the module UUID when a short ID is absent or ambiguous. Copy the UTF-8 path inside the callback if you need it later. Use this directory for generated assets and caches. Package immutable assets under the module’s `assets/` directory.

For settings, acquire `blackout::JSONPreferencesService` from `<blackout/JSONPreferences.hpp>`. The service stores `preferences.json` in the same directory. Pass your `ModAPI` to each call. Use `read` with a JSON Pointer to visit a value, or `merge` with a JSON Merge Patch object to update selected keys while preserving other fields. Runtime recognizes preference files from the previous UUID-based location.

For settings shared with existing consumers, the typed `Preferences`, `PreferenceStrings`, `PreferenceTables`, and `PreferenceStringTable` services stage changes in memory. Call `PreferenceFile::save()` to commit them together. Starting with bootstrap ABI 4, Runtime owns these services and stores their values in `data/mods/blackout-runtime/settings.json`. The first launch imports the previous `black.toml`, including nested tables. An existing JSON file takes precedence. Saving merges only changed keys and preserves settings belonging to absent mods. If Runtime cannot read the settings file, it logs the failure and keeps changes in memory for that session.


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
    {"id": "blackout-runtime", "version": "^2.0.0"}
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

Events cover enable, before-disable, frame, gameplay and level transitions, focus transitions, changes to other mods, and shutdown. Stop work and release references during teardown. The runtime withdraws hooks, guest callbacks and published services. Outstanding calls and service leases keep the DLL resident until final unload. Clients must respect the threading and lifetime rules of the service they acquire.

## Working across the Xbox and Windows address spaces

A native mod runs as x64 C++ code in the same process as BLACK. The translated game still sees a 32-bit Xbox machine. Its pointers are four bytes wide, each thread has a guest stack and registers, and its allocator keeps its own heap metadata. Sharing a process lets both sides access the same bytes. They still need to agree on what those bytes mean.

| SDK facility | Why it exists | When to use it |
| --- | --- | --- |
| `bindGuestMemory(*api)` | Each DLL needs the current guest memory base and call table to translate addresses. | Bind once during `BlackoutLoad`, before starting workers or publishing services. |
| `GPointer<T>` | A Windows pointer is eight bytes. Writing one into a four-byte Xbox pointer field would overwrite the next field. | Use it in guest records and callback arguments. `resolve()` gives native C++ temporary access to the same storage. Its lifetime follows the guest allocation. |
| `GAllocator` | The game can only follow addresses mapped in its address space. Its CRT also expects its own allocation metadata when it resizes or frees a block. | Allocate strings, records or arrays the game will access or own. For an existing live guest object, a borrowed `GPointer` is sufficient. Keep mod-only containers on the native heap. |
| `GFunction<R(Args...)>` | A guest code address identifies a translated routine. A native C++ call to that numeric address would use the wrong instruction stream and ABI. | Describe the verified stack signature, then invoke the routine from a guest thread. The bridge packs the arguments and reads the guest return registers. |
| `GuestRegisterArgument`, `GuestRegister` and `withRegisters` | Some game routines receive their object in ECX or an argument in another register. The same stack signature alone cannot express that. | Supply the verified register inputs separately. For a method taking one stack argument, use `method.withRegisters({{blackout::GuestRegister::ECX, object.address()}}, argument)`. |
| `GCallback<Signature>` and `registerGuestCallback` | The reverse direction needs a 32-bit address the guest indirect-call dispatcher recognizes and a way to retire the native target before its DLL unloads. | Register a named host function once. Put the returned four-byte `Function` in the guest record. Keep the ownership `Registration` on the host. |
| `GuestCallbackLayout`, `GuestStackCleanup` and `GuestReturn` | A callback entry must return with the correct guest stack depth and result registers, even after the mod unloads. | The typed helper derives the byte count and return type. Specify the cleanup convention verified at the guest call site. The raw `GuestCallbackBody` receives the stack arguments and a result buffer. |
| `GuestFunction` and `X86Context` | At a hook entry, the game has already arranged its arguments and return address. The hook receives that live machine state. | A hook can inspect registers through `<blackout/Context.hpp>` and forward the original context and memory base to its trampoline. That trampoline calls the displaced implementation. |
| `GuestCallResult` | Guest scalars can return in EAX, EDX:EAX, or x87 ST(0). Low-level bridges need a way to carry those results across the native ABI. | Use `GFunction` and the typed callback helper for ordinary calls. They handle the result conversion. |
| `Symbol` and `GameImage` | Addresses and inferred signatures depend on the executable revision. A readable alias does not encode a C++ signature. | Resolve a symbol, verify the layout or signature for the loaded guest image, then call `toFunction<Signature>()` or `toPointer<T>()`. Check `GuestSHA1` for addresses and `SourceSHA1` for disc provenance. |
| `Padding<N>` | A partially understood structure can still have a verified field at a known byte offset. | Model the gap once in the owning structure, then verify the next field with `static_assert(offsetof(...))`. Use its checked accessors while identifying fields. |
| `readGuest` and `patchGuest` | Sometimes the mod needs a checked snapshot or a reversible edit to state owned by the game. | Check the success of a read. For a conditional patch, supply the expected original bytes and keep its ownership handle. Direct writes to the mod's own allocated records need no patch registration. |
| `GuestProbe` | Observe or adjust registers at a translated entry, including one reached repeatedly in a retail loop. | Use the <code>guest.probes.1</code> service from <code>&lt;blackout/GuestProbe.hpp&gt;</code> and call <code>probes->install(api, entry, condition, alternate)</code>. Returning true continues the original block. Returning false selects the optional alternate translated entry. The callback returns before either block executes. Unregister the returned handle to detach it. |
| `ContiguousMemory` | Some kernel-facing buffer APIs require contiguous guest memory with a specific alignment. That is a different allocation contract from the CRT heap. | Acquire `guest.memory.contiguous.1` for such a buffer and release it through that service's `free`. Pair each allocation with its own allocator. |

### Reading an existing game object

The US guest image exports both `D3D_Device`, the game's static device object, and `D3D_pDevice`, the variable holding its four-byte address. Looking up the latter gives the **address of the pointer slot**. Reading that slot gives the **address of the device**. This example borrows the device and leaves ownership with the game.

```cpp
struct Device;

blackout::GPointer<Device> ReadCurrentDevice(const blackout::ModAPI& api)
{
    const auto* symbol = api.findSymbol("D3D_pDevice");
    if (!symbol || symbol->IsFunction)
        return {};
    auto slot = symbol->toPointer<blackout::GPointer<Device>>();
    blackout::GPointer<Device> device;
    if (!api.readGuest(slot.address(), &device, sizeof(device)))
        return {};
    return device;
}
```

A successful read can still return a null device during initialization. Access individual fields only after verifying the object's layout and lifetime. For repeated checked reads, Runtime’s Core service also exposes typed copies through `Core::readValue` and named reads through `Core::readSymbol`.

## A working callback mod

This example calls a small routine in the supported US guest layout. `sub_000C1000` takes a guest pointer to a record, reads a function address from byte 0 and its argument from byte 4, then calls that function. The routine removes the callback's stack argument after the call, so the callback uses caller cleanup. The example owns the entire record. Its third field is a counter the callback can change without touching any game-owned objects.

The call goes from the mod's `s_Dispatch(work)` through the hook, into the original game routine, and back to the native `increment` callback. The hook calls `s_Original(cpu, base)` to continue the intercepted call. Calling `s_Dispatch` again inside that hook would re-enter the hook.

Save the following as `Mod.cpp`.

```cpp
#include <blackout/GAllocator.hpp>
#include <blackout/GCallback.hpp>
#include <memory>
#include <string_view>

namespace
{
    struct Work;
    using WorkPointer = blackout::GPointer<Work>;
    using Notify = void(WorkPointer);

    struct Work
    {
        blackout::GFunction<Notify> NotifyOwner;
        WorkPointer Argument;
        std::uint32_t Count;
    };
    static_assert(offsetof(Work, Argument) == 4 && offsetof(Work, Count) == 8);

    const blackout::ModAPI* s_API{};
    blackout::GFunction<void(WorkPointer)> s_Dispatch;
    blackout::GCallback<Notify> s_Notify;
    blackout::Handle s_Hook{};
    blackout::GuestFunction s_Original{};
    thread_local unsigned s_Calls{};

    void increment(WorkPointer work)
    {
        ++work->Count;
    }

    void observe(X86Context* cpu, std::uint8_t* base)
    {
        ++s_Calls;
        s_Original(cpu, base);
    }
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*)
{
    if (!api || !blackout::bindGuestMemory(*api) || !api->ImageSHA1 ||
        std::string_view(api->ImageSHA1) != "c5bfed25449c8212d7a976f15246e87ead57713f")
        return false;
    s_API = api;
    const auto* symbol = api->findSymbol("sub_000C1000");
    if (!symbol || !(s_Dispatch = symbol->toFunction<void(WorkPointer)>()))
        return false;
    s_Notify = blackout::registerGuestCallback<&increment>(*api);
    if (!s_Notify)
        return false;
    s_Hook = api->registerHook(symbol->GuestAddress, observe, &s_Original);
    return s_Hook != 0;
}

BLACKOUT_EXPORT void BlackoutEvent(const blackout::EventInfo* event)
{
    if (event->Type != blackout::Event::Frame || !s_Hook)
        return;
    auto work = blackout::GAllocator::allocate<Work>();
    if (!work)
        return;
    std::construct_at(work.resolve(), Work{ s_Notify.Function, work, 41 });
    const auto callsBefore = s_Calls;
    try
    {
        s_Dispatch(work);
        s_API->log(work->Count == 42 && s_Calls == callsBefore + 1 ? "Guest example passed: hook ran, callback changed 41 to 42" : "Guest example failed: unexpected counter or hook count");
    }
    catch (const std::exception& error)
    {
        s_API->log(error.what());
    }
    std::destroy_at(work.resolve());
    blackout::GAllocator::free(work);
    s_API->unregister(s_Hook);
    s_API->unregister(s_Notify.Registration);
    s_Hook = 0;
}
```

Save this manifest beside the DLL as `mod.json`. The dependency makes the minimum runtime version explicit. Registration checks the runtime API and availability of the guest dispatcher.

```json
{
  "schema_version": 1,
  "api_version": 2,
  "id": "guest-example",
  "uuid": "273c8a25-2d25-4c19-bbea-46c74c8cbefd",
  "name": "Guest Callback Example",
  "version": "1.0.0",
  "author": "Example",
  "description": "Calls a guest dispatcher with a native callback.",
  "default_enabled": true,
  "dependencies": [{ "id": "blackout-runtime", "version": "^2.0.0" }]
}
```

From an x64 Visual Studio Developer Command Prompt, compile against the SDK beside `BLACK.exe`. Substitute the path to your installation.

```bat
cl /nologo /std:c++latest /EHsc /MD /LD /I"C:\Games\Black\mod-sdk\include" Mod.cpp /link /OUT:mod.dll
```

Copy `mod.dll` and `mod.json` into `mods/guest-example/` beside the executable and start the game. The MODS page shows **Guest Callback Example**. On the first guest frame with an initialized heap, `logs/black.log` should contain `Guest example passed: hook ran, callback changed 41 to 42`. The example frees its record and unregisters both handles after the call. A game API that queues a callback for later needs a longer-lived record. Cancel or detach that queued work before freeing its guest data.

### Callback signatures and lifetime

- Use a free function or static member function with an explicit signature, for example `registerGuestCallback<&MyClass::onReady>(*api)`. Pass instance state using a guest context argument when the game API provides one. Register from `BlackoutLoad` or a lifecycle event. A callback can execute once its module is enabled.
- The typed adapter supports fixed stack signatures with integer and enum values through 64 bits, `float`, `double`, `GPointer`, and `GFunction`. A native pointer or reference has no implicit guest representation. This adapter requires an explicitly verified stack ABI. Variadic, register-argument, and by-value aggregate callbacks need a separate ABI adapter.
- The default is `GuestStackCleanup::Caller` for cdecl. Pass `blackout::GuestStackCleanup::Callee` as the second argument for stdcall. A mismatch moves the caller's guest stack by the wrong number of bytes. The result type determines which registers receive the answer.
- Keep one registration for each live callback, and reuse its `Function` across calls. The registration object is a copyable pair of values. Use `api->unregister(callback.Registration)` in a lifecycle callback for early removal. Module retirement also revokes registrations, including after failed initialization. The runtime pins the DLL for calls already in flight. Keep state they might still access until `BlackoutUnload`, or synchronize its earlier release.
- A retired entry still performs the original stack cleanup. It returns zero for a scalar result and has no effect for a void result. An exception escaping a callback body receives the same neutral result. Handle and log errors in the callback when the guest API needs a different result.
- Runtime 1.2 allocates a distinct 32-bit guest address per registration. The runtime intercepts guest indirect calls to issued addresses and forwards ordinary calls to the original dispatcher. A retired address keeps its calling convention until process exit so escaped guest pointers return a neutral result. Register once per callback lifetime and check the result.

## Display output for runtime providers

Runtime owns monitor selection, pending changes and saved preferences. To apply a selection from a runtime provider, acquire `blackout::PresentationService` from `<blackout/Presentation.hpp>` and call `placeWindow` with the display device name, window mode and output dimensions. Zero width and height select the monitor’s desktop resolution. An empty or unavailable device name selects the primary monitor.

Placement runs on the window thread. A new request replaces any request still in the queue. To obtain the applied aspect ratio and scaled render height, use `blackout::RasterLayers::dimensions()`. The values track the window when the user moves it between monitors.

## Decoding video into a mod-owned buffer

Acquire `blackout::BufferedVideoDecoderService` from `<blackout/VideoDecoder.hpp>`. Keep the service lease alive until you have closed the stream and released its output storage. Call `openOnDevice` with the renderer’s D3D12 device, or use `Streams.open` for BGRA pixels. A successful open reads the stream metadata. The first `Frame` result confirms that hardware decoding produced a usable frame.

Zero-initialize a `VideoFrameTarget`. For CPU output, supply `Context` and a `Reserve` callback that returns a writable buffer of at least the requested size. For GPU output, supply the device and the addresses of your persistent `GPUStorage`, `DestroyStorage`, `RGBA`, `Ready`, and `FenceValue` variables. Start the storage handle at null. Providing both forms allows Runtime to deliver pixels when surface presentation is unavailable.

Call `nextInto` on a worker thread. On `Frame`, consume the returned BGRA pixels or wait on the supplied D3D12 fence before sampling the RGBA texture. Keep each destination out of reuse until its consumer has finished, including outstanding GPU reads. A `Skipped` result means the decoded timestamp predates your requested minimum. `End` marks EOF and `Error` reports failure. Only `Frame` publishes frame data. After the last use, call the returned `DestroyStorage` on each allocated GPU storage handle and close the stream through `Streams.close`.

## Input capture

Publish a `blackout::InputCapture` from `<blackout/InputCapture.hpp>` under `input.capture.<mod-id>` to handle an overlay or alternate control mode. Runtime offers key presses and relative mouse movement to active providers in service-name order until one consumes the event. Keyboard rebinding has priority. Use the repeat flag to distinguish a new key press from a held key.

Starting with bootstrap ABI 5, polling keyboard or controller hardware has no side effects on shortcut routing. A native binding screen can publish a `blackout::InputReservation` for its screen ID. Its callback runs on the menu thread and returns true from activation until the binding completes or is cancelled. Runtime exposes the active screen’s state through `InputReservationService` and releases it when the screen leaves.

For a bindable keyboard shortcut, publish a `blackout::KeyboardShortcut` under `input.keyboard.shortcut.<mod-id>`. Its `press` callback receives the physical binding code on the first keydown after rebinding and input capture have had priority. Return true to consume the shortcut. Handling a shortcut preserves mouse capture.

`BlocksGame` suppresses player input while the tool is active. `ShowsCursor` requests the window cursor. These queries can run on different threads from the event handlers, so synchronize shared state and keep the callbacks short. Individual callbacks may be null.

The window thread consults an optional `blackout::WindowCursor` provider when displaying the menu pointer. Its `apply(frameHeight)` operation receives the presented viewport height in pixels. Return true after selecting the native cursor for that thread. Returning false requests the system arrow. Runtime Interface publishes this service when custom artwork is available. Keep cached cursor handles valid while displayed and release them during teardown. See `<blackout/WindowCursor.hpp>`.

### Keyboard input for runtime providers

Acquire `blackout::GuestInspection` under `GuestInspectionService` to visit samples of running guest threads. Each callback receives the thread ID, guest stack bounds and integer registers. To inspect a stack, check ESP against the bounds and copy the desired words with `api.readGuest`. Use `isCodeAddress` to identify words in the translated code range. Threads continue running while sampled, so candidate addresses are diagnostic hints.

A mod can acquire `blackout::RenderTraceControl` under `RenderTraceControlService` and call `request()` from any thread. The render thread passes the request to its trace provider on the next frame. Multiple pending requests coalesce.

A renderer diagnostic module can publish `blackout::RenderTrace` under `RenderTraceService`. Returning true from `begin` subscribes it for one frame. Draws expose the guest and effective sampler state, vertex and shader constants, and submitted lights. Request shader source by stage and key. Use `TraceReadback` during a callback to inspect a resident render target. Borrowed target handles, draw data and pixel buffers expire when the callback returns.

On hosts using bootstrap ABI 7, Runtime Input selects the first held control from the active controller’s full-precision physical pressures. Existing consumers can continue using `GamepadSource::pressed()` or `GamepadHardware::pressed()`.

On bootstrap ABI 6, Runtime processes native window messages directly. It publishes the same keyboard, pointer, text input, and gamepad services for consumers. The host supplies physical controller samples and the presented viewport dimensions.

Bootstrap ABI 3 forwards physical controller reports to `blackout::PortMapping` (`input.ports.mapping.1`). Its `map` operation receives a port context and an in/out report. When requested, fill the physical button snapshot after a newly connected controller's triggers settle and before applying bindings. The logical report goes to the Xbox port. Return true when the active input source changes so the host can refresh the cursor. The same provider routes rumble. With no provider, the port reports its physical state.

The host reports desktop, gamepad and pointer activity to `blackout::InputActivity` (`input.activity.1`). The provider selects the active input source and gamepad and tells the host which synthetic mouse events and button states to suppress. Event and polling callbacks may run on different threads.

Runtime merges `blackout::KeyboardPad` (`input.keyboard.pad.1`) with the first controller port and suspends held inputs when desktop input is unavailable. Keyboard menu navigation, text entry, and pause bindings share this mapping. A held pause key keeps its key-down action until release. Mods editing player bindings use `blackout::KeyboardBindings`. Runtime retains the keyboard and controller service tables used by ABI 2 hosts.

### Camera input for runtime providers

The host supplies the current SDL gamepad family and device ID through `blackout::ActiveGamepad` (`input.gamepad.active.1`). Runtime publishes `blackout::GamepadPrompts` (`interface.gamepad.prompts.1`). Call `physical(index)` for a physical button or `action(index)` for the player's current binding. Each returns a borrowed label and artwork identifier. Runtime provides the artwork lookup through `graphics.sprite.atlas.1` and the inline UTF-8 glyph mapping through `graphics.sprite.font.1`. Check the result before inserting a glyph and use the binding label when artwork is unavailable. Runtime updates the legends on the active retail movie during its frame event.

Runtime translates the desktop pointer into retail menu commands after the guest samples its controller. It uses the movie's focus links, choice lists, stage transforms and clip bounds for hovering, clicking, wheel navigation and slider dragging. A fullscreen Runtime page takes ownership of the pointer for its lifetime. The retail controller input for a tick takes precedence over pointer navigation.

A replacement runtime can publish `blackout::MovieInputPass` under `menu.movie.input.1` to receive this instruction boundary. Its frame and member tables are borrowed for one call. The host supplies `blackout::WindowPointer` under `input.pointer.window.1` for cursor mode, viewport coordinates and accumulated wheel notches, and `blackout::SceneSnapshot` under `graphics.scene.snapshot.1` to hold and release the scene behind the pause menu.

The host exposes unscaled relative mouse counts through `blackout::RelativePointer` under `input.pointer.relative.1`. Poll once per gameplay look update. A poll consumes the accumulated counts. Use `blocked()` to check whether a capture provider has taken gameplay input. The bundled Runtime drains both mouse and gyro motion during capture so closing an overlay cannot replay that movement.

Runtime Input intercepts the retail controller update through the guest hook API. Mods that need to capture controls can use the input capture service above.

## Guest pointers and heap storage

Include `<blackout/GAllocator.hpp>` and call `blackout::bindGuestMemory(*api)` once in `BlackoutLoad`, before publishing services. It returns false on hosts that do not expose the guest memory extension. Existing API v2 mods retain the same table prefix.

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

`registerSymbol(simpleName, mangledName, target)` accepts a guest address or an existing function name as the target. Both spellings become visible together under one handle. A collision on either spelling rejects the registration. Omit the mangled argument for a single name. Blackout uses the exact supplied spelling, including C++ decoration. Runtime’s Symbols subsystem registers the movie aliases before external modules initialize. Declare a dependency on `blackout-runtime` to use those names.

Include `<blackout/GPointer.hpp>` to use `symbol->toPointer<T>()` for a guest address, or `<blackout/GFunction.hpp>` to use `symbol->toFunction<Signature>()`. Data symbols yield an empty function pointer. The caller supplies the verified signature and calling convention.
