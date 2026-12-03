// Direct3D structures the title shares with the library (XDK 5849)
#pragma once
#include <cstdint>

namespace d3d
{

    // D3DVIEWPORT8
    struct GuestViewport
    {
        uint32_t X;
        uint32_t Y;
        uint32_t Width;
        uint32_t Height;
        float MinZ;
        float MaxZ;
    };

    // D3DVBLANKDATA, handed to the vertical blank callback
    struct VBlankData
    {
        uint32_t VBlank;
        uint32_t Swap;
        uint32_t Flags;
    };

    // the head of a kernel event object
    struct EventHeader
    {
        uint32_t Type;
        uint32_t SignalState;
    };

    struct ScalePair
    {
        float X;
        float Y;
    };

    // the first token of a vertex shader function, followed by four words per instruction
    struct ShaderFunctionHeader
    {
        uint16_t Type;
        uint16_t Instructions;
    };

    static_assert(sizeof(GuestViewport) == 24);
    static_assert(sizeof(VBlankData) == 12);
    static_assert(sizeof(EventHeader) == 8);
    static_assert(sizeof(ScalePair) == 8);
    static_assert(sizeof(ShaderFunctionHeader) == 4);

} // namespace d3d
