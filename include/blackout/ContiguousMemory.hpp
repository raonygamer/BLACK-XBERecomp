#pragma once
#include <cstdint>
namespace blackout
{
    struct ContiguousMemory
    {
        std::uint32_t (*Allocate)(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
        void (*Free)(std::uint32_t);
        std::uint32_t allocate(std::uint32_t size, std::uint32_t alignment) const
        {
            return Allocate(size, 0, UINT32_MAX, alignment);
        }
        void free(std::uint32_t address) const
        {
            Free(address);
        }
    };
    inline constexpr char ContiguousMemoryService[] = "guest.memory.contiguous.1";
}
