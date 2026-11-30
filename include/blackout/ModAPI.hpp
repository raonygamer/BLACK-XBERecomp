#pragma once
#include <cstddef>
struct X86Context;
#include <cstdint>
#include <string_view>

namespace blackout {
inline constexpr std::uint32_t APIVersion = 2;
enum class Event : std::uint32_t {
    Enabled, BeforeDisable, Frame, GameplayEntered, GameplayLeft, LevelEntered, LevelLeft,
    FocusGained, FocusLost, ModEnabled, ModDisabled, Shutdown
};
struct EventInfo {
    Event Type;
    bool Gameplay;
    bool Focused;
    int Level;
    const char* ModID;
};
using GuestFunction = void (*)(X86Context*, std::uint8_t*);
struct Symbol {
    const char* Name;
    std::uint32_t GuestAddress, IsFunction;
};
struct ServiceLease {
    const void* Interface;
    void* Token;
};
using Handle = std::uint64_t;
struct ModAPI {
    std::uint32_t Version, Size;
    const char* ImageSHA1;
    const Symbol* Symbols;
    std::size_t SymbolCount;
    const Symbol* (*FindSymbol)(const char*);
    GuestFunction (*ResolveFunction)(std::uint32_t);
    int (*ReadGuest)(std::uint32_t, void*, std::size_t);
    const char* (*LoadedVersion)(const char*);
    std::uint8_t* GuestBase;
    void* Owner;
    Handle (*RegisterHook)(void*, std::uint32_t, GuestFunction, GuestFunction*);
    Handle (*PatchGuest)(void*, std::uint32_t, const void*, const void*, std::size_t);
    bool (*Unregister)(void*, Handle);
    bool (*PublishService)(void*, const char*, const void*);
    void (*RequestEnabled)(void*, bool);
    ServiceLease (*AcquireService)(const char*);
    void (*ReleaseService)(ServiceLease);
    void (*Log)(const char*);
    std::uint32_t (*AllocateGuest)(std::uint32_t);
    bool (*FreeGuest)(std::uint32_t);
};
using LoadFunction = bool (*)(const ModAPI*, const char*);
using EventFunction = void (*)(const EventInfo*);
using UnloadFunction = void (*)();
}
#define BLACKOUT_EXPORT extern "C" __declspec(dllexport)
