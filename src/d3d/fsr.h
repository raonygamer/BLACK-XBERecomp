#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <d3d12.h>

namespace gpu {
struct FsrVersion { uint64_t id; std::string name; };
struct FsrJitter { float x = 0, y = 0; uint32_t phases = 0; };
struct FsrFrame {
    ID3D12Resource *color = nullptr, *depth = nullptr, *motion = nullptr, *output = nullptr;
    ID3D12Resource *reactive = nullptr, *composition = nullptr;
    uint32_t width = 0, height = 0, output_width = 0, output_height = 0;
    float jitter_x = 0, jitter_y = 0;
    float motion_scale_x = 1, motion_scale_y = 1; // pixel-space motion by default
    float milliseconds = 0, near_plane = 0, far_plane = 0, vertical_fov = 0;
    float meters_per_unit = 1, exposure = 1;
    float sharpness = 0; // 0 disables sharpening, 1 is maximum
    bool reset = false;
};
// SDK-independent interface. The SDK and its signed DLL are optional build/run
// dependencies. Version IDs come from the loaded provider, never guessed labels.
class UpscalePass {
public:
    virtual ~UpscalePass() = default;
    virtual bool Load(ID3D12Device* device, const wchar_t* dll_path) = 0;
    virtual const std::vector<FsrVersion>& Versions() const = 0;
    virtual const std::string& Error() const = 0;
    // Configure/ResetContext/destruction require all earlier dispatches to have
    // completed on the GPU. Reconfiguration never silently changes providers.
    virtual bool Configure(uint64_t version, uint32_t width, uint32_t height,
                   uint32_t output_width, uint32_t output_height) = 0;
    virtual void ResetContext() = 0;
    virtual bool Jitter(uint64_t frame, FsrJitter& offset) = 0;
    // Inputs are NON_PIXEL_SHADER_RESOURCE; output is UNORDERED_ACCESS. Motion
    // excludes projection jitter. The caller restores descriptor/root bindings.
    virtual bool Dispatch(ID3D12GraphicsCommandList* commands, const FsrFrame& frame) = 0;
    // Compare matching pre/post-transparency snapshots, before post-processing.
    // Inputs are NON_PIXEL_SHADER_RESOURCE, R8_UNORM output is UNORDERED_ACCESS.
    // Three descriptor slots; fence a slot before reusing it.
    // Requires Load, but no upscaling context: generation can precede Configure.
    virtual bool GenerateReactive(ID3D12GraphicsCommandList* commands, ID3D12Resource* opaque,
                          ID3D12Resource* transparent, ID3D12Resource* output,
                          uint32_t width, uint32_t height, uint32_t slot = 0) = 0;
};
struct FsrProvider { UpscalePass* (*create)(); };
class FsrUpscaler : public UpscalePass {
public:
    FsrUpscaler();
    ~FsrUpscaler();
    FsrUpscaler(const FsrUpscaler&) = delete;
    FsrUpscaler& operator=(const FsrUpscaler&) = delete;
    bool Load(ID3D12Device* device, const wchar_t* dll_path);
    const std::vector<FsrVersion>& Versions() const;
    const std::string& Error() const;
    // Configure/ResetContext/destruction require all earlier dispatches to have
    // completed on the GPU. Reconfiguration never silently changes providers.
    bool Configure(uint64_t version, uint32_t width, uint32_t height,
                   uint32_t output_width, uint32_t output_height);
    void ResetContext();
    bool Jitter(uint64_t frame, FsrJitter& offset);
    // Inputs are NON_PIXEL_SHADER_RESOURCE; output is UNORDERED_ACCESS. Motion
    // excludes projection jitter. The caller restores descriptor/root bindings.
    bool Dispatch(ID3D12GraphicsCommandList* commands, const FsrFrame& frame);
    // Compare matching pre/post-transparency snapshots, before post-processing.
    // Inputs are NON_PIXEL_SHADER_RESOURCE, R8_UNORM output is UNORDERED_ACCESS.
    // Three descriptor slots; fence a slot before reusing it.
    // Requires Load, but no upscaling context: generation can precede Configure.
    bool GenerateReactive(ID3D12GraphicsCommandList* commands, ID3D12Resource* opaque,
                          ID3D12Resource* transparent, ID3D12Resource* output,
                          uint32_t width, uint32_t height, uint32_t slot = 0);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
