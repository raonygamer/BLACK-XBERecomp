#pragma once
#include <array>
#include <cstdint>
namespace blackout
{
    struct GamepadButtons
    {
        std::array<std::uint8_t, 8> Analog{};
        std::uint16_t Digital{};
        bool Connected{};
    };
    struct PortButtons
    {
        GamepadButtons Physical, Logical;
    };
    struct InputPolling
    {
        PortButtons (*Read)(int port);
        bool (*LeftMouse)();
        PortButtons read(int port) const
        {
            return Read(port);
        }
        bool leftMouse() const
        {
            return LeftMouse();
        }
    };
    inline constexpr char InputPollingService[] = "input.polling.1";
}
