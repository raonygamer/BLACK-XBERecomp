#pragma once
#include "d3d/DXREffects.hpp"
namespace gpu {
class RayPass {
public:
    virtual ~RayPass() = default;
    virtual bool available() const = 0;
    virtual ID3D12Resource* render(ID3D12GraphicsCommandList*, const DXRFrame&) = 0;
};
struct RayProvider {
    RayPass* (*create)(ID3D12Device*);
};
}
