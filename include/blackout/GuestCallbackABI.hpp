#pragma once
#include <cstdint>

namespace blackout
{
    enum class GuestStackCleanup : std::uint8_t
    {
        Caller,
        Callee
    };

    enum class GuestReturn : std::uint8_t
    {
        Void,
        Integer32,
        Integer64,
        Floating
    };

    struct GuestCallbackLayout
    {
        std::uint16_t StackBytes;
        GuestStackCleanup Cleanup;
        GuestReturn Result;
    };
    struct GuestCallResult;
    using GuestCallbackBody = void (*)(const std::uint8_t* arguments, GuestCallResult& result);
}
