// DirectSound (XDK 5849) on a host software mixer. Buffers and streams are read from guest memory as they play.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

#include "audio/Output.hpp"
#include "sound/Filter.hpp"
#include "sound/Reverb.hpp"
#include "xdk/hle.h"

namespace sound
{
    using namespace kernel;

    // WAVEFORMATEX tags the mixer reads
    constexpr uint16_t s_FormatPCM = 1;
    constexpr uint16_t s_FormatXboxAdpcm = 0x69;
    // an Xbox ADPCM block holds 64 played frames in 36 bytes per channel
    constexpr uint32_t s_AdpcmFrames = 64;
    constexpr uint32_t s_AdpcmBlockBytes = 36;

    // XMEDIAPACKET as the title queued it
    struct Packet
    {
        uint32_t Data;
        uint32_t Size;
        uint32_t CompletedPtr;
        uint32_t StatusPtr;
        uint32_t Context;
        uint32_t Used = 0;
    };

    constexpr uint32_t s_EarLength = 64; // past the longest interaural delay, 31 samples
    // a voice's levels: rows are its channels, or for a mono 3D voice the two ears and the voice itself
    constexpr uint32_t s_Rows = 3;
    constexpr uint32_t s_LeftEar = 0;
    constexpr uint32_t s_RightEar = 1;
    constexpr uint32_t s_Dry = 2;
    constexpr uint32_t s_Outs = audio::s_Channels; // the speakers, in audio::Speaker order

    // levels of a voice's rows on the host outputs
    struct Gains
    {
        float Out[s_Rows][s_Outs] = {};
        float Send[s_Rows] = {}; // into the reverb
    };

    struct Voice
    {
        uint32_t Obj = 0;
        bool Stream = false;
        int Refs = 1;
        // format
        uint16_t Tag = s_FormatPCM;
        uint16_t Channels = 1;
        uint16_t Bits = 16;
        uint16_t Align = 2;
        uint32_t Rate = 48000;
        // buffer
        // play region in bytes from data, loop region in bytes from the play region
        uint32_t Data = 0;
        uint32_t Bytes = 0;
        uint32_t LoopStart = 0;
        uint32_t LoopLen = 0;
        uint32_t PlayStart = 0;
        uint32_t PlayLen = 0;
        uint32_t Owned = 0; // the buffer's own memory, made with it: freed by SetBufferData and Release
        bool Playing = false;
        bool Looping = false;
        bool Paused = false;
        // stream: took a packet since it went quiet, quiet again once they run out
        bool Active = false;
        bool Ending = false;
        bool Sync = false; // held until IDirectSound_SynchPlayback
        double Pos = 0;    // frames
        uint32_t Freq = 0;
        // stream
        uint32_t MaxPackets = 1;
        uint32_t Callback = 0;
        uint32_t Context = 0;
        std::deque<Packet> Packets;
        // levels
        float Volume = 1;
        float Headroom = 1;
        VoiceFilter Filter;
        uint8_t Nbins = 0;
        uint8_t Bin[8] = {};
        int32_t BinMb[32] = {};   // by mix bin
        std::vector<float> Curve; // rolloff
        bool Is3D = false;
        uint32_t Mode = 0; // DS3DMODE: 1 head relative, 2 disabled
        float P[3] = {};
        float MinDist = 1;
        float MaxDist = 1e9f;
        Gains Gain; // the last block's levels, the next block ramps from them
        bool HasGain = false;
        // a mono 3D voice's interaural delay in samples and its recent samples
        float Itd = 0;
        float Ear[s_EarLength] = {};
        uint32_t EarPos = 0;
        // ADPCM block cache: the block read last, and the block read before it when this mix block decoded that one
        int64_t Block = -1;
        int64_t SpareBlock = -1;
        bool BlockDecodedNow = false; // this mix block decoded block
        uint8_t Slot = 0;             // decoded[slot] holds block
        int16_t Decoded[2][65 * 8];
    };

    // a 3D voice as the library's 3D pass sees it
    struct Place
    {
        bool On = false;
        float Att = 1;
        float Azimuth = 0;
        float Front = 1; // crosstalk front pair
        float Back = 0;  // crosstalk back pair, silent on a stereo console
    };

    struct Done
    {
        uint32_t Voice;
        uint32_t Callback;
        uint32_t Context;
        uint32_t PacketContext;
        uint32_t Status;
    };

    inline std::recursive_mutex Lock;
    inline std::map<uint32_t, Voice> Voices;
    inline float Listener[3] = {};
    inline float Front[3] = { 0, 0, 1 };
    inline float Top[3] = { 0, 1, 0 };
    // Completed packets' callbacks, run as the XDK runs them: in DirectSoundDoWork on the title's thread, so they never
    // overlap the title's own stream code. A stream flushed or released runs its own at once, before it is gone.
    inline std::deque<Done> PendingCompletions;
    inline std::condition_variable_any DoneCv;
    inline std::atomic<int64_t> Pumped{ 0 }; // the last DirectSoundDoWork, steady ms
    inline bool Started = false;
    inline uint32_t Ds = 0;
    inline bool Headphones = false; // IDirectSound_EnableHeadphones
    // BkXboxFx.bin's reverb (effect 16) reads its input from mix bin 11 alone
    constexpr uint32_t s_Sends = 1u << 11;
    // IDirectSound_SetMixBinHeadroom, a step halves the bin
    inline uint8_t BinHeadroom[32] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                       1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0 };

    inline float db(int32_t hundredths)
    {
        return hundredths <= -10000 ? 0.0f : std::pow(10.0f, hundredths / 2000.0f);
    }

    inline uint32_t framesOf(const Voice& v, uint32_t bytes)
    {
        if (v.Tag == s_FormatXboxAdpcm)
            return bytes / (s_AdpcmBlockBytes * v.Channels) * s_AdpcmFrames;
        return bytes / std::max<uint32_t>(v.Align, 1);
    }

    inline uint32_t bytesOf(const Voice& v, uint32_t frames)
    {
        if (v.Tag == s_FormatXboxAdpcm)
            return frames / s_AdpcmFrames * s_AdpcmBlockBytes * v.Channels;
        return frames * v.Align;
    }

    constexpr uint32_t s_Caps3D = 0x10;           // DSBCAPS_CTRL3D
    constexpr uint32_t s_ErrorFail = 0x80004005u; // E_FAIL

    // a stream goes quiet: a started one loses its pause
    inline void deactivate(Voice& v)
    {
        if (v.Active)
            v.Active = v.Paused = v.Ending = false;
    }

    inline Voice* find(uint32_t obj)
    {
        auto it = Voices.find(obj);
        return it == Voices.end() ? nullptr : &it->second;
    }

    inline float f32(uint32_t v)
    {
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }

    void start();
    void complete(Voice& v, Packet& pk, uint32_t status);
    void run(X86Context& ctx, const std::vector<Done>& done);
    int64_t nowMs();
    void readFormat(Voice& v, uint32_t wfx);
    uint32_t setFilter(Voice& v, uint32_t desc);
    void setBins(Voice& v, uint32_t mixbins);
    void setBinVolumes(Voice& v, uint32_t mixbins);
    float defaultHeadroom(uint32_t flags);

} // namespace sound
