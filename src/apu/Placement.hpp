#pragma once

#include "apu/Voice.hpp"

namespace blackout::apu
{
    // The listener of 3D voices, in the title's world.
    struct Listener3D
    {
        float Position[3] = {};
        float Front[3] = { 0, 0, 1 };
        float Top[3] = { 0, 1, 0 };
    };

    // Where a 3D voice sits for the library's 3D pass (DSOUND 0x219074): distance attenuation,
    // azimuth, and its shares of the crosstalk pairs.
    struct Placement
    {
        bool On = false;
        float Attenuation = 1;
        // Degrees from straight ahead, positive to the right.
        float Azimuth = 0;
        // The crosstalk front pair, and the back pair, silent on stereo.
        float Front = 1;
        float Back = 0;
    };

    Placement placeVoice(const Voice& voice, const Listener3D& listener, bool surround, bool headphones) noexcept;

    // The interaural delay in samples; above 0 the left ear hears later. BLACK's light HRTF
    // table (DSOUND 0x2233B0) holds it in the last byte of the far ear's filter, one entry
    // every 3 degrees. With speakers behind the listener a sound behind takes the entry of
    // its mirror in front.
    float interauralDelay(float azimuth, bool surround) noexcept;
}
