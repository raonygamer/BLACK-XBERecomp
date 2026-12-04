#include "apu/Placement.hpp"

#include <algorithm>
#include <cmath>

namespace blackout::apu
{
    namespace
    {
        constexpr std::uint32_t s_HeadRelative = 1;
        constexpr std::uint32_t s_Disabled = 2;

        // The library's octant estimate (DSOUND 0x21BC01), not atan2: it picks the 3 degree
        // HRTF entry and the interaural delay.
        float azimuthOf(const float d[3], const float front[3], const float right[3]) noexcept
        {
            const float ahead = d[0] * front[0] + d[1] * front[1] + d[2] * front[2];
            const float side = d[0] * right[0] + d[1] * right[1] + d[2] * right[2];
            const float a = std::fabs(ahead);
            const float s = std::fabs(side);
            float degrees = 0;
            if (a > s)
            {
                degrees = 45 * s / a;
            }
            else if (s > 0)
            {
                degrees = 90 - 45 * a / s;
            }
            if (ahead < 0)
            {
                degrees = 180 - degrees;
            }
            return side < 0 ? -degrees : degrees;
        }

        // 1 inside the minimum distance; the rolloff curve's points spread evenly from the
        // minimum to the maximum distance, without one the inverse of distance.
        float attenuationAt(const Voice& voice, float distance) noexcept
        {
            if (distance <= voice.MinDistance)
            {
                return 1.0f;
            }
            const std::vector<float>& curve = voice.RolloffCurve;
            if (curve.empty())
            {
                return voice.MinDistance / std::min(distance, voice.MaxDistance);
            }
            if (voice.MaxDistance <= voice.MinDistance)
            {
                return 1.0f;
            }
            const float at = (std::min(distance, voice.MaxDistance) - voice.MinDistance) / (voice.MaxDistance - voice.MinDistance) * float(curve.size());
            const std::size_t i = std::min(static_cast<std::size_t>(at), curve.size() - 1);
            const float from = i ? curve[i - 1] : 1.0f;
            return from + (curve[i] - from) * (at - float(i));
        }

        // The share for the crosstalk pair behind, by power: none to 45 degrees, half at 90,
        // all from 135, drawn towards half and half within half a unit of the head.
        float backShare(float azimuth, float distance) noexcept
        {
            float back = std::clamp(std::fabs(azimuth) / 90 - 0.5f, 0.0f, 1.0f);
            if (distance < 0.5f)
            {
                back = ((back - 0.5f) * distance + 1) * 0.5f;
            }
            return back;
        }
    }

    Placement placeVoice(const Voice& voice, const Listener3D& listener, bool surround, bool headphones) noexcept
    {
        Placement placement;
        if (!voice.Is3D || voice.Mode3D == s_Disabled)
        {
            return placement;
        }
        placement.On = true;
        const bool relative = voice.Mode3D == s_HeadRelative;
        float d[3] = { voice.Position3D[0], voice.Position3D[1], voice.Position3D[2] };
        if (!relative)
        {
            for (int i = 0; i < 3; i++)
            {
                d[i] -= listener.Position[i];
            }
        }
        const float distance = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        placement.Attenuation = attenuationAt(voice, distance);
        static constexpr float s_HeadFront[3] = { 0, 0, 1 };
        static constexpr float s_HeadRight[3] = { 1, 0, 0 };
        const float* const top = listener.Top;
        const float* const front = listener.Front;
        const float right[3] = { top[1] * front[2] - top[2] * front[1], top[2] * front[0] - top[0] * front[2], top[0] * front[1] - top[1] * front[0] };
        // The library turns sounds on the horizontal plane only.
        const float level[3] = { d[0], 0, d[2] };
        placement.Azimuth = azimuthOf(level, relative ? s_HeadFront : front, relative ? s_HeadRight : right);
        // Surround without headphones splits the crosstalk pairs.
        if (surround && !headphones)
        {
            const float back = backShare(placement.Azimuth, distance);
            placement.Front = std::sqrt(1 - back);
            placement.Back = std::sqrt(back);
        }
        return placement;
    }

    float interauralDelay(float azimuth, bool surround) noexcept
    {
        static constexpr std::uint8_t s_Delay[61] = { 0, 2, 3, 4, 4, 5, 6, 9, 10, 11, 12, 12, 13, 14, 17, 18,
                                                      19, 20, 21, 21, 22, 23, 24, 25, 26, 28, 29, 29, 31, 30, 30, 31,
                                                      30, 28, 27, 28, 27, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15,
                                                      14, 13, 13, 12, 11, 8, 7, 6, 6, 3, 2, 2, 0 };
        if (surround && std::fabs(azimuth) > 90)
        {
            azimuth = std::copysign(180 - std::fabs(azimuth), azimuth);
        }
        if (!(std::fabs(azimuth) <= 180))
        {
            return 0;
        }
        const int degrees = int(std::fabs(azimuth) + 1.5f) / 3 * 3;
        const float delay = s_Delay[degrees / 3];
        return azimuth < 0 ? -delay : delay;
    }
}
