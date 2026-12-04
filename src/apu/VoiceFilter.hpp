#pragma once

#include <cstdint>

namespace blackout::apu
{
    // A voice's DLS2 low pass, as the library sets it in the voice processor's FCA and FCB
    // registers: a state variable filter at the mixer's rate.
    class VoiceFilter
    {
    public:
        // DSFILTERDESC modes, the low two bits.
        enum Mode : std::uint32_t
        {
            Bypass = 0,
            DLS2 = 1,
            ParametricEQ = 2,
            // 3D voices; mono 2D voices read it as DLS2 plus parametric EQ.
            I3DL2 = 3
        };

        // Fails for the parametric EQ, which is not reproduced; the filter keeps the last
        // one accepted.
        bool set(std::uint32_t mode, const std::uint32_t coefficients[4], bool is3D, std::uint32_t channels);
        void reset() noexcept;
        // Filters a frame of up to two channels in place.
        void run(float samples[2], std::uint32_t channels) noexcept;

    private:
        struct Channel
        {
            float Frequency = 1;
            float Damping = 1;
            float Low = 0;
            float Band = 0;

            void configure(std::uint32_t cutoff, std::uint32_t resonance) noexcept;
            float run(float input) noexcept;
        };

        // The second coefficient pair is a stereo voice's right channel.
        Channel m_Channels[2];
        bool m_Enabled = false;
    };
}
