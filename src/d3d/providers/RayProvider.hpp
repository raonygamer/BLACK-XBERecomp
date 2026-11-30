#pragma once
#include "d3d/raytracing.h"
namespace gpu {
class RayPass {
public:
    virtual ~RayPass() = default;
    virtual bool available() const = 0;
    virtual ID3D12Resource* render(ID3D12GraphicsCommandList*, const DxrFrame&) = 0;
};
struct RayProvider {
    RayPass* (*create)(ID3D12Device*);
};
}
