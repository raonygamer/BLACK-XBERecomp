#pragma once

#include <bjit/Memory.hpp>

#include <cstddef>
#include <cstdint>

// DirectSound structures the title shares with its library, as XDK 5849 lays them out.
namespace blackout::dsound::layout
{
    using bjit::Address;

    // PCMWAVEFORMAT: WAVEFORMATEX without its trailing extra size, which the library does not
    // read for the formats it plays.
    struct WaveFormat
    {
        static constexpr std::uint16_t PCM = 1;
        static constexpr std::uint16_t XboxADPCM = 0x69;

        std::uint16_t FormatTag;
        std::uint16_t Channels;
        std::uint32_t SamplesPerSecond;
        std::uint32_t AverageBytesPerSecond;
        std::uint16_t BlockAlign;
        std::uint16_t BitsPerSample;
    };

    // DSBUFFERDESC.
    struct BufferDescription
    {
        std::uint32_t Size;
        std::uint32_t Flags;
        std::uint32_t BufferBytes;
        Address Format;
        Address MixBins;
        std::uint32_t InputMixBin;
    };

    // DSSTREAMDESC.
    struct StreamDescription
    {
        std::uint32_t Flags;
        std::uint32_t MaxAttachedPackets;
        Address Format;
        Address Callback;
        Address Context;
        Address MixBins;
    };

    // DSBCAPS and DSSTREAMCAPS flags the replacement reads.
    struct Caps
    {
        static constexpr std::uint32_t Control3D = 0x10;
        // 3D, a mix-in or an effect-in buffer: these start without headroom.
        static constexpr std::uint32_t NoDefaultHeadroom = 0x382010;
    };

    // XMEDIAPACKET, up to its timestamp, which the library does not read.
    struct MediaPacket
    {
        static constexpr std::uint32_t StatusSuccess = 0;
        static constexpr std::uint32_t StatusPending = 0x8000000A;
        static constexpr std::uint32_t StatusFlushed = 0x80004004;

        Address Buffer;
        std::uint32_t MaxSize;
        Address CompletedSize;
        Address Status;
        // The event to signal, or the context to hand the stream's callback.
        std::uint32_t CompletionEventOrContext;
    };

    // XMEDIAINFO.
    struct MediaInfo
    {
        static constexpr std::uint32_t FixedSampleSize = 0x1;
        static constexpr std::uint32_t FixedPacketAlignment = 0x2;

        std::uint32_t Flags;
        std::uint32_t InputSize;
        std::uint32_t OutputSize;
        std::uint32_t MaxLookahead;
    };

    // DSMIXBINS: the pairs it points at, of DSMIXBINVOLUMEPAIR.
    struct MixBins
    {
        std::uint32_t Count;
        Address Pairs;
    };

    struct MixBinVolumePair
    {
        std::uint32_t MixBin;
        std::int32_t Volume;
    };

    // DSFILTERDESC.
    struct FilterDescription
    {
        std::uint32_t Mode;
        std::uint32_t QCoefficient;
        std::uint32_t Coefficients[4];
    };

    // DS3DBUFFER.
    struct Buffer3D
    {
        std::uint32_t Size;
        float Position[3];
        float Velocity[3];
        std::uint32_t InsideConeAngle;
        std::uint32_t OutsideConeAngle;
        float ConeOrientation[3];
        std::int32_t ConeOutsideVolume;
        float MinDistance;
        float MaxDistance;
        std::uint32_t Mode;
    };

    // DSI3DL2LISTENER: room, room HF, reflections and reverb are integers, the rest floats.
    struct I3DL2Listener
    {
        static constexpr std::uint32_t ValueCount = 12;
        static constexpr std::uint32_t IntegerValues = 1u << 0 | 1u << 1 | 1u << 5 | 1u << 7;

        std::uint32_t Values[ValueCount];
    };

    // DSEFFECTIMAGEDESC, followed by an EffectMap per effect.
    struct EffectImageDescription
    {
        std::uint32_t EffectCount;
        std::uint32_t TotalScratchSize;
    };

    // One effect's memory on the DSP: code, state, Y memory and scratch.
    struct EffectMap
    {
        struct Segment
        {
            Address Data;
            std::uint32_t Size;
        };

        Segment Segments[4];
    };

    // An effects image as the title loads it: its description sits past two runs of
    // dwords whose counts the image holds at 0x804 and 0x80C (XDK 5849's image format).
    struct EffectsImage
    {
        static constexpr std::uint32_t SkipCount0 = 0x804;
        static constexpr std::uint32_t SkipCount1 = 0x80C;
        static constexpr std::uint32_t Description = 0x818;
    };

    // DSOUTPUTLEVELS: peak meters, 16 dwords.
    constexpr std::uint32_t OutputLevelsSize = 0x40;

    // CDirectSoundStream: the title calls a stream through the library's vtables, at the
    // start of the object and at 4 (CDirectSoundStream's destructor 0x218D2B and 0x218D31).
    // The rest of the object is the replacement's own.
    struct Stream
    {
        static constexpr Address MediaObjectVtable = 0x002838A0;
        static constexpr Address SecondVtable = 0x00283890;
        static constexpr std::uint32_t Size = 0x40;

        Address Vtable;
        Address Vtable2;
    };

    static_assert(sizeof(WaveFormat) == 16 && offsetof(WaveFormat, BlockAlign) == 12);
    static_assert(sizeof(BufferDescription) == 24 && offsetof(BufferDescription, MixBins) == 16);
    static_assert(sizeof(StreamDescription) == 24 && offsetof(StreamDescription, MixBins) == 20);
    static_assert(sizeof(MediaPacket) == 20);
    static_assert(sizeof(MediaInfo) == 16);
    static_assert(sizeof(MixBins) == 8 && sizeof(MixBinVolumePair) == 8);
    static_assert(sizeof(FilterDescription) == 24 && offsetof(FilterDescription, Coefficients) == 8);
    static_assert(sizeof(Buffer3D) == 0x40 && offsetof(Buffer3D, MinDistance) == 0x34 && offsetof(Buffer3D, Mode) == 0x3C);
    static_assert(sizeof(I3DL2Listener) == 48);
    static_assert(sizeof(EffectImageDescription) == 8 && sizeof(EffectMap) == 32);
}
