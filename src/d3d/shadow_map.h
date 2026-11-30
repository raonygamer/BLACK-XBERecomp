#pragma once
#include "d3d/DXREffects.hpp" // Shared captured geometry/texture descriptions; no DXR calls.
#include <memory>

namespace gpu {
class ShadowMap {
public:
    ShadowMap();
    ~ShadowMap();
    // Caller owns frame-slot fencing and restores its graphics state afterward.
    ID3D12Resource* Render(ID3D12Device* device, ID3D12GraphicsCommandList* commands,
                          const DXRFrame& scene, const float view[16], float rows[24],
                          unsigned resolution, float distance, unsigned coverage);
    static constexpr unsigned kSize = 2048;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
