#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace d3d {
struct MapCelestial {
    std::array<float, 3> position, minimum, maximum;
    bool moon = false;
};

// Xbox Unit version 24: the texture dictionary uses unit-relative roots and
// dictionary-relative entries. A static draw's texture reference is relative
// to its 0x01001000 or 0x01000000 binding record; its bounds descriptor follows at +0x10.
inline std::vector<MapCelestial> ReadMapCelestials(std::span<const uint8_t> bytes) {
    std::vector<MapCelestial> lights;
    auto fits = [&](uint64_t at, uint64_t n) { return at <= bytes.size() && n <= bytes.size() - at; };
    auto u32 = [&](size_t at) { uint32_t v; std::memcpy(&v, bytes.data() + at, 4); return v; };
    auto f32 = [&](size_t at) { float v; std::memcpy(&v, bytes.data() + at, 4); return v; };
    if (!fits(0, 0x94) || u32(0) != 24) return lights;
    uint32_t world = u32(4), dictionary = u32(0x24);
    if (!fits(world, 32) || !fits(dictionary, 16)) return lights;
    // TEXTUREDICTI GtID, rather than a coincidental block of texture-like data.
    if (u32(dictionary) != 0xe02064d5 || u32(dictionary + 4) != 0xbcdf4eb7) return lights;
    uint32_t count = u32(dictionary + 8);
    uint64_t table = uint64_t(dictionary) + u32(dictionary + 12);
    if (!fits(table, uint64_t(count) * 16)) return lights;
    std::vector<uint32_t> celestial_textures, moon_textures;
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t texture = uint64_t(dictionary) + u32(table + i * 16 + 8);
        if (!fits(texture, 0x68) || u32(texture) != 0x40001) continue;
        const char* name = reinterpret_cast<const char*>(bytes.data() + texture + 0x44);
        auto named = [&](const char* expected) {
            for (size_t j = 0; ; ++j) {
                char c = name[j];
                if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
                if (c != expected[j]) return false;
                if (!c) return true;
            }
        };
        if (named("moon")) moon_textures.push_back(uint32_t(texture));
        if (named("moon") || named("sun"))
            celestial_textures.push_back(uint32_t(texture));
    }
    if (celestial_textures.empty()) return lights;
    for (size_t binding = 0; fits(binding, 0x40); binding += 4) {
        if (u32(binding) != 0x01001000 && u32(binding) != 0x01000000) continue;
        int64_t texture = int64_t(binding) + int32_t(u32(binding + 4));
        if (texture < 0 || texture > UINT32_MAX ||
            std::find(celestial_textures.begin(), celestial_textures.end(), uint32_t(texture)) == celestial_textures.end()) continue;
        size_t draw = binding + 16;
        uint32_t indices = u32(draw + 0x24);
        int64_t index_data = int64_t(draw) + int32_t(u32(draw + 0x28));
        if (u32(draw + 0x20) != 6 || indices < 3 || indices > 1048576 || index_data < 0 ||
            !fits(uint64_t(index_data), uint64_t(indices) * 2)) continue;
        MapCelestial light;
        light.moon = std::find(moon_textures.begin(), moon_textures.end(), uint32_t(texture)) != moon_textures.end();
        bool valid = true;
        for (int axis = 0; axis < 3; ++axis) {
            float a = f32(draw + axis * 4), b = f32(draw + 16 + axis * 4);
            light.position[axis] = (a + b) * 0.5f;
            light.minimum[axis] = f32(world + axis * 4);
            light.maximum[axis] = f32(world + 16 + axis * 4);
            valid &= std::isfinite(a) && std::isfinite(b) && std::isfinite(light.position[axis]) &&
                std::isfinite(light.minimum[axis]) && std::isfinite(light.maximum[axis]) && light.minimum[axis] <= light.maximum[axis];
        }
        if (valid) lights.push_back(light);
    }
    return lights;
}

// The closest unit bounds select the local sky placement. The camera rotation
// includes the game's handedness conversion; translation gives the direction
// toward the actual distant map object rather than toward an arbitrary origin.
inline bool MapLightDirection(const std::vector<MapCelestial>& lights, const float view[16], float direction[3], bool* moon = nullptr) {
    if (moon) *moon = false;
    if (lights.empty()) return false;
    float camera[3];
    for (int i = 0; i < 3; ++i)
        camera[i] = -(view[i*4] * view[12] + view[i*4+1] * view[13] + view[i*4+2] * view[14]);
    const MapCelestial* best = nullptr;
    float nearest = INFINITY;
    for (const auto& light : lights) {
        float distance = 0;
        for (int axis : {0, 2}) {
            float delta = camera[axis] - std::clamp(camera[axis], light.minimum[axis], light.maximum[axis]);
            distance += delta * delta;
        }
        if (distance < nearest) { nearest = distance; best = &light; }
    }
    if (!best) return false;
    float length = 0;
    for (int i = 0; i < 3; ++i) {
        direction[i] = view[12+i];
        for (int j = 0; j < 3; ++j) direction[i] += best->position[j] * view[j*4+i];
        length += direction[i] * direction[i];
    }
    if (!std::isfinite(length) || length < 1e-12f) return false;
    for (int i = 0; i < 3; ++i) direction[i] /= std::sqrt(length);
    if (moon) *moon = best->moon;
    return true;
}
}
