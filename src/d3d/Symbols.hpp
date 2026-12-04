#pragma once

#include <bjit/Memory.hpp>

// BLACK's Direct3D 8 library (XDK 5849, USA default.xbe), compiled with link-time code
// generation: some functions take arguments in registers. Each function is named as the
// XDK names it, with its calling convention and the code that shows what it is.
namespace blackout::d3d::symbols
{
    using bjit::Address;

    // HRESULT stdcall (Adapter, DeviceType, hFocusWindow, BehaviorFlags,
    // pPresentationParameters, ppReturnedDeviceInterface). Stores the static device in
    // D3D_pDevice at 0x26C662, initializes it at 0x26C678, and returns it at 0x26C6BA.
    constexpr Address Direct3D_CreateDevice = 0x0026C620;

    // Returns the push pointer in EAX, no arguments. Calls D3D_MakeRequestedSpace with
    // half the kickoff size at 0x26CF0A; the title's inlined state calls reach it when the
    // push pointer passes the threshold.
    constexpr Address D3DDevice_MakeSpace = 0x0026CF00;

    // Returns the push pointer in EAX; EAX the bytes needed, one stack argument the bytes
    // wanted, removed by the callee (ret 4 at 0x26CDFA). Moves the push pointer past
    // [D3D_pDevice + 0x24] once it nears the end at [+ 0x28] (0x26CE17 to 0x26CE61).
    constexpr Address D3D_MakeRequestedSpace = 0x0026CDC0;

    // EDX the device, no stack arguments. Hands the pushed methods to the GPU: writes the
    // push pointer's physical address to the FIFO at 0x26CF38.
    constexpr Address CDevice_KickOff = 0x0026CF10;

    // void stdcall (Time, Flags). Waits until the GPU's time at [[D3D_pDevice + 0x30]]
    // passes Time (0x26CC17 to 0x26CC2E, the wait loop at 0x26CD80).
    constexpr Address D3D_BlockOnTime = 0x0026CC10;

    // DWORD stdcall (Flags), ret 4 at 0x277480. Shows the back buffer: pushes the flip
    // (0x276E80) and hands it to the GPU miniport, which changes display mode through the
    // GPU's registers (0x277130). Returns the swap count [D3D_pDevice + 0x2478] (0x277479).
    constexpr Address D3DDevice_Swap = 0x002773A0;
}
