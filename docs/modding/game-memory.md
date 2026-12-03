# Working with game memory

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

## Reading an existing game object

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

## Describing game structures

Give state a named type, with fixed-width fields, guest pointers and explicit padding, and check offsets at compile time. `<blackout/RetailGameState.hpp>` is an example:

```cpp
auto game = *retail::Game::Current; // GPointer<retail::Game>
if (game)
    api->log(game->inFrontend() ? "menu" : "mission");
```

---

[Contents](README.md) · Previous: [Services](services.md) · Next: [Hooks, probes and callbacks](hooks.md)
