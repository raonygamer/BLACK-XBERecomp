#include "platform/AudioOutput.hpp"

#include "Log.hpp"
#include "platform/SDLSession.hpp"

#include <SDL3/SDL.h>

#include <chrono>

namespace blackout::platform
{
    namespace
    {
        constexpr std::uint32_t s_StereoChannels = 2;
        constexpr std::uint32_t s_SurroundChannels = 6;
        // About 10 ms a block: low latency for the title's sound without waking too often.
        constexpr std::uint32_t s_BlockFrames = 480;
    }

    std::unique_ptr<AudioOutput> AudioOutput::open(AudioSource& source)
    {
        std::uint32_t channels = s_StereoChannels;
        const bool initialized = SDL_InitSubSystem(SDL_INIT_AUDIO);
        if (initialized)
        {
            SDL_AudioSpec spec{};
            if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr) && spec.channels >= static_cast<int>(s_SurroundChannels))
            {
                channels = s_SurroundChannels;
            }
        }
        std::unique_ptr<AudioOutput> output(new AudioOutput(source, channels));
        if (initialized && output->openDevice())
        {
            logLine("audio: {} on {}", channels == s_SurroundChannels ? "5.1" : "stereo", SDL_GetCurrentAudioDriver());
            return output;
        }
        logLine("audio: no output device{}{}; playing silently", initialized ? ": " : "", initialized ? SDL_GetError() : "");
        if (initialized)
        {
            quitSubsystem(SDL_INIT_AUDIO);
        }
        output->m_Frames.resize(std::size_t(s_BlockFrames) * output->m_Channels);
        output->m_SilentThread = std::jthread([output = output.get()](std::stop_token stop)
        {
            output->runSilently(stop);
        });
        return output;
    }

    AudioOutput::AudioOutput(AudioSource& source, std::uint32_t channels) noexcept :
        m_Source(source),
        m_Channels(channels)
    {
    }

    AudioOutput::~AudioOutput()
    {
        if (m_Stream)
        {
            SDL_DestroyAudioStream(m_Stream);
            quitSubsystem(SDL_INIT_AUDIO);
        }
        // The silent thread stops as the jthread goes.
    }

    bool AudioOutput::openDevice()
    {
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "480");
        const SDL_AudioSpec spec{ SDL_AUDIO_F32, static_cast<int>(m_Channels), static_cast<int>(Rate) };
        // Room for a large device block, so that the callback does not allocate.
        m_Frames.resize(std::size_t(s_BlockFrames) * 8 * m_Channels);
        m_Stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, [](void* output, SDL_AudioStream* stream, int additional, int)
        {
            static_cast<AudioOutput*>(output)->pull(stream, additional);
        }, this);
        if (!m_Stream)
        {
            return false;
        }
        if (!SDL_ResumeAudioStreamDevice(m_Stream))
        {
            SDL_DestroyAudioStream(m_Stream);
            m_Stream = nullptr;
            return false;
        }
        return true;
    }

    void AudioOutput::pull(SDL_AudioStream* stream, int bytes)
    {
        const std::size_t frameBytes = sizeof(float) * m_Channels;
        std::size_t frames = (static_cast<std::size_t>(bytes) + frameBytes - 1) / frameBytes;
        while (frames > 0)
        {
            const std::size_t block = std::min(frames, m_Frames.size() / m_Channels);
            const std::span<float> samples(m_Frames.data(), block * m_Channels);
            m_Source.render(samples, m_Channels);
            SDL_PutAudioStreamData(stream, samples.data(), static_cast<int>(samples.size_bytes()));
            frames -= block;
        }
    }

    void AudioOutput::runSilently(std::stop_token stop)
    {
        using Clock = std::chrono::steady_clock;
        const auto block = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(s_BlockFrames) / Rate));
        auto next = Clock::now();
        while (!stop.stop_requested())
        {
            m_Source.render(m_Frames, m_Channels);
            next += block;
            std::this_thread::sleep_until(next);
        }
    }
}
