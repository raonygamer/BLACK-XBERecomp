#pragma once
#include <cstdint>

namespace mods
{
    std::uint32_t AllocateGuest(std::uint32_t bytes);
    void StopGuestHeap();
    std::uint32_t ReallocateGuest(std::uint32_t address, std::uint32_t bytes);
    bool FreeGuest(std::uint32_t address);
}
