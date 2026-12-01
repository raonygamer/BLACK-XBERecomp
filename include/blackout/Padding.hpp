#pragma once
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <type_traits>

namespace blackout
{
    template <std::size_t TSize>
    class Padding
    {
        static_assert(TSize > 0);

    public:
        static constexpr std::size_t size()
        {
            return TSize;
        }
        std::byte* data()
        {
            return m_Bytes.data();
        }
        const std::byte* data() const
        {
            return m_Bytes.data();
        }

        template <class T>
            requires std::is_trivially_copyable_v<T>
        const T* recast(std::size_t offset = 0) const
        {
            if (!fits<T>(offset))
                return nullptr;
            auto address = data() + offset;
            if (reinterpret_cast<std::uintptr_t>(address) % alignof(T))
                return nullptr;
            return reinterpret_cast<const T*>(address);
        }
        template <class T>
            requires std::is_trivially_copyable_v<T>
        T* recast(std::size_t offset = 0)
        {
            return const_cast<T*>(static_cast<const Padding&>(*this).template recast<T>(offset));
        }
        template <class T>
            requires std::is_trivially_copyable_v<T>
        T read(std::size_t offset = 0) const
        {
            if (!fits<T>(offset))
                throw std::out_of_range("Blackout padding read");
            std::array<std::byte, sizeof(T)> bytes;
            std::memcpy(bytes.data(), data() + offset, sizeof(T));
            return std::bit_cast<T>(bytes);
        }
        template <class T>
            requires std::is_trivially_copyable_v<T>
        void write(std::size_t offset, const T& value)
        {
            if (!fits<T>(offset))
                throw std::out_of_range("Blackout padding write");
            std::memmove(data() + offset, &value, sizeof(T));
        }

    private:
        template <class T>
        static constexpr bool fits(std::size_t offset)
        {
            return offset <= TSize && sizeof(T) <= TSize - offset;
        }
        std::array<std::byte, TSize> m_Bytes;
    };
}
