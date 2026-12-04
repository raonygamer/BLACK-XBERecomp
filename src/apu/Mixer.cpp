#include "apu/Mixer.hpp"

#include "apu/ADPCM.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace blackout::apu
{
    namespace
    {
        constexpr std::uint32_t s_MixRate = platform::AudioOutput::Rate;

        // Mix bins 6 to 9 are the crosstalk front left, front right, back left and back right.
        constexpr std::uint32_t s_CrosstalkFrontLeft = 6;
        constexpr std::uint32_t s_CrosstalkFrontRight = 7;
        constexpr std::uint32_t s_CrosstalkBackLeft = 8;
        constexpr std::uint32_t s_CrosstalkBackRight = 9;

        // The speaker each mix bin reaches. Bins 0 to 5 are the speakers, the crosstalk bins
        // join the front and back pairs. BLACK's effects image adds bins 19 to 24 to front
        // left, front right, back left, back right, centre and low frequency (effects 7 to
        // 12), and bins 25 and 13 to 16 to front left, front right, back left, back right
        // and centre inverted (effects 2 to 6), with the filters the title sets at boot
        // through IDirectSound_SetEffectData (0xB8950). Its pan law sends a negative gain
        // to the inverted bins (0x8D480). The rest are effect sends.
        constexpr std::int8_t s_NoSpeaker = -1;
        constexpr std::int8_t s_BinSpeaker[MixBinCount] = {
            FrontLeft, FrontRight, Centre, LowFrequency, BackLeft, BackRight,
            FrontLeft, FrontRight, BackLeft, BackRight,
            s_NoSpeaker, s_NoSpeaker, s_NoSpeaker,
            FrontRight, BackLeft, BackRight, Centre,
            s_NoSpeaker, s_NoSpeaker,
            FrontLeft, FrontRight, BackLeft, BackRight, Centre, LowFrequency,
            FrontLeft,
            s_NoSpeaker, s_NoSpeaker, s_NoSpeaker, s_NoSpeaker, s_NoSpeaker, s_NoSpeaker
        };
        constexpr std::uint32_t s_InvertedBins = 1u << 13 | 1u << 14 | 1u << 15 | 1u << 16 | 1u << 25;
        // BLACK's reverb (effect 16 of its effects image) reads mix bin 11 alone.
        constexpr std::uint32_t s_ReverbBins = 1u << 11;

        // The console's downmix of 5.1 to stereo.
        constexpr float s_CentreFold = 0.707f;
        constexpr float s_BackFold = 0.707f;

        // A 3D voice's level in a bin (DSOUND 0x21E94D): the crosstalk pairs take their
        // shares, every bin the distance attenuation. Left and right come from the HRTF.
        float binScale(const Placement& placement, std::uint32_t bin) noexcept
        {
            if (!placement.On)
            {
                return 1.0f;
            }
            if (bin == s_CrosstalkFrontLeft || bin == s_CrosstalkFrontRight)
            {
                return placement.Attenuation * placement.Front;
            }
            if (bin == s_CrosstalkBackLeft || bin == s_CrosstalkBackRight)
            {
                return placement.Attenuation * placement.Back;
            }
            return placement.Attenuation;
        }

        // The row of a voice channel's level. A mono 3D voice leaves the HRTF as two ears: the
        // left ear feeds the left crosstalk bins, the right ear the right ones; every other
        // bin hears the voice as it is.
        std::uint32_t rowOf(const Placement& placement, const Voice& voice, std::uint32_t channel, std::uint32_t bin) noexcept
        {
            if (!placement.On || voice.Format.Channels != 1)
            {
                return channel;
            }
            if (bin == s_CrosstalkFrontLeft || bin == s_CrosstalkBackLeft)
            {
                return LeftEar;
            }
            if (bin == s_CrosstalkFrontRight || bin == s_CrosstalkBackRight)
            {
                return RightEar;
            }
            return DryRow;
        }

        // Bins that reach one speaker add up, as the voice processor and the effects add
        // into the bins.
        void placeBin(std::uint32_t bin, float gain, float* row) noexcept
        {
            const bool inverted = (s_InvertedBins >> bin & 1) != 0;
            row[s_BinSpeaker[bin]] += inverted ? -gain : gain;
        }

        void pushEar(Voice::State& state, float x) noexcept
        {
            state.Ear[state.EarPosition % Voice::State::EarLength] = x;
            state.EarPosition++;
        }

        // The ear further from the sound reads the voice's recent samples later.
        float earAt(const Voice::State& state, float delay) noexcept
        {
            const float back = std::max(delay, 0.0f);
            const auto whole = static_cast<std::uint32_t>(back);
            const float part = back - float(whole);
            const float now = state.Ear[(state.EarPosition - 1 - whole) % Voice::State::EarLength];
            const float before = state.Ear[(state.EarPosition - 2 - whole) % Voice::State::EarLength];
            return now + (before - now) * part;
        }
    }

    Mixer::Mixer()
    {
        // Every bin but the last starts a step down.
        m_BinHeadroom.fill(1);
        m_BinHeadroom[MixBinCount - 1] = 0;
    }

    Voice& Mixer::addVoice(VoiceID id)
    {
        auto& voice = m_Voices[id];
        voice = std::make_unique<Voice>();
        return *voice;
    }

    void Mixer::removeVoice(VoiceID id)
    {
        m_Voices.erase(id);
    }

    Voice* Mixer::findVoice(VoiceID id)
    {
        const auto found = m_Voices.find(id);
        return found == m_Voices.end() ? nullptr : found->second.get();
    }

    void Mixer::startSynchronized()
    {
        for (auto& [id, voice] : m_Voices)
        {
            voice->Synchronized = false;
        }
    }

    void Mixer::setBinHeadroom(std::uint32_t bin, std::uint32_t steps) noexcept
    {
        if (bin < MixBinCount)
        {
            m_BinHeadroom[bin] = static_cast<std::uint8_t>(steps & 7);
        }
    }

    // The gain of each row on each speaker and into the reverb. A hardware voice holds two
    // channels and owns a run of bins, which alternate between them.
    Gains Mixer::levelsOf(const Voice& voice, const Placement& placement) const
    {
        static constexpr std::uint8_t s_FrontPair[2] = { 0, 1 };
        const std::uint8_t* const bins = voice.BinCount ? voice.Bins.data() : s_FrontPair;
        const std::uint32_t count = voice.BinCount ? voice.BinCount : 2;
        const std::uint32_t channels = std::max<std::uint32_t>(voice.Format.Channels, 1);
        const std::uint32_t hardwareVoices = (channels - 1) / 2 + 1;
        const std::uint32_t perVoice = std::max<std::uint32_t>(count / hardwareVoices, 2);
        const std::uint32_t step = channels == 1 ? 1 : 2;
        // Muted speaker bins do not count: such a voice is heard through its effect send.
        bool speakers = false;
        for (std::uint32_t slot = 0; slot < count; slot++)
        {
            const std::uint32_t bin = bins[slot];
            const std::int8_t speaker = s_BinSpeaker[bin];
            speakers |= speaker != s_NoSpeaker && speaker != LowFrequency && voice.BinVolumes[bin] > -10000;
        }
        Gains gains;
        for (std::uint32_t channel = 0; channel < channels && channel < 2; channel++)
        {
            for (std::uint32_t slot = channel; slot < perVoice && slot < count; slot += step)
            {
                const std::uint32_t bin = bins[slot];
                const float gain = gainOf(voice.BinVolumes[bin]) * voice.Volume * voice.Headroom * binScale(placement, bin);
                const std::uint32_t row = rowOf(placement, voice, channel, bin);
                if (s_ReverbBins >> bin & 1)
                {
                    gains.Send[row] += std::ldexp(gain, -m_BinHeadroom[bin]);
                    continue;
                }
                if (speakers && s_BinSpeaker[bin] == s_NoSpeaker)
                {
                    continue; // Another effect's send.
                }
                float* const out = gains.Out[row];
                if (speakers)
                {
                    placeBin(bin, gain, out);
                    continue;
                }
                // A voice with no speaker bin plays on the front pair.
                out[FrontLeft] = std::max(out[FrontLeft], gain);
                out[FrontRight] = std::max(out[FrontRight], gain);
            }
        }
        // A sound placed at NaN goes silent alone; its NaN gain would silence the whole mix.
        for (std::uint32_t row = 0; row < GainRows; row++)
        {
            for (float& out : gains.Out[row])
            {
                if (!std::isfinite(out))
                {
                    out = 0;
                }
            }
            if (!std::isfinite(gains.Send[row]))
            {
                gains.Send[row] = 0;
            }
        }
        return gains;
    }

    // The decoded ADPCM block at title address block. A frame between two blocks reads
    // both, so the one before stays too.
    const std::int16_t* Mixer::decodedBlock(Voice& voice, std::int64_t block)
    {
        Voice::State& state = voice.Mix;
        if (block == state.Block)
        {
            return state.Decoded[state.Slot];
        }
        const std::int64_t before = state.DecodedThisBlock ? state.Block : -1;
        if (block != state.SpareBlock)
        {
            const std::uint32_t channels = std::min<std::uint32_t>(voice.Format.Channels, 8);
            decodeADPCMBlock(bjit::toPointer<const std::uint8_t>(static_cast<bjit::Address>(block)), channels, state.Decoded[state.Slot ^ 1]);
        }
        state.SpareBlock = before;
        state.Block = block;
        state.Slot ^= 1;
        state.DecodedThisBlock = true;
        return state.Decoded[state.Slot];
    }

    float Mixer::sample(Voice& voice, bjit::Address data, std::uint32_t frame, std::uint32_t channel)
    {
        const SampleFormat& format = voice.Format;
        channel = std::min<std::uint32_t>(channel, format.Channels - 1);
        switch (format.Coding)
        {
        case Encoding::XboxADPCM: {
            const std::int64_t block = std::int64_t(data) + std::int64_t(frame / ADPCMFrames) * ADPCMBlockBytes * format.Channels;
            return float(decodedBlock(voice, block)[(frame % ADPCMFrames) * format.Channels + channel]) / 32768.0f;
        }
        case Encoding::PCM8:
            return float(bjit::load<std::uint8_t>(data + frame * format.BlockAlign + channel) - 128) / 128.0f;
        case Encoding::PCM16:
            break;
        }
        return float(bjit::load<std::int16_t>(data + frame * format.BlockAlign + channel * 2)) / 32768.0f;
    }

    // The stream's two channels at its position, between this frame and the next. Packets
    // finished on the way are played; false once it has run dry.
    bool Mixer::streamFrame(VoiceID id, Voice& voice, float samples[2])
    {
        auto frame = static_cast<std::uint32_t>(voice.Position);
        while (!voice.Packets.empty() && frame >= voice.framesOf(voice.Packets.front().Size))
        {
            voice.Position -= voice.framesOf(voice.Packets.front().Size);
            voice.Packets.pop_front();
            if (m_PacketListener)
            {
                m_PacketListener->packetPlayed(id);
            }
            frame = static_cast<std::uint32_t>(voice.Position);
        }
        if (voice.Packets.empty())
        {
            voice.Position = 0;
            if (voice.Ending)
            {
                voice.deactivate();
            }
            return false;
        }
        const Packet& packet = voice.Packets.front();
        const float t = float(voice.Position - frame);
        const std::uint32_t channels = std::min<std::uint32_t>(voice.Format.Channels, 2);
        for (std::uint32_t channel = 0; channel < channels; channel++)
        {
            const float now = sample(voice, packet.Data, frame, channel);
            float next = now;
            if (frame + 1 < voice.framesOf(packet.Size))
            {
                next = sample(voice, packet.Data, frame + 1, channel);
            }
            else if (voice.Packets.size() > 1)
            {
                next = sample(voice, voice.Packets[1].Data, 0, channel);
            }
            samples[channel] = now + (next - now) * t;
        }
        if (channels == 1)
        {
            samples[1] = samples[0];
        }
        return true;
    }

    // The buffer's two channels at its position, looping or stopping at the end of its
    // region; false once stopped.
    bool Mixer::bufferFrame(Voice& voice, const Region& region, float samples[2])
    {
        auto frame = static_cast<std::uint32_t>(voice.Position);
        if (frame >= region.End)
        {
            if (!voice.Looping || region.End <= region.Start)
            {
                voice.Playing = false;
                voice.Position = 0;
                return false;
            }
            voice.Position = region.Start + std::fmod(voice.Position - region.Start, double(region.End - region.Start));
            frame = static_cast<std::uint32_t>(voice.Position);
        }
        if (!voice.Data)
        {
            return false;
        }
        const bjit::Address base = voice.Data + voice.PlayStart;
        // The frame after the last is the loop's start, or the last again.
        std::uint32_t next = frame;
        if (frame + 1 < region.End)
        {
            next = frame + 1;
        }
        else if (voice.Looping)
        {
            next = region.Start;
        }
        const float t = float(voice.Position - frame);
        const std::uint32_t channels = std::min<std::uint32_t>(voice.Format.Channels, 2);
        for (std::uint32_t channel = 0; channel < channels; channel++)
        {
            const float now = sample(voice, base, frame, channel);
            samples[channel] = now + (sample(voice, base, next, channel) - now) * t;
        }
        if (channels == 1)
        {
            samples[1] = samples[0];
        }
        return true;
    }

    void Mixer::mixVoice(VoiceID id, Voice& voice, float* out, float* send, std::uint32_t frames)
    {
        Voice::State& state = voice.Mix;
        const Placement placement = placeVoice(voice, m_Listener, m_Surround, m_Headphones);
        const Gains gains = levelsOf(voice, placement);
        const bool ears = placement.On && voice.Format.Channels == 1;
        const float delay = interauralDelay(placement.Azimuth, m_Surround);
        // 3D levels follow the listener once a title frame; ramped across the block, so that
        // a fast turn does not click.
        if (!state.HasLevels)
        {
            state.Levels = gains;
            state.Delay = delay;
            state.HasLevels = true;
        }
        const float delayStep = (delay - state.Delay) / float(frames);
        // A level that is zero at both ends of its ramp only ever adds zero: leave it out.
        Lanes lanes;
        for (std::uint32_t row = 0; row < GainRows; row++)
        {
            for (std::uint32_t o = 0; o < SpeakerCount; o++)
            {
                const float from = state.Levels.Out[row][o];
                const float step = (gains.Out[row][o] - from) / float(frames);
                if (from != 0 || step != 0)
                {
                    lanes.Out[lanes.OutCount++] = { row, o, from, step };
                }
            }
            const float from = state.Levels.Send[row];
            const float step = (gains.Send[row] - from) / float(frames);
            if (from != 0 || step != 0)
            {
                lanes.Send[lanes.SendCount++] = { row, 0, from, step };
            }
        }
        Region region{};
        if (!voice.Stream)
        {
            region.Start = voice.Looping ? voice.framesOf(voice.LoopStart) : 0;
            region.End = voice.framesOf(voice.Looping ? voice.LoopStart + voice.LoopLength : voice.PlayLength);
        }
        const double pitch = double(voice.Frequency ? voice.Frequency : voice.Format.Rate) / s_MixRate;
        // The title may have rewritten sample memory since the last block: a block left
        // behind is decoded again.
        state.SpareBlock = -1;
        state.DecodedThisBlock = false;
        for (std::uint32_t i = 0; i < frames; i++)
        {
            float samples[GainRows] = {};
            if (!(voice.Stream ? streamFrame(id, voice, samples) : bufferFrame(voice, region, samples)))
            {
                break;
            }
            // Before the ears, the bins and the reverb send, as the voice processor does.
            voice.Filter.run(samples, voice.Format.Channels);
            samples[DryRow] = samples[0];
            if (ears)
            {
                state.Delay += delayStep;
                pushEar(state, samples[0]);
                samples[LeftEar] = earAt(state, state.Delay);
                samples[RightEar] = earAt(state, -state.Delay);
            }
            float* const frame = out + std::size_t(i) * SpeakerCount;
            for (std::uint32_t k = 0; k < lanes.OutCount; k++)
            {
                Lane& lane = lanes.Out[k];
                lane.Gain += lane.Step;
                frame[lane.Out] += samples[lane.Row] * lane.Gain;
            }
            for (std::uint32_t k = 0; k < lanes.SendCount; k++)
            {
                Lane& lane = lanes.Send[k];
                lane.Gain += lane.Step;
                send[i] += samples[lane.Row] * lane.Gain;
            }
            voice.Position += pitch;
        }
        state.Levels = gains;
        state.Delay = delay;
    }

    void Mixer::render(std::span<float> frames, std::uint32_t channels)
    {
        const std::size_t count = frames.size() / channels;
        if (m_Mix.size() < count * SpeakerCount)
        {
            m_Mix.resize(count * SpeakerCount);
            m_Send.resize(count);
        }
        std::fill_n(m_Mix.begin(), count * SpeakerCount, 0.0f);
        std::fill_n(m_Send.begin(), count, 0.0f);
        {
            std::scoped_lock lock(m_Mutex);
            for (auto& [id, voice] : m_Voices)
            {
                if (voice->Paused || voice->Synchronized || (!voice->Stream && !voice->Playing))
                {
                    continue;
                }
                mixVoice(id, *voice, m_Mix.data(), m_Send.data(), static_cast<std::uint32_t>(count));
            }
            m_Reverb.run(std::span(m_Send.data(), count), std::span(m_Mix.data(), count * SpeakerCount));
        }
        // The output clips once, after the speakers are summed.
        for (std::size_t i = 0; i < count; i++)
        {
            const float* const mix = m_Mix.data() + i * SpeakerCount;
            float* const out = frames.data() + i * channels;
            if (channels >= SpeakerCount)
            {
                for (std::uint32_t c = 0; c < channels; c++)
                {
                    out[c] = c < SpeakerCount ? std::clamp(mix[c], -1.0f, 1.0f) : 0.0f;
                }
                continue;
            }
            const float left = mix[FrontLeft] + s_CentreFold * mix[Centre] + s_BackFold * mix[BackLeft];
            const float right = mix[FrontRight] + s_CentreFold * mix[Centre] + s_BackFold * mix[BackRight];
            out[0] = std::clamp(left, -1.0f, 1.0f);
            if (channels > 1)
            {
                out[1] = std::clamp(right, -1.0f, 1.0f);
            }
        }
    }
}
