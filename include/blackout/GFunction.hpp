#pragma once
#include <array>
#include <bit>
#include <blackout/GPointer.hpp>
#include <initializer_list>
#include <stdexcept>

namespace blackout
{
    template <class Signature>
    class GFunction;

    namespace detail
    {
        template <class T>
        constexpr bool s_GuestPointer = false;
        template <class T>
        constexpr bool s_GuestPointer<GPointer<T>> = true;
        template <class T>
        constexpr bool s_GuestPointer<GFunction<T>> = true;
        template <class T>
        concept GuestScalar = s_GuestPointer<T> ||
                              ((std::is_integral_v<T> || std::is_enum_v<T>) && sizeof(T) <= 8) ||
                              std::same_as<T, float> || std::same_as<T, double>;

        template <GuestScalar T>
        constexpr std::uint64_t PackGuest(T value)
        {
            if constexpr (s_GuestPointer<T>)
                return value.address();
            else if constexpr (std::same_as<T, float>)
                return std::bit_cast<std::uint32_t>(value);
            else if constexpr (std::same_as<T, double>)
                return std::bit_cast<std::uint64_t>(value);
            else
                return static_cast<std::uint64_t>(value);
        }

        template <GuestScalar T>
        T UnpackGuest(const GuestCallResult& value)
        {
            if constexpr (s_GuestPointer<T>)
                return T(static_cast<std::uint32_t>(value.Integer));
            else if constexpr (std::is_floating_point_v<T>)
                return static_cast<T>(value.Floating);
            else if constexpr (std::same_as<T, bool>)
                return static_cast<std::uint8_t>(value.Integer) != 0;
            else
                return static_cast<T>(value.Integer);
        }
    }

    // Guest x86 stack arguments with EAX, EDX:EAX or x87 ST(0) return.
    template <class R, detail::GuestScalar... Args>
    class GFunction<R(Args...)>
    {
        static_assert(std::is_void_v<R> || detail::GuestScalar<R>);

    public:
        constexpr GFunction() = default;
        template <std::same_as<std::nullptr_t> N>
        constexpr GFunction(N)
        {
        }
        explicit constexpr GFunction(std::uint32_t address) :
            m_Address(address)
        {
        }
        constexpr std::uint32_t address() const
        {
            return m_Address;
        }
        constexpr explicit operator bool() const
        {
            return m_Address != 0;
        }
        constexpr bool operator==(const GFunction&) const = default;

        R operator()(Args... args) const
        {
            return withRegisters({}, args...);
        }

        R withRegisters(std::initializer_list<GuestRegisterArgument> registers, Args... args) const
        {
            constexpr std::size_t count = (0u + ... + ((sizeof(Args) + 3) / 4));
            std::array<std::uint32_t, count> words{};
            if constexpr (count)
            {
                std::size_t index = 0;
                auto append = [&]<class T>(T arg)
                {
                    auto value = detail::PackGuest(arg);
                    words[index++] = static_cast<std::uint32_t>(value);
                    if constexpr (sizeof(T) == 8)
                        words[index++] = static_cast<std::uint32_t>(value >> 32);
                };
                (append(args), ...);
            }
            GuestCallResult result{};
            auto api = detail::s_GuestAPI;
            if (!m_Address || !api || !(registers.size() ? api->invokeGuestRegisters(m_Address, words.data(), count, registers.begin(), registers.size(), &result) : api->InvokeGuest && api->invokeGuest(m_Address, words.data(), count, &result)))
                throw std::runtime_error("Blackout could not invoke the guest function");
            if constexpr (!std::is_void_v<R>)
                return detail::UnpackGuest<R>(result);
        }

    private:
        std::uint32_t m_Address = 0;
    };
    static_assert(sizeof(GFunction<void()>) == 4 && std::is_trivially_copyable_v<GFunction<void()>>);

    template <class T>
    GFunction<T> Symbol::toFunction() const
    {
        return GFunction<T>(IsFunction ? GuestAddress : 0);
    }
}
