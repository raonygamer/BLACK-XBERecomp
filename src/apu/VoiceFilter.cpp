#include "apu/VoiceFilter.hpp"

#include <algorithm>
#include <cmath>

namespace blackout::apu
{
    // Only the low word of each coefficient reaches the register.
    void VoiceFilter::Channel::configure(std::uint32_t cutoff, std::uint32_t resonance) noexcept
    {
        const float octaves = float(static_cast<std::int16_t>(cutoff & 0xFFFF)) / 4096.0f;
        Frequency = std::clamp(std::exp2(octaves), 1.0f / 256, 1.0f);
        Damping = std::clamp(float(resonance & 0xFFFF) / 32768.0f, 0.079407f, 1.0f);
    }

    float VoiceFilter::Channel::run(float input) noexcept
    {
        const float high = input - Low - Damping * Band;
        Band += Frequency * high;
        Low += Frequency * Band;
        // No denormals on silent voices.
        if (std::fabs(Low) < 1e-20f)
        {
            Low = 0;
        }
        if (std::fabs(Band) < 1e-20f)
        {
            Band = 0;
        }
        return std::clamp(Low, -1.0f, 1.0f);
    }

    bool VoiceFilter::set(std::uint32_t mode, const std::uint32_t coefficients[4], bool is3D, std::uint32_t channels)
    {
        const bool monoEQ = mode == I3DL2 && !is3D && channels == 1;
        if (mode == ParametricEQ || monoEQ)
        {
            return false;
        }
        const bool wasEnabled = m_Enabled;
        m_Enabled = mode == DLS2;
        if (m_Enabled && !wasEnabled)
        {
            // No tail left from the last time it was on.
            reset();
        }
        m_Channels[0].configure(coefficients[0], coefficients[1]);
        m_Channels[1].configure(coefficients[2], coefficients[3]);
        return true;
    }

    void VoiceFilter::reset() noexcept
    {
        for (Channel& channel : m_Channels)
        {
            channel.Low = 0;
            channel.Band = 0;
        }
    }

    void VoiceFilter::run(float samples[2], std::uint32_t channels) noexcept
    {
        if (!m_Enabled)
        {
            return;
        }
        samples[0] = m_Channels[0].run(samples[0]);
        if (channels == 1)
        {
            samples[1] = samples[0];
            return;
        }
        samples[1] = m_Channels[1].run(samples[1]);
    }
}
