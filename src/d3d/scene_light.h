#pragma once
#include <cmath>

namespace d3d {

// Azimuth is measured from +Z towards +X; elevation is above the XZ plane.
inline void SunDirection(float azimuth, float elevation, float direction[3]) {
    constexpr float radians = 0.01745329251994329577f;
    float az = azimuth * radians, el = elevation * radians;
    direction[0] = std::cos(el) * std::sin(az);
    direction[1] = std::sin(el);
    direction[2] = std::cos(el) * std::cos(az);
}

// Row-vector world-to-view transform, excluding camera translation.
inline bool TransformLightDirection(const float* view, const float world[3], float light[3]) {
    for (int i = 0; i < 3; ++i)
        light[i] = world[0] * view[i] + world[1] * view[4 + i] + world[2] * view[8 + i];
    float length = std::sqrt(light[0] * light[0] + light[1] * light[1] + light[2] * light[2]);
    if (!std::isfinite(length) || length <= 1e-6f) {
        light[0] = light[1] = light[2] = 0;
        return false;
    }
    for (int i = 0; i < 3; ++i) light[i] /= length;
    return true;
}

}  // namespace d3d
