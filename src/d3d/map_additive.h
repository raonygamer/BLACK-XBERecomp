#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace d3d {
// The same additive pass renders local light volumes and distant sky decoration.
// Bounds establish local ownership, not a semantic guarantee that a mesh is a beam.
struct MapAdditive {
    std::array<float, 9> constants;
    uint32_t indices;
    bool local;
};
inline std::vector<MapAdditive> ReadMapAdditives(std::span<const uint8_t> bytes) {
    std::vector<MapAdditive> result;
    auto fits = [&](uint64_t at, uint64_t n) { return at <= bytes.size() && n <= bytes.size() - at; };
    auto word = [&](size_t at) { uint32_t v; std::memcpy(&v, bytes.data()+at, 4); return v; };
    auto number = [&](size_t at) { float v; std::memcpy(&v, bytes.data()+at, 4); return v; };
    if (!fits(0, 0x94) || word(0) != 24 || !fits(word(4), 32)) return result;
    size_t world = word(4);
    for (int axis=0; axis<3; ++axis) {
        float lo=number(world+axis*4), hi=number(world+16+axis*4);
        if (!std::isfinite(lo) || !std::isfinite(hi) || lo>hi) return result;
    }
    for (size_t binding=48; fits(binding, 64); binding+=4) {
        uint32_t tag=word(binding);
        if (tag!=0x0100050a && tag!=0x0100150a) continue;
        MapAdditive material{};
        bool valid=true;
        for (int i=0; i<9; ++i) {
            material.constants[i]=number(binding-48+i*4);
            valid &= std::isfinite(material.constants[i]);
        }
        if (!valid) continue;
        for (size_t draw=binding+16; fits(draw,48) && word(draw+32)==6; draw+=48) {
            material.indices=word(draw+36);
            int64_t indices=int64_t(draw)+int32_t(word(draw+40));
            if (material.indices<3 || material.indices>1048576 || indices<0 ||
                !fits(uint64_t(indices),uint64_t(material.indices)*2)) break;
            material.local=true;
            valid=true;
            for (int axis=0; axis<3; ++axis) {
                float lo=number(draw+16+axis*4), hi=number(draw+axis*4);
                valid &= std::isfinite(lo) && std::isfinite(hi) && lo<=hi;
                material.local &= lo<=number(world+16+axis*4) && hi>=number(world+axis*4);
            }
            if (!valid) break;
            result.push_back(material);
        }
    }
    return result;
}

// Never discard an unknown draw, or a signature shared by local and distant
// geometry. Constants are the native material's c-75, c-74 and c-73.x.
inline bool ReplaceLocalAdditive(std::span<const MapAdditive> materials, uint32_t indices,
                                 const float* start, const float* end, float range) {
    bool found=false;
    for (const auto& material:materials) {
        if (material.indices!=indices) continue;
        bool match=true;
        for (int i=0;i<9;++i) {
            float value=i<4 ? start[i] : (i<8 ? end[i-4] : range);
            match &= std::isfinite(value) && std::abs(value-material.constants[i])<=
                     std::max(1e-6f,std::abs(material.constants[i])*1e-6f);
        }
        if (!match) continue;
        if (!material.local) return false;
        found=true;
    }
    return found;
}
}
