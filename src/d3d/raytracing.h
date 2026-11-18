#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdint>
#include <array>
#include <vector>
#include <memory>
#include <d3d12.h>

namespace gpu {

struct DxrSettings {
    bool ambient_occlusion = true;
    bool shadows = true;
    bool reflections = true;
    bool volumetrics = false;
    bool global_illumination = false;
    uint32_t gi_samples = 2;
    float gi_distance = 20.0f;
    float gi_strength = 0.2f;
    uint32_t samples = 4;
    uint32_t shadow_samples = 4;
    uint32_t volume_downsample = 0; // 0 follows surface preset; otherwise spacing in output pixels
    uint32_t volume_steps = 12;
    uint32_t downsample = 2;  // trace resolution divisor; compositing stays full resolution
    uint32_t debug_view = 0;  // 0 composite, 1 AO, 2 shadows, 3 reflections, 4 shafts, 5 GI,
                              // 6 normals, 7 reflection direction, 8 reflection distance, 9 material mask, 10 volume reconstruction coverage, 11 glass hit coverage
    float ao_radius = 0.8f;
    float ao_strength = 0.65f;
    float shadow_distance = 100.0f;
    float shadow_strength = 0.35f;
    float sun_angular_radius = 0.035f;  // radians; larger light gives wider penumbrae
    float sun_color[3] = {1.0f, 0.88f, 0.68f};
    float volume_density = 0.012f;
    float volume_intensity = 3.0f;  // incoming sun radiance; phase is normalized by 4*pi
    float volume_distance = 80.0f;
    float reflection_distance = 60.0f;
    float reflection_strength = 0.15f;
    float surface_bias = 0.015f;
    // Fixed world-space test light transformed into view space by the caller.
    // This is not a reconstruction of the game's baked lighting.
    float light_direction[3] = {-0.4f, 0.8f, -0.5f};
};

inline constexpr uint32_t kDxrAlphaTextures = 256;
struct DxrAlphaTexture {
    ID3D12Resource* resource = nullptr;
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
};
struct DxrGeometryRange {
    uint32_t first = 0, count = 0;
    bool alpha = false;
    bool glass = false;
    int32_t material = -1; // Raster shadow cutout texture; RT reads per-vertex metadata.
};
// Native point/spot light expressed in the same camera space as captured geometry.
struct DxrLocalLight {
    float position[3] = {};
    float range = 0;
    float color[3] = {};
    float falloff = 0;
    float direction[3] = {};
    uint32_t type = 0; // D3DLIGHT_POINT=1, D3DLIGHT_SPOT=2
    float attenuation[3] = {};
    float cos_inner = 1;
    float cos_outer = 1;
};
struct DxrFrame {
    uint32_t slot = 0;  // fenced triple-buffer slot, reusable only after its GPU work completes
    uint64_t frame_number = 0;
    uint64_t timestamp_frequency = 0;  // optional profiling; slot fence must be complete before reuse
    bool capture_timing = false; // report this frame separately when its fenced slot returns
    ID3D12Resource* clip_vertices = nullptr;  // float4 SV_Position stream-output triangles
    ID3D12Resource* capture_count = nullptr;  // SO filled-size counter, uint64 byte count
    std::vector<DxrGeometryRange> geometry_ranges;
    uint32_t capture_stride = 16;  // 32: UV/material/opacity; 48: also vertex-lit diffuse color; 64: second UV/material/shading mode
    uint32_t alpha_count = 0;
    std::array<DxrAlphaTexture, kDxrAlphaTextures> alpha_textures{};
    uint32_t vertex_count = 0;  // conservative upper bound, multiple of three
    ID3D12Resource* depth = nullptr;
    ID3D12Resource* color = nullptr;
    // Optional matching R8 masks: input SRV, output UAV, distinct resources.
    // Output preserves input and adds the composited glass reflection contrast.
    ID3D12Resource* reactive = nullptr;
    ID3D12Resource* reactive_output = nullptr;
    DXGI_FORMAT depth_format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    DXGI_FORMAT color_format = DXGI_FORMAT_B8G8R8A8_UNORM;
    uint32_t width = 0, height = 0, samples = 1;
    float projection[6] = {};  // inverse scale xy, center xy, z numerator and denominator offset
    float viewport[4] = {};    // x, y, width, height in host pixels
    float fog_color[3] = {};   // authored scene fog, for verified material reconstruction
    float jitter[2] = {};     // raster displacement in host pixels; clip capture is unjittered
    float min_depth = 0, max_depth = 1;
    std::vector<DxrLocalLight> local_lights;
    DxrSettings settings;
};

// Builds DXR acceleration structures from submitted opaque geometry and alpha cutouts.
// Geometry culled by the game is absent. Material captures shade reflection hits
// from textures and vertex lighting, with supported lightmaps in 64-byte captures.
// Mode 2 stores fog transmission in vertex color B for authored metal receivers.
// Older captures and GI use screen radiance.
class DxrEffects {
public:
    static constexpr uint32_t kFrames = 3;
    static constexpr uint32_t kMaxVertices = 1572864;
    DxrEffects();
    ~DxrEffects();
    DxrEffects(const DxrEffects&) = delete;
    DxrEffects& operator=(const DxrEffects&) = delete;
    bool Initialize(ID3D12Device* device, D3D12_SHADER_BYTECODE convert, D3D12_SHADER_BYTECODE trace,
                    D3D12_SHADER_BYTECODE composite, D3D12_SHADER_BYTECODE resolve_volume, D3D12_SHADER_BYTECODE trace_volume);
    bool Available() const;
    // Inputs must be NON_PIXEL_SHADER_RESOURCE; caller owns their transitions.
    // Optional reactive_output starts and remains UNORDERED_ACCESS.
    // Returns RGBA16F full scene color in PIXEL_SHADER_RESOURCE state, or null on
    // unsupported hardware/failure. Changes compute root signature and descriptor
    // heaps; caller must restore its graphics bindings before its next draw.
    ID3D12Resource* Render(ID3D12GraphicsCommandList* commands, const DxrFrame& frame);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace gpu
