# Hooks, probes and callbacks

Addresses belong to one executable. Check `GuestSHA1` from `game.image.1` before using them, and return `false` from `BlackoutLoad` on an unknown one.

| Tool | Use it to |
| --- | --- |
| probe | run code, or branch elsewhere, at an instruction block |
| function hook | replace or wrap a whole translated function |
| patch | change data, reversibly |
| callback | give the game a function pointer that calls your code |

## Probes

```cpp
#include <blackout/GuestProbe.hpp>

static constexpr blackout::GuestProbe s_Skip{ [](X86Context&)
{
    return false; // true runs the block, false continues at the alternate address
} };
const auto handle = s_Skip.install(*api, entry, alternate);
```

[No reload blur](examples/no-reload-blur/src/Mod.cpp) is a complete mod built on one probe.

## Function hooks

```cpp
blackout::GuestFunction s_Original{};

void replacement(X86Context* cpu, std::uint8_t* base)
{
    // arguments are in the guest registers and stack
    s_Original(cpu, base);
}

return api->registerHook(address, replacement, &s_Original) != 0;
```

## Patches

```cpp
const std::uint32_t expected = 30, replacementValue = 60;
const auto handle = api->patchGuest(address, &expected, &replacementValue, sizeof(expected));
```

The patch applies only if memory holds the expected bytes. Pass the handle to `api->unregister` to restore them. Both are removed when the mod unloads.

## A working callback mod

This example calls a small routine in the supported US guest layout. `sub_000C1000` takes a guest pointer to a record, reads a function address from byte 0 and its argument from byte 4, then calls that function. The routine removes the callback's stack argument after the call, so the callback uses caller cleanup. The example owns the entire record. Its third field is a counter the callback can change without touching any game-owned objects.

The call goes from the mod's `s_Dispatch(work)` through the hook, into the original game routine, and back to the native `increment` callback. The hook calls `s_Original(cpu, base)` to continue the intercepted call. Calling `s_Dispatch` again inside that hook would re-enter the hook.

The same program is the [guest callback example](examples/guest-callback/src/Mod.cpp).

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

Build it with the [examples](examples/README.md). On the first guest frame with an initialized heap, `logs/black.log` contains `Guest example passed: hook ran, callback changed 41 to 42`. The example frees its record and unregisters both handles after the call. A game API that queues a callback for later needs a longer-lived record. Cancel or detach that queued work before freeing its guest data.

## Callback signatures and lifetime

- Use a free function or static member function with an explicit signature, for example `registerGuestCallback<&MyClass::onReady>(*api)`. Pass instance state using a guest context argument when the game API provides one. Register from `BlackoutLoad` or a lifecycle event. A callback can execute once its module is enabled.
- The typed adapter supports fixed stack signatures with integer and enum values through 64 bits, `float`, `double`, `GPointer`, and `GFunction`. A native pointer or reference has no implicit guest representation. This adapter requires an explicitly verified stack ABI. Variadic, register-argument, and by-value aggregate callbacks need a separate ABI adapter.
- The default is `GuestStackCleanup::Caller` for cdecl. Pass `blackout::GuestStackCleanup::Callee` as the second argument for stdcall. A mismatch moves the caller's guest stack by the wrong number of bytes. The result type determines which registers receive the answer.
- Keep one registration for each live callback, and reuse its `Function` across calls. The registration object is a copyable pair of values. Use `api->unregister(callback.Registration)` in a lifecycle callback for early removal. Module retirement also revokes registrations, including after failed initialization. The runtime pins the DLL for calls already in flight. Keep state they might still access until `BlackoutUnload`, or synchronize its earlier release.
- A retired entry still performs the original stack cleanup. It returns zero for a scalar result and has no effect for a void result. An exception escaping a callback body receives the same neutral result. Handle and log errors in the callback when the guest API needs a different result.
- Runtime 1.2 allocates a distinct 32-bit guest address per registration. The runtime intercepts guest indirect calls to issued addresses and forwards ordinary calls to the original dispatcher. A retired address keeps its calling convention until process exit so escaped guest pointers return a neutral result. Register once per callback lifetime and check the result.

## Function aliases

During `BlackoutLoad` or a lifecycle callback, a mod can publish a case-sensitive name for a known guest function. For example, on the US executable:

```cpp
auto handle = api->registerSymbol("loadGameMovie", "__imp__sub_000D3620", "sub_000D3620");
if (!handle) return false;
auto movie = api->findSymbol("loadGameMovie"); // movie->GuestAddress == 0x000D3620
```

The member function checks whether the host provides alias registration and returns zero when unavailable. All mods can look up active aliases through `findSymbol`. The `Symbols` array enumerates the built-in table. Registration returns zero for an occupied name or an unknown or non-function target. The original name remains available. Pass the handle to `api->unregister(handle)` for early removal. Blackout also removes the mod’s registrations on retirement, including failed initialization.

`registerSymbol(simpleName, mangledName, target)` accepts a guest address or an existing function name as the target. Both spellings become visible together under one handle. A collision on either spelling rejects the registration. Omit the mangled argument for a single name. Blackout uses the exact supplied spelling, including C++ decoration. Runtime’s Symbols subsystem registers the movie aliases before external modules initialize. Declare a dependency on `blackout-runtime` to use those names.

Include `<blackout/GPointer.hpp>` to use `symbol->toPointer<T>()` for a guest address, or `<blackout/GFunction.hpp>` to use `symbol->toFunction<Signature>()`. Data symbols yield an empty function pointer. The caller supplies the verified signature and calling convention.

---

[Contents](README.md) · Previous: [Working with game memory](game-memory.md) · Next: [Packaging and installing](packaging.md)
