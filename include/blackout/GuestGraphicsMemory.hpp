#pragma once
#include <cstdint>

namespace blackout
{
    // Guest-addressable system storage, separate from the title's physical heap.
    struct GuestGraphicsMemory
    {
        std::uint32_t (*Allocate)(std::uint32_t bytes, std::uint32_t alignment);
        void (*Free)(std::uint32_t address);
        std::uint32_t (*PhysicalAddress)(std::uint32_t address);
        std::uint32_t (*VirtualAddress)(std::uint32_t address);
        // Retire an allocation containing an XDK resource header at offset zero.
        // The host waits for device references and queued reads before recycling storage.
        void (*RetireResource)(std::uint32_t address);
        void retireResource(std::uint32_t address) const
        {
            RetireResource(address);
        }
        std::uint32_t allocate(std::uint32_t bytes, std::uint32_t alignment) const
        {
            return Allocate(bytes, alignment);
        }
        void free(std::uint32_t address) const
        {
            Free(address);
        }
        std::uint32_t physicalAddress(std::uint32_t address) const
        {
            return PhysicalAddress(address);
        }
        std::uint32_t virtualAddress(std::uint32_t address) const
        {
            return VirtualAddress(address);
        }
    };
    inline constexpr char GuestGraphicsMemoryService[] = "guest.memory.graphics.1";
}
