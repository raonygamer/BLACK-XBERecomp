#pragma once
#include <blackout/ModAPI.hpp>
#include <compare>
#include <concepts>
#include <type_traits>

namespace blackout
{
    namespace detail
    {
        inline const ModAPI* s_GuestAPI = nullptr;
    }

    // Bind once in BlackoutLoad before publishing services or starting worker threads.
    inline bool BindGuestMemory(const ModAPI& api)
    {
        if (api.Version != APIVersion || api.Size < offsetof(ModAPI, RegisterFunctionAlias) || !api.GuestBase)
            return false;
        detail::s_GuestAPI = &api;
        return true;
    }

    template <class T>
    class GPointer
    {
        static_assert(!std::is_function_v<T>);

    public:
        constexpr GPointer() = default;
        template <std::same_as<std::nullptr_t> N>
        constexpr GPointer(N)
        {
        }
        explicit constexpr GPointer(std::uint32_t address) :
            m_Address(address)
        {
        }

        template <class U>
            requires std::is_convertible_v<U*, T*> &&
                     (std::is_void_v<T> || std::is_same_v<std::remove_cv_t<U>, std::remove_cv_t<T>>)
        constexpr GPointer(GPointer<U> other) :
            m_Address(other.address())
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
        constexpr explicit operator std::uint32_t() const
        {
            return m_Address;
        }
        constexpr auto operator<=>(const GPointer&) const = default;

        T* resolve() const
        {
            auto api = detail::s_GuestAPI;
            return m_Address && api ? reinterpret_cast<T*>(api->GuestBase + m_Address) : nullptr;
        }
        T* operator->() const
            requires std::is_object_v<T>
        {
            return resolve();
        }
        decltype(auto) operator*() const
            requires std::is_object_v<T>
        {
            return *resolve();
        }
        decltype(auto) operator[](std::ptrdiff_t n) const
            requires std::is_object_v<T>
        {
            return *(*this + n);
        }

        constexpr GPointer& operator+=(std::ptrdiff_t n)
            requires std::is_object_v<T>
        {
            m_Address += static_cast<std::uint32_t>(n) * static_cast<std::uint32_t>(sizeof(T));
            return *this;
        }
        constexpr GPointer& operator-=(std::ptrdiff_t n)
            requires std::is_object_v<T>
        {
            m_Address -= static_cast<std::uint32_t>(n) * static_cast<std::uint32_t>(sizeof(T));
            return *this;
        }
        friend constexpr GPointer operator+(GPointer p, std::ptrdiff_t n)
            requires std::is_object_v<T>
        {
            return p += n;
        }
        friend constexpr GPointer operator+(std::ptrdiff_t n, GPointer p)
            requires std::is_object_v<T>
        {
            return p += n;
        }
        friend constexpr GPointer operator-(GPointer p, std::ptrdiff_t n)
            requires std::is_object_v<T>
        {
            return p -= n;
        }
        friend constexpr std::ptrdiff_t operator-(GPointer a, GPointer b)
            requires std::is_object_v<T>
        {
            return (std::int64_t(a.address()) - b.address()) / static_cast<std::int64_t>(sizeof(T));
        }
        constexpr GPointer& operator++()
            requires std::is_object_v<T>
        {
            return *this += 1;
        }
        constexpr GPointer& operator--()
            requires std::is_object_v<T>
        {
            return *this -= 1;
        }
        constexpr GPointer operator++(int)
            requires std::is_object_v<T>
        {
            auto old = *this;
            ++*this;
            return old;
        }
        constexpr GPointer operator--(int)
            requires std::is_object_v<T>
        {
            auto old = *this;
            --*this;
            return old;
        }

    private:
        std::uint32_t m_Address = 0;
    };
    static_assert(sizeof(GPointer<void>) == 4 && std::is_trivially_copyable_v<GPointer<void>>);

    template <class T>
    GPointer<T> Symbol::toPointer() const
    {
        return GPointer<T>(GuestAddress);
    }
}
