// Per voice DLS2 low pass, the filter IDirectSoundBuffer_SetFilter sets in the voice's FCA and FCB registers
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sound
{

    // DSFILTERDESC mode, low two bits
    constexpr uint32_t s_FilterBypass = 0;
    constexpr uint32_t s_FilterDls2 = 1;
    constexpr uint32_t s_FilterPeq = 2;
    constexpr uint32_t s_FilterI3Dl2 = 3; // 3D voices; mono 2D voices read it as DLS2 plus PEQ

    struct FilterChannel
    {
        float Frequency = 1;
        float Damping = 1;
        float Low = 0;
        float Band = 0;

        // only the low word of each coefficient reaches the register
        void configure(uint32_t cutoff, uint32_t resonance)
        {
            float octaves = float(int16_t(cutoff & 0xFFFF)) / 4096.0f;
            Frequency = std::clamp(std::exp2(octaves), 1.0f / 256, 1.0f);
            Damping = std::clamp(float(resonance & 0xFFFF) / 32768.0f, 0.079407f, 1.0f);
        }

        // state variable low pass at the mixer rate
        float run(float input)
        {
            float high = input - Low - Damping * Band;
            Band += Frequency * high;
            Low += Frequency * Band;
            if (std::fabs(Low) < 1e-20f)
                Low = 0; // no denormals on silent voices
            if (std::fabs(Band) < 1e-20f)
                Band = 0;
            return std::clamp(Low, -1.0f, 1.0f);
        }
    };

    struct VoiceFilter
    {
        FilterChannel Channel[2]; // the second coefficient pair is a stereo voice's right channel
        bool Enabled = false;

        // false for PEQ, which keeps the last accepted filter
        bool set(uint32_t mode, const uint32_t coefficients[4], bool is3d, uint32_t channels)
        {
            bool mono_peq = mode == s_FilterI3Dl2 && !is3d && channels == 1;
            if (mode == s_FilterPeq || mono_peq)
                return false;
            bool was_enabled = Enabled;
            Enabled = mode == s_FilterDls2;
            if (Enabled && !was_enabled)
                reset(); // no tail left over from the last time it was on
            Channel[0].configure(coefficients[0], coefficients[1]);
            Channel[1].configure(coefficients[2], coefficients[3]);
            return true;
        }

        void reset()
        {
            for (FilterChannel& c : Channel)
            {
                c.Low = 0;
                c.Band = 0;
            }
        }

        void run(float samples[2], uint32_t channels)
        {
            if (!Enabled)
                return;
            samples[0] = Channel[0].run(samples[0]);
            if (channels == 1)
            {
                samples[1] = samples[0];
                return;
            }
            samples[1] = Channel[1].run(samples[1]);
        }
    };

} // namespace sound
