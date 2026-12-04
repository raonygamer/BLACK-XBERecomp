#pragma once

#include "apu/Placement.hpp"
#include "apu/Reverb.hpp"
#include "apu/Voice.hpp"
#include "platform/AudioOutput.hpp"

#include <array>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace blackout::apu
{
    // Names a voice; the library replacement uses the title object it stands for.
    using VoiceID = std::uint32_t;

    // Hears of the packets stream voices finish, in the order queued, on the output's
    // thread with the mixer's lock held.
    class PacketListener
    {
    public:
        virtual void packetPlayed(VoiceID voice) = 0;

    protected:
        ~PacketListener() = default;
    };

    // The console's audio processor as BLACK uses it: voices mixed into mix bins, the bins
    // to speakers, and the DSP's I3DL2 reverb on its send. Mixes 5.1 and folds it to stereo
    // for a stereo output, as the console's downmix does.
    //
    // Voices and the mixer's settings change under the lock, which the output's thread takes
    // for each block it mixes; the functions below that take no lock themselves need it held.
    class Mixer final : public platform::AudioSource
    {
    public:
        Mixer();

        [[nodiscard]] std::unique_lock<std::mutex> lock()
        {
            return std::unique_lock(m_Mutex);
        }

        void setPacketListener(PacketListener* listener) noexcept
        {
            m_PacketListener = listener;
        }

        // Whether the output has speakers behind the listener, which 3D voices pan to.
        void setSurround(bool surround) noexcept
        {
            m_Surround = surround;
        }

        bool surround() const noexcept
        {
            return m_Surround;
        }

        Voice& addVoice(VoiceID id);
        void removeVoice(VoiceID id);
        Voice* findVoice(VoiceID id);
        // Starts every voice held for a synchronized start.
        void startSynchronized();

        Listener3D& listener() noexcept
        {
            return m_Listener;
        }

        void setHeadphones(bool headphones) noexcept
        {
            m_Headphones = headphones;
        }

        // Each step halves what reaches the bin.
        void setBinHeadroom(std::uint32_t bin, std::uint32_t steps) noexcept;

        void setReverb(const Reverb::Listener& listener)
        {
            m_Reverb.set(listener);
        }

        void render(std::span<float> frames, std::uint32_t channels) override;

    private:
        // A voice's level on one output, or on the reverb send, ramped across the block.
        struct Lane
        {
            std::uint32_t Row;
            std::uint32_t Out;
            float Gain;
            float Step;
        };

        struct Lanes
        {
            Lane Out[GainRows * SpeakerCount];
            std::uint32_t OutCount = 0;
            Lane Send[GainRows];
            std::uint32_t SendCount = 0;
        };

        struct Region
        {
            std::uint32_t Start;
            std::uint32_t End;
        };

        Gains levelsOf(const Voice& voice, const Placement& placement) const;
        void mixVoice(VoiceID id, Voice& voice, float* out, float* send, std::uint32_t frames);
        bool streamFrame(VoiceID id, Voice& voice, float samples[2]);
        bool bufferFrame(Voice& voice, const Region& region, float samples[2]);
        float sample(Voice& voice, bjit::Address data, std::uint32_t frame, std::uint32_t channel);
        const std::int16_t* decodedBlock(Voice& voice, std::int64_t block);

        std::mutex m_Mutex;
        std::unordered_map<VoiceID, std::unique_ptr<Voice>> m_Voices;
        PacketListener* m_PacketListener = nullptr;
        Listener3D m_Listener;
        Reverb m_Reverb;
        std::array<std::uint8_t, MixBinCount> m_BinHeadroom{};
        bool m_Surround = false;
        bool m_Headphones = false;
        std::vector<float> m_Mix;
        std::vector<float> m_Send;
    };
}
