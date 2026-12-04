#pragma once
#include <blackout/HDRGrading.hpp>
#include <blackout/OutputPass.hpp>
#include <blackout/RasterSampling.hpp>
#include <blackout/RenderTrace.hpp>
#include <blackout/ScenePass.hpp>
#include <blackout/TargetResampling.hpp>
#include <blackout/VideoTexture.hpp>
#include <span>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include "app/Presentation.hpp"
#include "app/WindowOutput.hpp"
#include "app/app.h"
#include "core/diag.h"
#include "core/log.h"
#include "d3d/MaterialPrograms.hpp"
#include "d3d/PresentationSurface.hpp"
#include "d3d/RenderMarkers.hpp"
#include "d3d/ShaderCompat.hpp"
#include "d3d/backend/TextureSubstitute.hpp"
#include "gpu/backend.h"
#include "gpu/ext.h"
#include "gpu/shaders.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "kernel/kernel.h"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/FrameEffect.hpp>
#include <blackout/PresentationArea.hpp>
#include <blackout/PresentationServices.hpp>

namespace gpu::d3d12
{

    using Microsoft::WRL::ComPtr;

    inline constexpr int Frames = 3;
    inline constexpr uint64_t UploadSize = 64ull << 20;
    inline constexpr uint32_t SamplerCount = 2048;
    inline constexpr uint32_t RTVCount = 1024;
    inline constexpr DXGI_FORMAT BGRA = DXGI_FORMAT_B8G8R8A8_UNORM;
    inline constexpr int OutTargets = 2;
    inline constexpr DXGI_FORMAT HDR10Format = DXGI_FORMAT_R10G10B10A2_UNORM; // the back buffers of HDR10 output
    // an image any shader stage may read
    inline constexpr D3D12_RESOURCE_STATES ReadableState = D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    inline constexpr float DefaultPaperNits = 200.0f;
    inline constexpr float DefaultPeakNits = 1000.0f;

    // perf diagnostic: where a frame's time goes, logged once a second with diag::Perf
    using PerfClock = std::chrono::steady_clock;

    double perfMs(PerfClock::time_point t);

    struct Perf
    {
        // milliseconds
        double Draw = 0;
        double Assemble = 0;
        double Bind = 0;
        double Sig = 0;
        double Texup = 0;
        double Compile = 0;
        double Clear = 0;
        double Copy = 0;
        double Present = 0;
        double Wait = 0;
        double Swap = 0;
        double Sync = 0;
        // counts and bytes
        uint64_t Draws = 0;
        uint64_t Verts = 0;
        uint64_t Upload = 0;
        uint64_t Overflow = 0;
        uint64_t Sigs = 0;
        uint64_t SigBytes = 0;
        uint64_t VideoSurfaceBinds = 0;
        uint64_t VideoCPUUploads = 0;
        uint64_t Texups = 0;
        uint64_t TexupBytes = 0;
        uint64_t Newtex = 0;
        uint64_t Targets = 0;
        uint64_t Rtups = 0;
        uint64_t Shrinks = 0;
        uint64_t Syncs = 0;
        uint64_t Psos = 0;
        uint64_t Shaders = 0;
        uint64_t Raw = 0;
        uint64_t Lates = 0;
    };

    extern Perf FramePerf;

    struct PerfScope
    {
        double& Acc;
        PerfClock::time_point T = PerfClock::now();

        ~PerfScope()
        {
            Acc += perfMs(T);
        }
    };

    extern const char* PlainGradingHLSL;
    float bits(uint32_t v);
    void color(uint32_t argb, float* o);
    D3D12_BLEND blend(uint32_t v, bool alpha);
    D3D12_COMPARISON_FUNC cmp(uint32_t v);
    D3D12_TEXTURE_ADDRESS_MODE address(uint32_t v);

    // bytes per row of a 32 bit surface in guest memory, rounded to 64
    uint32_t guestPitch(uint32_t width);

    D3D12_RESOURCE_DESC bufferDesc(uint64_t bytes);

    // the host format a decoded guest texture is uploaded as
    DXGI_FORMAT hostFormat(Host h);

    // one level, one sample: callers set Flags where they differ
    D3D12_RESOURCE_DESC texture2DDesc(DXGI_FORMAT fmt, uint64_t w, uint32_t h);

    // memSig hashes a surface up to SigWholeMax bytes whole, a bigger one as evenly spaced samples
    inline constexpr uint32_t SigWholeMax = 65536;

    inline constexpr uint32_t SigSamples = 64;
    inline constexpr uint32_t SigSampleBytes = 64;
    uint64_t memSig(uint32_t data, uint32_t total);

