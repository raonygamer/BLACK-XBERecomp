#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace gpu {
// The reference port classifies alpha using a 32x32 reduction of a small mip,
// rather than a single maximum texel. BC compression can overshoot 128 locally.
struct HdAlphaGrid {
    uint64_t sum[1024] = {};
    uint32_t count[1024] = {};
    void Add(unsigned x, unsigned y, unsigned width, unsigned height, unsigned alpha) {
        unsigned cell = std::min(y * 32 / height, 31u) * 32 + std::min(x * 32 / width, 31u);
        sum[cell] += alpha;
        ++count[cell];
    }
    bool HalfRange() const {
        bool nonzero = false;
        for (unsigned i = 0; i < 1024; ++i) {
            if (sum[i] > uint64_t(count[i]) * 130) return false;
            nonzero |= sum[i] != 0;
        }
        return nonzero;
    }
};
// PS2 packs may encode opaque alpha as 128. Detect the used alpha range before
// scaling; full-range images must retain their original transparency.
inline bool HdHalfAlphaRgba(const uint8_t* pixels, size_t size, unsigned width = 0, unsigned height = 0) {
    if (width && height && uint64_t(width) * height * 4 <= size) {
        HdAlphaGrid grid;
        for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x)
            grid.Add(x, y, width, height, pixels[(size_t(y) * width + x) * 4 + 3]);
        return grid.HalfRange();
    }
    unsigned maximum = 0;
    for (size_t i = 3; i < size; i += 4) maximum = std::max(maximum, unsigned(pixels[i]));
    return maximum > 0 && maximum <= 130;
}
inline void HdDoubleAlphaRgba(uint8_t* pixels, size_t size) {
    for (size_t i = 3; i < size; i += 4) pixels[i] = uint8_t(std::min(255u, unsigned(pixels[i]) * 2));
}
inline bool HdHalfAlphaBc3(const uint8_t* blocks, size_t size, unsigned width = 0, unsigned height = 0) {
    unsigned maximum = 0;
    HdAlphaGrid grid;
    const unsigned blocks_wide = (width + 3) / 4;
    for (size_t i = 0; i + 16 <= size; i += 16) {
        const uint8_t* b = blocks + i;
        unsigned alpha[8] = {b[0], b[1]};
        if (alpha[0] > alpha[1]) {
            for (unsigned j = 2; j < 8; ++j) alpha[j] = ((8 - j) * alpha[0] + (j - 1) * alpha[1]) / 7;
        } else {
            for (unsigned j = 2; j < 6; ++j) alpha[j] = ((6 - j) * alpha[0] + (j - 1) * alpha[1]) / 5;
            alpha[7] = 255;
        }
        uint64_t indices = 0;
        for (unsigned j = 0; j < 6; ++j) indices |= uint64_t(b[j + 2]) << (j * 8);
        for (unsigned j = 0; j < 16; ++j) {
            unsigned value = alpha[(indices >> (j * 3)) & 7];
            if (width && height) {
                unsigned x = unsigned(i / 16 % blocks_wide) * 4 + j % 4;
                unsigned y = unsigned(i / 16 / blocks_wide) * 4 + j / 4;
                if (x < width && y < height) grid.Add(x, y, width, height, value);
            } else {
                maximum = std::max(maximum, value);
                if (maximum > 130) return false;
            }
        }
    }
    return width && height ? grid.HalfRange() : maximum > 0;
}
inline void HdDoubleAlphaBc3(uint8_t* blocks, size_t size) {
    for (size_t i = 0; i + 16 <= size; i += 16) {
        bool eight_values = blocks[i] > blocks[i + 1];
        blocks[i] = uint8_t(std::min(255u, unsigned(blocks[i]) * 2));
        blocks[i + 1] = uint8_t(std::min(255u, unsigned(blocks[i + 1]) * 2));
        // Equal endpoints switch BC3 interpolation modes; use endpoint zero when
        // saturation made both endpoints opaque to avoid introducing holes.
        if (eight_values && blocks[i] == blocks[i + 1]) std::fill_n(blocks + i + 2, 6, uint8_t(0));
    }
}
}  // namespace gpu
