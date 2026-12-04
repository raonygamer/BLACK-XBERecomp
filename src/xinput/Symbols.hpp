#pragma once

#include <bjit/Memory.hpp>

// BLACK's XInput library (XDK 5849, USA default.xbe), in its XPP section from 0x27CF20 to
// 0x282FD8 with the USB stack it drives. Each function is named as the XDK names it; all
// are stdcall, and the return that removes their arguments shows how many they take. These
// are every entry the title reaches: its calls into the section, from its controller code
// at 0xC22B0 to 0xC24A4 and its rumble at 0xC5A30 to 0xC6008. XInitDevices is reached
// through a jump at 0x27DD24.
namespace blackout::xinput::symbols
{
    using bjit::Address;

    // void (dwPreallocTypeCount, PreallocTypes); ret 8 at 0x27D0CE. Starts the USB host
    // controller and enumerates what is plugged in; BLACK calls it with none (0xC2486).
    constexpr Address XInitDevices = 0x0027D058;

    // BOOL (DeviceType, pdwInsertions, pdwRemovals); ret 0xC at 0x27DD93. Reports, and
    // forgets, the ports whose device of the type came or went since the last call, from
    // the type's table (0x27DD4B to 0x27DD77).
    constexpr Address XGetDeviceChanges = 0x0027DD29;

    // HANDLE (DeviceType, dwPort, dwSlot, pPollingParameters); ret 0x10 at 0x27DDE9. Null
    // where no device of the type is on the port.
    constexpr Address XInputOpen = 0x0027DD96;

    // void (hDevice); ret 4 at 0x27DDF5.
    constexpr Address XInputClose = 0x0027DDEC;

    // DWORD (hDevice, pState); ret 8 at 0x27DE68. ERROR_SUCCESS, or
    // ERROR_DEVICE_NOT_CONNECTED once the device is gone.
    constexpr Address XInputGetState = 0x0027DDF8;

    // DWORD (hDevice, pFeedback); ret 8 at 0x27DE9B. Queues output, such as rumble, and
    // returns ERROR_IO_PENDING; the feedback's status says when it is done, and BLACK
    // sends no more while it is pending (0xC5F62).
    constexpr Address XInputSetState = 0x0027DE6B;
}
