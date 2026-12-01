#pragma once
#include <blackout/ModAPI.hpp>

namespace blackout
{
    inline constexpr std::uint32_t RuntimeABIVersion = 1;

    struct RuntimeGuest
    {
        const char* ImageSHA1;
        std::uint8_t* Base;
        using SymbolVisitor = void (*)(void*, const char*, std::uint32_t, GuestFunction);
        void (*VisitSymbols)(void*, SymbolVisitor);
        bool (*Accessible)(std::uint32_t, std::size_t);
        int (*Read)(std::uint32_t, void*, std::size_t);
        std::uint32_t (*Allocate)(std::uint32_t);
        bool (*Free)(std::uint32_t);
        std::uint32_t (*Reallocate)(std::uint32_t, std::uint32_t);
        bool (*Invoke)(GuestFunction, const std::uint32_t*, std::size_t, GuestCallResult*, const GuestRegisterArgument*, std::size_t);
    };

    struct RuntimeServices
    {
        // Publish consumes the lifetime token even when the name is occupied.
        bool (*Publish)(void* owner, bool (*active)(const void*), const char* name, const void* value, void* token, void (*release)(void*));
        ServiceLease (*Acquire)(const char*, const void* caller);
        void (*Release)(ServiceLease);
        void (*Remove)(void* owner);
        bool (*HasClient)(const void* owner);
        bool (*Suspend)(const void* owner);
        void (*Resume)(const void* owner);
        void (*Changed)();
    };

    using RuntimeGuestEntry = void (*)(X86Context&, std::uint8_t*);

    struct RuntimeHost
    {
        std::uint32_t Version, Size;
        RuntimeGuest Guest;
        RuntimeServices Services;
        void (*Log)(const char*);
        void* (*Window)();
        bool (*Restart)();
        // The dispatcher retains entries through process exit. Only expose resident runtime code.
        std::uint32_t (*ExposeGuestEntry)(RuntimeGuestEntry);
    };

    struct Runtime
    {
        std::uint32_t Version, Size;
        // All paths are absolute UTF-8. The selected DLL stays mapped through process exit.
        bool (*Start)(const RuntimeHost*, const char* modsDirectory, const char* ownDirectory);
        void (*Tick)(bool gameplay, bool focused, int level);
        void (*Shutdown)();
    };
    using QueryRuntime = const Runtime* (*)(std::uint32_t);
}
