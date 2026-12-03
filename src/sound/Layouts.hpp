// DirectSound structures the title shares with the library (XDK 5849)
#pragma once
#include <cstddef>
#include <cstdint>

namespace sound
{

    // XMEDIAPACKET
    struct MediaPacket
    {
        uint32_t Data;
        uint32_t Size;
        uint32_t CompletedPtr;
        uint32_t StatusPtr;
        uint32_t Context;
    };

    // XMEDIAINFO
    struct MediaInfo
    {
        uint32_t Flags;
        uint32_t InputSize;
        uint32_t OutputSize;
        uint32_t MaxLookahead;
    };

    // one memory segment of a downloaded DSP effect
    struct EffectSegment
    {
        uint32_t Data;
        uint32_t Size;
    };

    struct EffectMap
    {
        EffectSegment Segments[4]; // code, state, Y memory, scratch
    };

    // DSEFFECTIMAGEDESC, followed by one EffectMap per effect
    struct EffectImageDesc
    {
        uint32_t Effects;
        uint32_t TotalScratchSize;
    };

    // the x86 near jump an export may consist of
    struct __attribute__((packed)) NearJump
    {
        uint8_t Opcode;
        uint32_t Displacement;
    };

    static_assert(sizeof(MediaPacket) == 20);
    static_assert(sizeof(MediaInfo) == 16);
    static_assert(sizeof(EffectMap) == 32);
    static_assert(sizeof(EffectImageDesc) == 8);
    static_assert(sizeof(NearJump) == 5 && offsetof(NearJump, Displacement) == 1);

} // namespace sound
