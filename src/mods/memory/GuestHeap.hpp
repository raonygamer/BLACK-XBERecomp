#pragma once
#include <cstdint>

namespace mods
{
    std::uint32_t allocateGuest(std::uint32_t bytes);
    void stopGuestHeap();
    std::uint32_t reallocateGuest(std::uint32_t address, std::uint32_t bytes);
    bool freeGuest(std::uint32_t address);
}
