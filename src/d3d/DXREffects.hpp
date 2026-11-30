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

struct DXRSettings {
    bool AmbientOcclusion = true;
    bool Shadows = true;
    bool Reflections = true;
    bool Volumetrics = false;
    bool GlobalIllumination = false;
    uint32_t GISamples = 2;
    float GIDistance = 20.0f;
    float GIStrength = 0.2f;
    uint32_t Samples = 4;
    uint32_t ShadowSamples = 4;
    uint32_t VolumeDownsample = 0; // 0 follows surface preset; otherwise spacing in output pixels
    uint32_t VolumeSteps = 12;
    uint32_t Downsample = 2;  // trace resolution divisor; compositing stays full resolution
    uint32_t DebugView = 0;  // 0 composite, 1 AO, 2 shadows, 3 reflections, 4 shafts, 5 GI,
                              // 6 normals, 7 reflection direction, 8 reflection distance, 9 material mask, 10 volume reconstruction coverage, 11 glass hit coverage
    float AoRadius = 0.8f;
    float AoStrength = 0.65f;
    float ShadowDistance = 100.0f;
    float ShadowStrength = 0.35f;
    float SunAngularRadius = 0.035f;  // radians; larger light gives wider penumbrae
    float SunColor[3] = {1.0f, 0.88f, 0.68f};
    float VolumeDensity = 0.012f;
    float VolumeIntensity = 3.0f;  // incoming sun radiance; phase is normalized by 4*pi
    float VolumeDistance = 80.0f;
    float ReflectionDistance = 60.0f;
    float ReflectionStrength = 0.15f;
    float SurfaceBias = 0.015f;
    // Fixed world-space test light transformed into view space by the caller.
    // This is not a reconstruction of the game's baked lighting.
    float LightDirection[3] = {-0.4f, 0.8f, -0.5f};
};

inline constexpr uint32_t kDxrAlphaTextures = 256;
struct DXRAlphaTexture {
    ID3D12Resource* Resource = nullptr;
    D3D12_SHADER_RESOURCE_VIEW_DESC View{};
};
struct DXRGeometryRange {
    uint32_t First = 0, Count = 0;
    bool Alpha = false;
    bool Glass = false;
    int32_t Material = -1; // Raster shadow cutout texture; RT reads per-vertex metadata.
};
// Native point/spot light expressed in the same camera space as captured geometry.
struct DXRLocalLight {
    float Position[3] = {};
    float Range = 0;
    float Color[3] = {};
    float Falloff = 0;
    float Direction[3] = {};
    uint32_t Type = 0; // D3DLIGHT_POINT=1, D3DLIGHT_SPOT=2
    float Attenuation[3] = {};
    float CosInner = 1;
    float CosOuter = 1;
};
struct DXRFrame {
    uint32_t Slot = 0;  // fenced triple-buffer slot, reusable only after its GPU work completes
    uint64_t FrameNumber = 0;
    uint64_t TimestampFrequency = 0;  // optional profiling; slot fence must be complete before reuse
    bool CaptureTiming = false; // report this frame separately when its fenced slot returns
    ID3D12Resource* ClipVertices = nullptr;  // float4 SV_Position stream-output triangles
    ID3D12Resource* CaptureCount = nullptr;  // SO filled-size counter, uint64 byte count
    std::vector<DXRGeometryRange> GeometryRanges;
    uint32_t CaptureStride = 16;  // 32: UV/material/opacity; 48: also vertex-lit diffuse color; 64: second UV/material/shading mode
    uint32_t AlphaCount = 0;
    std::array<DXRAlphaTexture, kDxrAlphaTextures> AlphaTextures{};
    uint32_t VertexCount = 0;  // conservative upper bound, multiple of three
    ID3D12Resource* Depth = nullptr;
    ID3D12Resource* Color = nullptr;
    // Optional matching R8 masks: input SRV, output UAV, distinct resources.
    // Output preserves input and adds the composited glass reflection contrast.
    ID3D12Resource* Reactive = nullptr;
    ID3D12Resource* ReactiveOutput = nullptr;
    DXGI_FORMAT DepthFormat = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    DXGI_FORMAT ColorFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    uint32_t Width = 0, Height = 0, Samples = 1;
    float Projection[6] = {};  // inverse scale xy, center xy, z numerator and denominator offset
    float Viewport[4] = {};    // x, y, width, height in host pixels
    float FogColor[3] = {};   // authored scene fog, for verified material reconstruction
    float Jitter[2] = {};     // raster displacement in host pixels; clip capture is unjittered
    float MinDepth = 0, MaxDepth = 1;
    std::vector<DXRLocalLight> LocalLights;
    DXRSettings Settings;
};

// Builds DXR acceleration structures from submitted opaque geometry and alpha cutouts.
// Geometry culled by the game is absent. Material captures shade reflection hits
// from textures and vertex lighting, with supported lightmaps in 64-byte captures.
// Mode 2 stores fog transmission in vertex color B for authored metal receivers.
// Older captures and GI use screen radiance.
class DXREffects {
public:
    static constexpr uint32_t Frames = 3;
    static constexpr uint32_t MaxVertices = 1572864;
    DXREffects();
    ~DXREffects();
    DXREffects(const DXREffects&) = delete;
    DXREffects& operator=(const DXREffects&) = delete;
    bool initialize(ID3D12Device* device, D3D12_SHADER_BYTECODE convert, D3D12_SHADER_BYTECODE trace,
                    D3D12_SHADER_BYTECODE composite, D3D12_SHADER_BYTECODE resolve_volume, D3D12_SHADER_BYTECODE trace_volume);
    bool available() const;
    // Inputs must be NON_PIXEL_SHADER_RESOURCE; caller owns their transitions.
    // Optional reactive_output starts and remains UNORDERED_ACCESS.
    // Returns RGBA16F full scene color in PIXEL_SHADER_RESOURCE state, or null on
    // unsupported hardware/failure. Changes compute root signature and descriptor
    // heaps; caller must restore its graphics bindings before its next draw.
    ID3D12Resource* render(ID3D12GraphicsCommandList* commands, const DXRFrame& frame);
private:
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};

}  // namespace gpu
