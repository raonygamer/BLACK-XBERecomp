#include <array>
#include <cmath>
#include <cstdio>
#include <limits>

#include "d3d/scene_light.h"

bool Near(float a, float b) { return std::abs(a - b) < 1e-6f; }

int main() {
    float sun[3];
    d3d::SunDirection(0, 0, sun);
    if (!Near(sun[0], 0) || !Near(sun[1], 0) || !Near(sun[2], 1)) return 8;
    d3d::SunDirection(90, 0, sun);
    if (!Near(sun[0], 1) || !Near(sun[1], 0) || !Near(sun[2], 0)) return 9;
    d3d::SunDirection(0, 90, sun);
    if (!Near(sun[0], 0) || !Near(sun[1], 1) || !Near(sun[2], 0)) return 10;
    d3d::SunDirection(-141.34f, 51.325f, sun);
    const float original[3] = {-0.4f, 0.8f, -0.5f};
    for (int i = 0; i < 3; ++i)
        if (std::abs(sun[i] - original[i] / std::sqrt(1.05f)) > 2e-5f) return 11;
    const float world[3] = {0, 0, 1};
    std::array<float, 16> view = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float light[3];
    if (!d3d::TransformLightDirection(view.data(), world, light) ||
        !Near(light[0], 0) || !Near(light[1], 0) || !Near(light[2], 1)) return 1;

    // Rotating the view 90 degrees moves the world light into view +X, rather
    // than leaving it stuck to the camera's +Z direction.
    view = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1};
    if (!d3d::TransformLightDirection(view.data(), world, light) ||
        !Near(light[0], 1) || !Near(light[1], 0) || !Near(light[2], 0)) return 2;
    view[12] = 123;
    view[13] = -456;
    view[14] = 789;
    if (!d3d::TransformLightDirection(view.data(), world, light) ||
        !Near(light[0], 1) || !Near(light[1], 0) || !Near(light[2], 0)) return 3;

    // The angle between a world surface normal and the light must remain the
    // same after both move into camera space.
    const float diagonal[3] = {-0.4f, 0.8f, -0.5f};
    const float normal[3] = {0, 0, 1};
    float view_normal[3];
    if (!d3d::TransformLightDirection(view.data(), diagonal, light) ||
        !d3d::TransformLightDirection(view.data(), normal, view_normal)) return 4;
    float dot = light[0] * view_normal[0] + light[1] * view_normal[1] + light[2] * view_normal[2];
    if (!Near(dot, -0.5f / std::sqrt(1.05f))) return 5;

    view.fill(0);
    if (d3d::TransformLightDirection(view.data(), world, light)) return 6;
    view[0] = std::numeric_limits<float>::quiet_NaN();
    if (d3d::TransformLightDirection(view.data(), world, light)) return 7;
    view = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    d3d::SunDirection(std::numeric_limits<float>::quiet_NaN(), 45, sun);
    if (d3d::TransformLightDirection(view.data(), sun, light)) return 12;
    std::puts("PASS: world light follows camera rotation, ignores translation, and preserves surface angle");
    return 0;
}
