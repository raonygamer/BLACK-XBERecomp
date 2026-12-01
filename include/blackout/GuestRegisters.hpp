#pragma once
#include <cstdint>
namespace blackout
{
    enum class GuestRegister : std::uint32_t
    {
        EAX,
        EBX,
        ECX,
        EDX,
        ESI,
        EDI,
        EBP
    };
    struct GuestRegisterArgument
    {
        GuestRegister Register;
        std::uint32_t Value;
    };
}
