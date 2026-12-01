#pragma once
#include <blackout/GFunction.hpp>
#include <cstring>
#include <tuple>

namespace blackout
{
    template <class Signature>
    struct GCallback
    {
        Handle Registration{};
        GFunction<Signature> Function{};
        explicit operator bool() const
        {
            return Registration != 0;
        }
    };

    namespace detail
    {
        template <GuestScalar T>
        T readGuestArgument(const std::uint8_t*& cursor)
        {
            using Word = std::conditional_t<sizeof(T) == 8, std::uint64_t, std::uint32_t>;
            Word bits;
            std::memcpy(&bits, cursor, sizeof(bits));
            cursor += sizeof(bits);
            if constexpr (s_GuestPointer<T>)
                return T(static_cast<std::uint32_t>(bits));
            else if constexpr (std::is_floating_point_v<T>)
                return std::bit_cast<T>(bits);
            else if constexpr (std::same_as<T, bool>)
                return static_cast<std::uint8_t>(bits) != 0;
            else
                return static_cast<T>(bits);
        }

        template <auto Function>
        struct GuestCallbackAdapter;
        template <class R, GuestScalar... Args, R (*Function)(Args...)>
        struct GuestCallbackAdapter<Function>
        {
            using Signature = R(Args...);
            static_assert(std::is_void_v<R> || GuestScalar<R>);
            static constexpr std::size_t StackBytes = (0u + ... + ((sizeof(Args) + 3) / 4 * 4));
            static_assert(StackBytes <= UINT16_MAX);
            static constexpr GuestReturn ReturnKind = []
            {
                if constexpr (std::is_void_v<R>)
                    return GuestReturn::Void;
                else if constexpr (std::is_floating_point_v<R>)
                    return GuestReturn::Floating;
                else if constexpr (sizeof(R) == 8)
                    return GuestReturn::Integer64;
                else
                    return GuestReturn::Integer32;
            }();

            static void invoke(const std::uint8_t* stack, GuestCallResult& result)
            {
                // List initialization consumes the x86 arguments from left to right.
                std::tuple<Args...> arguments{ readGuestArgument<Args>(stack)... };
                if constexpr (std::is_void_v<R>)
                    std::apply(Function, arguments);
                else if constexpr (std::is_floating_point_v<R>)
                    result.Floating = std::apply(Function, arguments);
                else
                    result.Integer = packGuest(std::apply(Function, arguments));
            }
        };
    }

    template <auto Function>
    auto registerGuestCallback(const ModAPI& api, GuestStackCleanup cleanup = GuestStackCleanup::Caller)
    {
        static_assert(Function != nullptr);
        using Adapter = detail::GuestCallbackAdapter<Function>;
        using Signature = typename Adapter::Signature;
        std::uint32_t address{};
        auto registration = api.registerGuestCallback({ static_cast<std::uint16_t>(Adapter::StackBytes), cleanup, Adapter::ReturnKind }, Adapter::invoke, address);
        return GCallback<Signature>{ registration, GFunction<Signature>(address) };
    }
}
