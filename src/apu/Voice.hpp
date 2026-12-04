#pragma once

#include "apu/VoiceFilter.hpp"

#include <bjit/Memory.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

namespace blackout::apu
{
    // The console's audio processor mixes voices into 32 mix bins. Bins 0 to 5 are the
    // speakers in the order front left, front right, centre, low frequency, back left, back
    // right; the rest feed the DSP's effects.
    constexpr std::uint32_t MixBinCount = 32;
    constexpr std::uint32_t MaxVoiceBins = 8;
    constexpr std::uint32_t SpeakerCount = 6;

    enum Speaker : std::uint32_t
    {
        FrontLeft,
        FrontRight,
        Centre,
        LowFrequency,
        BackLeft,
        BackRight
    };

    enum class Encoding : std::uint8_t
    {
        PCM8,
        PCM16,
        // Xbox ADPCM: 64 frames in 36 bytes per channel, the IMA code the hardware decodes.
        XboxADPCM
    };

    struct SampleFormat
    {
        Encoding Coding = Encoding::PCM16;
        std::uint16_t Channels = 1;
        std::uint32_t Rate = 48000;
        // Bytes per frame for PCM.
        std::uint32_t BlockAlign = 2;
    };

    constexpr std::uint32_t ADPCMFrames = 64;
    constexpr std::uint32_t ADPCMBlockBytes = 36;

    // Levels in hundredths of a decibel, as the library takes them, to a gain.
    inline float gainOf(std::int32_t hundredths) noexcept
    {
        return hundredths <= -10000 ? 0.0f : std::pow(10.0f, float(hundredths) / 2000.0f);
    }

    // Title memory a stream voice plays, in the order queued.
    struct Packet
    {
        bjit::Address Data = 0;
        std::uint32_t Size = 0;
    };

    // A voice's levels: rows are its channels, or for a mono 3D voice the two ears and the
    // voice itself.
    constexpr std::uint32_t GainRows = 3;
    constexpr std::uint32_t LeftEar = 0;
    constexpr std::uint32_t RightEar = 1;
    constexpr std::uint32_t DryRow = 2;

    struct Gains
    {
        float Out[GainRows][SpeakerCount] = {};
        // Into the reverb.
        float Send[GainRows] = {};
    };

    // One voice of the audio processor: a buffer it plays or loops, or a stream of packets.
    // It reads its samples from title memory as it plays, as the hardware does.
    struct Voice
    {
        bool Stream = false;
        SampleFormat Format;
        // The rate it plays at, or 0 for the format's own.
        std::uint32_t Frequency = 0;

        // A buffer: the play region in bytes from Data, the loop region in bytes from the
        // play region.
        bjit::Address Data = 0;
        std::uint32_t Bytes = 0;
        std::uint32_t PlayStart = 0;
        std::uint32_t PlayLength = 0;
        std::uint32_t LoopStart = 0;
        std::uint32_t LoopLength = 0;
        bool Playing = false;
        bool Looping = false;

        // A stream: active since it took a packet, until its packets run out. Ending once
        // the title marked a discontinuity, so it goes quiet after the last.
        std::deque<Packet> Packets;
        bool Active = false;
        bool Ending = false;

        bool Paused = false;
        // Held until the next synchronized start.
        bool Synchronized = false;
        // In frames.
        double Position = 0;

        // Levels.
        float Volume = 1;
        float Headroom = 1;
        VoiceFilter Filter;
        std::uint8_t BinCount = 0;
        std::array<std::uint8_t, MaxVoiceBins> Bins{};
        std::array<std::int32_t, MixBinCount> BinVolumes{};

        // 3D.
        bool Is3D = false;
        // DS3DMODE: 0 normal, 1 head relative, 2 disabled.
        std::uint32_t Mode3D = 0;
        float Position3D[3] = {};
        float MinDistance = 1;
        float MaxDistance = 1e9f;
        std::vector<float> RolloffCurve;

        // What the mixer keeps between blocks: the last block's levels, which the next ramps
        // from; a mono 3D voice's interaural delay and recent samples; decoded ADPCM.
        struct State
        {
            static constexpr std::uint32_t EarLength = 64;

            Gains Levels;
            bool HasLevels = false;
            float Delay = 0;
            float Ear[EarLength] = {};
            std::uint32_t EarPosition = 0;
            // The block read last, and the one before it when this mix block decoded both.
            std::int64_t Block = -1;
            std::int64_t SpareBlock = -1;
            bool DecodedThisBlock = false;
            std::uint8_t Slot = 0;
            std::int16_t Decoded[2][(ADPCMFrames + 1) * 8];
        } Mix;

        std::uint32_t framesOf(std::uint32_t bytes) const noexcept
        {
            if (Format.Coding == Encoding::XboxADPCM)
            {
                return bytes / (ADPCMBlockBytes * Format.Channels) * ADPCMFrames;
            }
            return bytes / std::max<std::uint32_t>(Format.BlockAlign, 1);
        }

        std::uint32_t bytesOf(std::uint32_t frames) const noexcept
        {
            if (Format.Coding == Encoding::XboxADPCM)
            {
                return frames / ADPCMFrames * ADPCMBlockBytes * Format.Channels;
            }
            return frames * Format.BlockAlign;
        }

        // The format or the data changed under the voice: forget what was decoded.
        void forgetDecoded() noexcept
        {
            Mix.Block = -1;
            Mix.SpareBlock = -1;
        }

        // A stream goes quiet; once started again it plays unpaused.
        void deactivate() noexcept
        {
            if (Active)
            {
                Active = false;
                Paused = false;
                Ending = false;
            }
        }
    };
}
