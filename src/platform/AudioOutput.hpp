#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <thread>
#include <vector>

struct SDL_AudioStream;

namespace blackout::platform
{
    // What an AudioOutput plays: interleaved float frames, in the channel order front left,
    // front right, centre, low frequency, back left, back right, cut to the output's channels.
    class AudioSource
    {
    public:
        // Fills frames, which holds a whole number of frames of channels each. Runs on the
        // output's own thread.
        virtual void render(std::span<float> frames, std::uint32_t channels) = 0;

    protected:
        ~AudioSource() = default;
    };

    // The host's audio output: the default playback device, through SDL3. Where there is no
    // device it renders the source at the same pace and discards it, so that whatever waits
    // on the source still advances.
    class AudioOutput
    {
    public:
        static constexpr std::uint32_t Rate = 48000;

        // Starts pulling from source at once; source must outlive the output.
        static std::unique_ptr<AudioOutput> open(AudioSource& source);

        ~AudioOutput();
        AudioOutput(const AudioOutput&) = delete;
        AudioOutput& operator=(const AudioOutput&) = delete;

        // 6 where the device has 5.1 speakers, otherwise 2.
        std::uint32_t channels() const noexcept
        {
            return m_Channels;
        }

        bool audible() const noexcept
        {
            return m_Stream != nullptr;
        }

    private:
        AudioOutput(AudioSource& source, std::uint32_t channels) noexcept;
        bool openDevice();
        void runSilently(std::stop_token stop);
        void pull(SDL_AudioStream* stream, int bytes);

        AudioSource& m_Source;
        std::uint32_t m_Channels;
        SDL_AudioStream* m_Stream = nullptr;
        std::vector<float> m_Frames;
        std::jthread m_SilentThread;
    };
}
