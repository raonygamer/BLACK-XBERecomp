#pragma once
#include <blackout/ModAPI.hpp>

namespace mods
{
    bool invokeGuest(blackout::GuestFunction function, const std::uint32_t* words, std::size_t count, blackout::GuestCallResult* result, const blackout::GuestRegisterArgument* registers = nullptr, std::size_t registerCount = 0);
}
