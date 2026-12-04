#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace blackout::apu
{
    // The XDK's I3DL2 reverb as its DSP program runs it: a 24 kHz core, delays in samples at
    // that rate. The effects images of XDK titles share the same program.
    class Reverb
    {
    public:
        // DSI3DL2LISTENER's twelve values, as floats: room, room HF, room rolloff, decay
        // time, decay HF ratio, reflections, reflections delay, reverb, reverb delay,
        // diffusion, density, HF reference.
        struct Listener
        {
            float Values[12];
        };

        Reverb();

        // A change fades the output out, swaps, then fades back in.
        void set(const Listener& listener);
        // Adds the reverb of send, one sample per 48 kHz frame, to the front and back pairs
        // of out, which holds six-channel frames.
        void run(std::span<const float> send, std::span<float> out);

    private:
        struct Pole
        {
            float A = 0;
            float B = 0;
            float Z = 0;

            float run(float x) noexcept;
        };

        struct Line
        {
            std::vector<float> Samples;
            std::uint32_t Write = 0;

            float at(std::uint32_t delay) const noexcept;
            void put(float x) noexcept;
        };

        struct Parameters
        {
            std::uint32_t Reflections;
            std::uint32_t Taps[4];
            std::uint32_t Inputs[4];
            std::uint32_t Chain[8];
            std::uint32_t Combs[4];
            std::uint32_t Echo;
            float Early[4];
            float Late;
            float Diffusion[8];
            float Rest;
            float Cross;
            Pole InputLowPass;
            Pole ChainLowPass[3];
            Pole LoopLowPass[4];
            Pole EchoLowPass[2];
        };

        static constexpr std::uint32_t s_LineCount = 14;
        static constexpr int s_LineLengths[s_LineCount] = { 6000, 6000, 6000, 6000, 680, 612, 640, 720, 1392, 1684, 2044, 2476, 24000, 24000 };

        static Pole design(int hundredths, int highFrequency, float reference, float rate);
        void frame(float x, float out[4]) noexcept;
        void updateFade() noexcept;

        Line m_Lines[s_LineCount];
        Parameters m_Now{};
        Parameters m_Next{};
        bool m_On = false;
        bool m_Pending = false;
        float m_Fade = 1;
        float m_Held[4] = {};
        std::uint32_t m_Tick = 0;
    };
}
