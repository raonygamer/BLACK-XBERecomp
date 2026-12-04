#pragma once

#include <bjit/Memory.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

// XInput structures the title shares with its library, as XDK 5849 lays them out.
namespace blackout::xinput::layout
{
    using bjit::Address;

    // XPP_DEVICE_TYPE: the ports with a device of one type, bit n for port n. The library
    // keeps one for each type it knows; XGetDeviceChanges reads and updates them
    // (0x27DD4B to 0x27DD77).
    struct DeviceType
    {
        std::uint32_t CurrentConnected;
        // Ports whose device came and went again since the last XGetDeviceChanges.
        std::uint32_t ChangeConnected;
        // The ports XGetDeviceChanges last reported.
        std::uint32_t PreviousConnected;

        // XDEVICE_TYPE_GAMEPAD, which BLACK passes (0xC22C0, 0xC2308).
        static constexpr Address Gamepad = 0x0027CF4C;
    };

    static_assert(sizeof(DeviceType) == 0xC);

    // XINPUT_GAMEPAD.
    struct Gamepad
    {
        // XINPUT_GAMEPAD_DPAD_UP and the rest.
        std::uint16_t Buttons;
        // From 0 to 255, in AnalogButton order.
        std::array<std::uint8_t, 8> AnalogButtons;
        // From -32768 to 32767, right and up positive.
        std::int16_t ThumbLX;
        std::int16_t ThumbLY;
        std::int16_t ThumbRX;
        std::int16_t ThumbRY;

        static constexpr std::uint16_t DpadUp = 0x0001;
        static constexpr std::uint16_t DpadDown = 0x0002;
        static constexpr std::uint16_t DpadLeft = 0x0004;
        static constexpr std::uint16_t DpadRight = 0x0008;
        static constexpr std::uint16_t Start = 0x0010;
        static constexpr std::uint16_t Back = 0x0020;
        static constexpr std::uint16_t LeftThumb = 0x0040;
        static constexpr std::uint16_t RightThumb = 0x0080;
    };

    // XINPUT_GAMEPAD_A to XINPUT_GAMEPAD_RIGHT_TRIGGER: indexes of the analog buttons.
    enum AnalogButton : std::uint32_t
    {
        A,
        B,
        X,
        Y,
        Black,
        White,
        LeftTrigger,
        RightTrigger
    };

    static_assert(offsetof(Gamepad, ThumbLX) == 0xA);
    static_assert(sizeof(Gamepad) == 0x12);

    // XINPUT_STATE: a packet number, which changes whenever the state does, then the
    // gamepad, 0x16 bytes in all; written field by field, so that its padding is not.
    struct State
    {
        static constexpr std::uint32_t PacketNumber = 0x0;
        static constexpr std::uint32_t Pad = 0x4;
    };

    // XINPUT_FEEDBACK: its header, then XINPUT_RUMBLE. BLACK keeps one at 0xD0 in each of
    // its controllers, clears 0x46 bytes of it (0xC5A54 to 0xC5A67), and writes the motors
    // at 0x112 and 0x114 (0xC5F95, 0xC5FF5).
    struct Feedback
    {
        static constexpr std::uint32_t Status = 0x00;
        // An event set once the output is done, or null.
        static constexpr std::uint32_t Event = 0x04;
        static constexpr std::uint32_t LeftMotorSpeed = 0x42;
        static constexpr std::uint32_t RightMotorSpeed = 0x44;
        static constexpr std::uint32_t Size = 0x46;
    };

    // Win32 error codes the library returns.
    constexpr std::uint32_t Success = 0;
    constexpr std::uint32_t IOPending = 997;
    constexpr std::uint32_t DeviceNotConnected = 1167;
}
