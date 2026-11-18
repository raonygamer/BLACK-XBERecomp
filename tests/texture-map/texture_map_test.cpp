#include "d3d/texture_pack_map.h"
#include "d3d/texture_pack_alpha.h"
#include <cstdlib>
#include <vector>
#include <iostream>

void Check(bool condition) { if (!condition) std::abort(); }
int main() {
    const uint8_t bytes[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    // Independent two-word expansion of the upstream hash contract.
    uint64_t expected = (0xcbf29ce484222325ull ^ 0x0706050403020100ull) * 0x100000001b3ull;
    expected = (expected ^ 0x0f0e0d0c0b0a0908ull) * 0x100000001b3ull;
    Check(gpu::HdTextureHash(bytes, sizeof(bytes)) == expected);
    Check(gpu::HdTextureHash(bytes, 15) == 0);
    Check(gpu::HdTextureHash(nullptr, 16) == 0);
    std::ostringstream rows;
    rows << "# comment\nbad entry\n" << std::hex << expected << " 4 4 0c image.dds\n";
    std::istringstream input(rows.str());
    gpu::HdTextureMap map;
    map.Load(input);
    Check(map.Size() == 1);
    Check(map.Find(bytes, 16, 4, 4, 0x0c) == expected);
    Check(map.Find(bytes, 16, 8, 4, 0x0c) == 0);
    Check(map.Find(bytes, 16, 4, 4, 0x0b) == 0);
    uint8_t changed[16] = {};
    Check(map.Find(changed, 16, 4, 4, 0x0c) == 0);
    std::istringstream empty;
    map.Load(empty);
    Check(map.Find(bytes, 16, 4, 4, 0x0c) == 0);
    uint8_t rgba[] = {1,2,3,0, 4,5,6,128};
    Check(gpu::HdHalfAlphaRgba(rgba, sizeof(rgba)));
    gpu::HdDoubleAlphaRgba(rgba, sizeof(rgba));
    Check(rgba[3] == 0 && rgba[7] == 255 && rgba[4] == 4);
    Check(!gpu::HdHalfAlphaRgba(rgba, sizeof(rgba)));
    std::vector<uint8_t> noisy_rgba(64 * 64 * 4, 128);
    noisy_rgba[3] = 135; // isolated compression overshoot; its 2x2 cell still averages below130
    Check(!gpu::HdHalfAlphaRgba(noisy_rgba.data(), noisy_rgba.size()));
    Check(gpu::HdHalfAlphaRgba(noisy_rgba.data(), noisy_rgba.size(), 64, 64));
    noisy_rgba[3] = 255;
    Check(!gpu::HdHalfAlphaRgba(noisy_rgba.data(), noisy_rgba.size(), 64, 64));
    uint8_t bc3[16] = {128, 0};
    Check(gpu::HdHalfAlphaBc3(bc3, sizeof(bc3)));
    gpu::HdDoubleAlphaBc3(bc3, sizeof(bc3));
    Check(bc3[0] == 255 && bc3[1] == 0);
    Check(!gpu::HdHalfAlphaBc3(bc3, sizeof(bc3)));
    uint8_t explicit_opaque[16] = {0,128,7};
    Check(!gpu::HdHalfAlphaBc3(explicit_opaque, sizeof(explicit_opaque)));
    uint8_t saturated[16] = {130,128,255,255,255,255,255,255};
    gpu::HdDoubleAlphaBc3(saturated, sizeof(saturated));
    Check(saturated[0] == 255 && saturated[1] == 255);
    for (int i = 2; i < 8; ++i) Check(saturated[i] == 0);
    std::cout << "Texture mapping tests passed\n";
}
