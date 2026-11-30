#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <d3d12.h>

namespace gpu {
struct FSRVersion { uint64_t ID; std::string Name; };
struct FSRJitter { float X = 0, Y = 0; uint32_t Phases = 0; };
struct FSRFrame {
    ID3D12Resource *Color = nullptr, *Depth = nullptr, *Motion = nullptr, *Output = nullptr;
    ID3D12Resource *Reactive = nullptr, *Composition = nullptr;
    uint32_t Width = 0, Height = 0, OutputWidth = 0, OutputHeight = 0;
    float JitterX = 0, JitterY = 0;
    float MotionScaleX = 1, MotionScaleY = 1; // pixel-space motion by default
    float Milliseconds = 0, NearPlane = 0, FarPlane = 0, VerticalFOV = 0;
    float MetersPerUnit = 1, Exposure = 1;
    float Sharpness = 0; // 0 disables sharpening, 1 is maximum
    bool Reset = false;
};
// SDK-independent interface. The SDK and its signed DLL are optional build/run
// dependencies. Version IDs come from the loaded provider, never guessed labels.
class UpscalePass {
public:
    virtual ~UpscalePass() = default;
    virtual bool load(ID3D12Device* device, const wchar_t* dll_path) = 0;
    virtual const std::vector<FSRVersion>& versions() const = 0;
    virtual const std::string& error() const = 0;
    // Configure/ResetContext/destruction require all earlier dispatches to have
    // completed on the GPU. Reconfiguration never silently changes providers.
    virtual bool configure(uint64_t version, uint32_t width, uint32_t height,
                   uint32_t output_width, uint32_t output_height) = 0;
    virtual void resetContext() = 0;
    virtual bool jitter(uint64_t frame, FSRJitter& offset) = 0;
    // Inputs are NON_PIXEL_SHADER_RESOURCE; output is UNORDERED_ACCESS. Motion
    // excludes projection jitter. The caller restores descriptor/root bindings.
    virtual bool dispatch(ID3D12GraphicsCommandList* commands, const FSRFrame& frame) = 0;
    // Compare matching pre/post-transparency snapshots, before post-processing.
    // Inputs are NON_PIXEL_SHADER_RESOURCE, R8_UNORM output is UNORDERED_ACCESS.
    // Three descriptor slots; fence a slot before reusing it.
    // Requires Load, but no upscaling context: generation can precede Configure.
    virtual bool generateReactive(ID3D12GraphicsCommandList* commands, ID3D12Resource* opaque,
                          ID3D12Resource* transparent, ID3D12Resource* output,
                          uint32_t width, uint32_t height, uint32_t slot = 0) = 0;
};
struct FSRProvider { UpscalePass* (*create)(); };
class FSRUpscaler : public UpscalePass {
public:
    FSRUpscaler();
    ~FSRUpscaler();
    FSRUpscaler(const FSRUpscaler&) = delete;
    FSRUpscaler& operator=(const FSRUpscaler&) = delete;
    bool load(ID3D12Device* device, const wchar_t* dll_path);
    const std::vector<FSRVersion>& versions() const;
    const std::string& error() const;
    // Configure/ResetContext/destruction require all earlier dispatches to have
    // completed on the GPU. Reconfiguration never silently changes providers.
    bool configure(uint64_t version, uint32_t width, uint32_t height,
                   uint32_t output_width, uint32_t output_height);
    void resetContext();
    bool jitter(uint64_t frame, FSRJitter& offset);
    // Inputs are NON_PIXEL_SHADER_RESOURCE; output is UNORDERED_ACCESS. Motion
    // excludes projection jitter. The caller restores descriptor/root bindings.
    bool dispatch(ID3D12GraphicsCommandList* commands, const FSRFrame& frame);
    // Compare matching pre/post-transparency snapshots, before post-processing.
    // Inputs are NON_PIXEL_SHADER_RESOURCE, R8_UNORM output is UNORDERED_ACCESS.
    // Three descriptor slots; fence a slot before reusing it.
    // Requires Load, but no upscaling context: generation can precede Configure.
    bool generateReactive(ID3D12GraphicsCommandList* commands, ID3D12Resource* opaque,
                          ID3D12Resource* transparent, ID3D12Resource* output,
                          uint32_t width, uint32_t height, uint32_t slot = 0);
private:
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};
}
