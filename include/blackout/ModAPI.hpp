#pragma once
#include <blackout/GuestCallbackABI.hpp>
#include <blackout/GuestRegisters.hpp>
#include <cstddef>
struct X86Context;
#include <cstdint>
#include <string_view>

namespace blackout
{
    inline constexpr std::uint32_t APIVersion = 2;
    enum class Event : std::uint32_t
    {
        Enabled,
        BeforeDisable,
        Frame,
        GameplayEntered,
        GameplayLeft,
        LevelEntered,
        LevelLeft,
        FocusGained,
        FocusLost,
        ModEnabled,
        ModDisabled,
        Shutdown
    };
    struct EventInfo
    {
        Event Type;
        bool Gameplay;
        bool Focused;
        int Level;
        const char* ModID;
    };
    using GuestFunction = void (*)(X86Context*, std::uint8_t*);
    template <class T>
    class GPointer;
    template <class Signature>
    class GFunction;
    struct Symbol
    {
        const char* Name;
        std::uint32_t GuestAddress, IsFunction;
        template <class T = void>
        GPointer<T> toPointer() const;
        template <class Signature>
        GFunction<Signature> toFunction() const;
    };
    struct ServiceLease
    {
        const void* Interface;
        void* Token;
    };
    using Handle = std::uint64_t;
    struct GuestCallResult
    {
        std::uint64_t Integer;
        double Floating;
    };
    struct ModAPI
    {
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
        std::uint32_t (*ReallocateGuest)(std::uint32_t, std::uint32_t);
        bool (*InvokeGuest)(std::uint32_t, const std::uint32_t*, std::size_t, GuestCallResult*);
        Handle (*RegisterFunctionAlias)(void* owner, const char* alias, const char* targetName);
        Handle (*RegisterSymbol)(void* owner, const char* name, const char* mangledName, std::uint32_t address);

        const char* ID;
        const char* Directory;
        Handle (*TrackRegistration)(void* owner, const char* provider, void* registration, void (*release)(void*));

        bool (*InvokeGuestRegisters)(std::uint32_t, const std::uint32_t*, std::size_t, const GuestRegisterArgument*, std::size_t, GuestCallResult*);
        Handle (*RegisterGuestCallback)(void* owner, GuestCallbackLayout, GuestCallbackBody, std::uint32_t* address);

        Handle registerGuestCallback(GuestCallbackLayout layout, GuestCallbackBody body, std::uint32_t& address) const
        {
            address = 0;
            return Size >= offsetof(ModAPI, RegisterGuestCallback) + sizeof(RegisterGuestCallback) && RegisterGuestCallback
                       ? RegisterGuestCallback(Owner, layout, body, &address)
                       : 0;
        }
        bool invokeGuestRegisters(std::uint32_t address, const std::uint32_t* stack, std::size_t stackCount, const GuestRegisterArgument* registers, std::size_t registerCount, GuestCallResult* result) const
        {
            return Size >= offsetof(ModAPI, InvokeGuestRegisters) + sizeof(InvokeGuestRegisters) && InvokeGuestRegisters &&
                   InvokeGuestRegisters(address, stack, stackCount, registers, registerCount, result);
        }

        // Attach a service-owned registration to this module during a lifecycle callback.
        // Unregister or module retirement calls release while the provider is still resident.
        Handle trackRegistration(const char* provider, void* registration, void (*release)(void*)) const
        {
            return Size >= offsetof(ModAPI, TrackRegistration) + sizeof(TrackRegistration) && TrackRegistration
                       ? TrackRegistration(Owner, provider, registration, release)
                       : 0;
        }

        const Symbol* findSymbol(const char* name) const
        {
            return FindSymbol(name);
        }
        GuestFunction resolveFunction(std::uint32_t address) const
        {
            return ResolveFunction(address);
        }
        int readGuest(std::uint32_t address, void* output, std::size_t size) const
        {
            return ReadGuest(address, output, size);
        }
        const char* loadedVersion(const char* id) const
        {
            return LoadedVersion(id);
        }
        Handle registerHook(std::uint32_t address, GuestFunction replacement, GuestFunction* original) const
        {
            return RegisterHook(Owner, address, replacement, original);
        }
        Handle patchGuest(std::uint32_t address, const void* expected, const void* bytes, std::size_t size) const
        {
            return PatchGuest(Owner, address, expected, bytes, size);
        }
        bool unregister(Handle handle) const
        {
            return Unregister(Owner, handle);
        }
        bool publishService(const char* name, const void* service) const
        {
            return PublishService(Owner, name, service);
        }
        void requestEnabled(bool enabled) const
        {
            RequestEnabled(Owner, enabled);
        }
        ServiceLease acquireService(const char* name) const
        {
            return AcquireService(name);
        }
        void releaseService(ServiceLease lease) const
        {
            ReleaseService(lease);
        }
        void log(const char* message) const
        {
            Log(message);
        }
        std::uint32_t allocateGuest(std::uint32_t bytes) const
        {
            return AllocateGuest(bytes);
        }
        bool freeGuest(std::uint32_t address) const
        {
            return FreeGuest(address);
        }
        std::uint32_t reallocateGuest(std::uint32_t address, std::uint32_t bytes) const
        {
            return ReallocateGuest(address, bytes);
        }
        bool invokeGuest(std::uint32_t address, const std::uint32_t* words, std::size_t count, GuestCallResult* result) const
        {
            return InvokeGuest(address, words, count, result);
        }
        Handle registerFunctionAlias(const char* alias, const char* targetName) const
        {
            if (Size < offsetof(ModAPI, RegisterFunctionAlias) + sizeof(RegisterFunctionAlias) || !RegisterFunctionAlias)
                return 0;
            return RegisterFunctionAlias(Owner, alias, targetName);
        }
        Handle registerSymbol(const char* name, const char* mangledName, std::uint32_t address) const
        {
            if (Size < offsetof(ModAPI, RegisterSymbol) + sizeof(RegisterSymbol) || !RegisterSymbol)
                return 0;
            return RegisterSymbol(Owner, name, mangledName, address);
        }
        Handle registerSymbol(const char* name, const char* mangledName, const char* targetName) const
        {
            const auto* target = targetName ? findSymbol(targetName) : nullptr;
            return target && target->IsFunction ? registerSymbol(name, mangledName, target->GuestAddress) : 0;
        }
        Handle registerSymbol(const char* name, const char* targetName) const
        {
            return registerFunctionAlias(name, targetName);
        }
        Handle registerSymbol(const char* name, std::uint32_t address) const
        {
            return registerSymbol(name, nullptr, address);
        }
    };
    using LoadFunction = bool (*)(const ModAPI*, const char*);
    using EventFunction = void (*)(const EventInfo*);
    using UnloadFunction = void (*)();
}
#define BLACKOUT_EXPORT extern "C" __declspec(dllexport)
