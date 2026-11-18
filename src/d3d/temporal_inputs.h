#pragma once
#include <array>
#include <memory>
#include <d3d12.h>
#include "d3d/temporal_camera.h"
namespace gpu {
struct TemporalInputFrame {
    uint32_t slot = 0;
    uint64_t frame = 0;
    ID3D12Resource* depth = nullptr;
    ID3D12Resource* stencil = nullptr;
    DXGI_FORMAT stencil_view = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    uint32_t first_person_mask = 0;
    DXGI_FORMAT depth_view = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    uint32_t width = 0, height = 0;
    std::array<float,4> viewport{};
    d3d::TemporalMatrix reprojection{}, sky_reprojection{};
    float min_depth = 0, max_depth = 1, jitter_x = 0, jitter_y = 0;
    bool history_valid = false;
};
struct TemporalInputs { ID3D12Resource *depth = nullptr, *motion = nullptr, *composition = nullptr; };
class TemporalInputPass {
public:
    static constexpr unsigned kFrames = 3;
    TemporalInputPass();
    ~TemporalInputPass();
    bool Initialize(ID3D12Device* device);
    // The slot must be fenced before reuse. Input/output resources use
    // NON_PIXEL_SHADER_RESOURCE. Caller restores root/descriptor bindings.
    TemporalInputs Render(ID3D12GraphicsCommandList* commands, const TemporalInputFrame& frame);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