    // memSig samples a big surface and misses small writes (XFONT text): after a Sync every byte is compared
    bool changed(const Target& t);

    // a lock alone proves nothing, reads lock too: only changed bytes mean the CPU wrote it
    bool latchCPUWrite(Target& t);

    uint32_t sampleCount(const Target& t);

    struct Tex
    {
        ComPtr<ID3D12Resource> Res;
        TextureDesc D;
        DXGI_FORMAT Fmt = DXGI_FORMAT_UNKNOWN;
        uint32_t Levels = 1;
        uint64_t Sig = 0;
        uint64_t Frame = 0;
        uint64_t Palette = 0; // hash of the colours a P8 texture was decoded with
        TextureSubstitute Substitute;
    };

    struct PSOKey
    {
        uint64_t Vs;
        uint64_t Ps;
        uint32_t Regs;
        uint32_t Topo;
        uint32_t HasRt;
        uint32_t HasDs;
        uint32_t Elements[16]; // per register: DXGI format, buffer << 8, offset << 16
        uint32_t Blend;
        uint32_t Src;
        uint32_t Dst;
        uint32_t Op;
        uint32_t Wmask;
        uint32_t Zen;
        uint32_t Zwrite;
        uint32_t Zfunc;
        uint32_t Sten;
        uint32_t Sfunc;
        uint32_t Smask;
        uint32_t Swmask;
        uint32_t Sfail;
        uint32_t Szfail;
        uint32_t Spass;
        uint32_t Cull;
        uint32_t Ccw;
        uint32_t Fill;
        uint32_t Unclipped; // no clipping at the near and far planes: NearDepthHlsl draws
        int32_t Zbias;
        float Zslope;
        uint32_t Rtfmt;
        uint32_t MSAA; // samples of a multisampled target, 0 without
    };

    // blit's settings past the source and its rectangle
    struct BlitOptions
    {
        bool Gamma = false;            // through the gamma lookup
        bool Alpha = false;            // the source's alpha, else 1
        uint32_t Taps = 1;             // n x n box filter per pixel
        float Mul = 1;                 // colour scale
        DXGI_FORMAT RTV = BGRA;        // the target's format
        bool Over = false;             // premultiplied over the target, which keeps its alpha
        uint32_t Samples = 1;          // the target's
        const float* Colour = nullptr; // 3x3 colour matrix by rows, nullptr leaves colours alone
    };

    // shrink's settings past the source and the size
    struct ShrinkOptions
    {
        uint32_t Taps = 1;
        // into: a copy from an earlier call to draw over again, in state into_state
        ID3D12Resource* Into = nullptr;
        D3D12_RESOURCE_STATES IntoState = D3D12_RESOURCE_STATE_COPY_SOURCE;
        float Mul = 1;
    };

    // a draw's four texture stages: bindStageTexturesAndTargets fills them, the constants, views and samplers read them
    struct DrawTextures
    {
        d3d::MaterialPrograms Materials;
        TexInfo Info[4];
        D3D12_SHADER_RESOURCE_VIEW_DESC Sv[4];
        ID3D12Resource* Res[4];
        bool Rt[4] = {};    // stage samples a render target
        float Wide[4] = {}; // host texels per console texel of a target read with a resample kernel, 0 otherwise
        blackout::ResampleKernel Kernel[4] = {};
    };

    // a draw's shaders: what they are made from, their cache keys, the hashes compile returned and the compiled blobs
    struct DrawShaders
    {
        bool Prog = false;           // a vertex program, else the fixed function pipeline
        bool FixedTransform = false; // fixed function on untransformed vertices: the shader reads matrices and lights
        FixedKey Fk;
        uint64_t Vkey = 0;
        uint64_t Vh = 0;
        uint64_t Pkey = 0;
        uint64_t Ph = 0;
        bool NearDepth = false; // the pixel shader writes the depth: NearDepthHlsl
        ID3DBlob* VsCode = nullptr;
        ID3DBlob* PsCode = nullptr;
    };

    // the render target's console size in pixels, or the depth buffer's without one
    struct GuestExtent
    {
        uint32_t W;
        uint32_t H;
    };

    // targets_ key of a surface's colour or depth target
    uint64_t targetMapKey(uint32_t data, bool depth);

    uint32_t simpleState(const State& s, uint32_t method);

    // D3DTEXF: 1 point, 2 linear, 3 anisotropic
    inline constexpr uint32_t TexfLinear = 2;

    inline constexpr uint32_t TexfAnisotropic = 3;
    D3D12_SAMPLER_DESC stageSampler(const State& s, int i, const DrawTextures& stages, const blackout::RasterSampling* sampling);

} // namespace gpu::d3d12
