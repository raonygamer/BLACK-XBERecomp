#pragma once
#include <blackout/GPointer.hpp>
#include <limits>

namespace blackout
{
    class GAllocator
    {
    public:
        GAllocator() = delete;

        static GPointer<void> allocate(std::size_t bytes)
        {
            auto api = detail::s_GuestAPI;
            if (!api || !api->AllocateGuest || bytes > (std::numeric_limits<std::uint32_t>::max)())
                return {};
            return GPointer<void>(api->allocateGuest(static_cast<std::uint32_t>(bytes)));
        }
        template <class T>
        static GPointer<T> allocate(std::size_t count = 1)
            requires std::is_object_v<T>
        {
            if (count > (std::numeric_limits<std::uint32_t>::max)() / sizeof(T))
                return {};
            return GPointer<T>(allocate(sizeof(T) * count).address());
        }
        static GPointer<void> reallocate(GPointer<void> p, std::size_t bytes)
        {
            auto api = detail::s_GuestAPI;
            if (!api || !api->ReallocateGuest || bytes > (std::numeric_limits<std::uint32_t>::max)())
                return {};
            return GPointer<void>(api->reallocateGuest(p.address(), static_cast<std::uint32_t>(bytes)));
        }
        template <class T>
        static GPointer<T> reallocate(GPointer<T> p, std::size_t count)
            requires(std::is_object_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>)
        {
            if (count > (std::numeric_limits<std::uint32_t>::max)() / sizeof(T))
                return {};
            return GPointer<T>(reallocate(GPointer<void>(p), count * sizeof(T)).address());
        }
        static bool free(GPointer<const volatile void> p)
        {
            auto api = detail::s_GuestAPI;
            return !p || (api && api->FreeGuest && api->freeGuest(p.address()));
        }
    };
}
