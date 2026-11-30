#pragma once
#include <blackout/ModAPI.hpp>
namespace mods {
bool InvokeGuest(blackout::GuestFunction function, const std::uint32_t* words, std::size_t count,
                 blackout::GuestCallResult* result);
}
