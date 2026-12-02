#include <blackout/OutputPass.hpp>
#include <blackout/RasterSampling.hpp>
#include <blackout/VideoTexture.hpp>
#include <span>
// The title's Direct3D 8 calls drawn with Direct3D 12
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
#include <unordered_set>
#include <vector>

#include <backends/imgui_impl_dx12.h>
#include <backends/imgui_impl_win32.h>
#include <imgui.h>

#include "app/app.h"
#include "common/Aspect.hpp"
#include "common/Options.hpp"
#include "common/PromptArt.hpp"
#include "core/diag.h"
#include "core/log.h"
#include "d3d/MaterialPrograms.hpp"
#include "d3d/PresentationSurface.hpp"
#include "d3d/RenderMarkers.hpp"
#include "d3d/ShaderCompat.hpp"
#include "gpu/backend.h"
#include "gpu/ext.h"
#include "gpu/shaders.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "kernel/kernel.h"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/FrameEffect.hpp>

using Microsoft::WRL::ComPtr;

namespace gpu
{

    namespace
    {

        // Startup-only A/B option: retain the original projection and stencil semantics.
        bool floatSceneDepth()
        {
            static const bool s_Enabled = []
            {
                const char* value = std::getenv("BLACK_DEPTH32");
                const bool on = value && std::strcmp(value, "0") != 0;
                LOGR("Scene depth: %s", on ? "D32_FLOAT_S8X24 (BLACK_DEPTH32)" : "D24_UNORM_S8");
                return on;
            }();
            return s_Enabled;
        }

        DXGI_FORMAT sceneDepthResourceFormat()
        {
            return floatSceneDepth() ? DXGI_FORMAT_R32G8X24_TYPELESS : DXGI_FORMAT_R24G8_TYPELESS;
        }

        DXGI_FORMAT sceneDepthDSVFormat()
        {
            return floatSceneDepth() ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT : DXGI_FORMAT_D24_UNORM_S8_UINT;
        }

        DXGI_FORMAT sceneDepthSRVFormat()
        {
            return floatSceneDepth() ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        }

        constexpr int s_Frames = 3;
        constexpr uint64_t s_UploadSize = 64ull << 20;
        constexpr uint32_t s_SRVCount = 3 * 32768;
        constexpr uint32_t s_SamplerCount = 2048;
        constexpr uint32_t s_RTVCount = 1024;
        constexpr uint32_t s_DSVCount = 256;
        constexpr DXGI_FORMAT s_BGRA = DXGI_FORMAT_B8G8R8A8_UNORM;
        // HDR10 output: back buffers in PQ over BT.2020; SDR white and peak in nits when Windows can't tell
        constexpr DXGI_FORMAT s_HDR10Format = DXGI_FORMAT_R10G10B10A2_UNORM;
        constexpr DXGI_FORMAT s_OutFrameFormat = DXGI_FORMAT_R16G16B16A16_UNORM; // the frame before PQ
        constexpr int s_OutFrame = 0;
        constexpr int s_OutPanel = 1;
        constexpr int s_OutTargets = 2;
        constexpr float s_DefaultPaperNits = 200.0f;
        constexpr float s_DefaultPeakNits = 1000.0f;
        constexpr float s_MaxPeakNits = 4000.0f; // brighter is a display without calibration reporting PQ's 10000
        constexpr float s_SDRWhiteUnit = 0.08f;  // Windows' SDR white level: 1000 is 80 nits

        // perf diagnostic: where a frame's time goes, logged once a second with diag::Perf
        using PerfClock = std::chrono::steady_clock;

        double perfMs(PerfClock::time_point t)
        {
            return std::chrono::duration<double, std::milli>(PerfClock::now() - t).count();
        }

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

        Perf s_Perf;

        struct PerfScope
        {
            double& Acc;
            PerfClock::time_point T = PerfClock::now();

            ~PerfScope()
            {
                Acc += perfMs(T);
            }
        };

        // F3 captures only with diag::CaptureDir set
        bool captureOn()
        {
            if (diag::CaptureDir().empty())
                LOG_FIRST(1, "capture: set XBE_CAPTURE_DIR");
            return !diag::CaptureDir().empty();
        }

        const char* s_BlitHLSL = R"(
cbuffer B : register(b1) { float4 uvrect; float4 opts; float4 colour[3]; };
Texture2D img : register(t0);
Texture2D lut : register(t1);
SamplerState ls : register(s0);
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uvrect.xy + t * uvrect.zw;
    return o;
}
float4 psmain(O i) : SV_Target {
    float4 c = 0;
    int n = max((int)opts.z, 1);
    float2 px = fwidth(i.uv);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) c += img.SampleLevel(ls, i.uv + px * ((float2(x, y) + 0.5) / n - 0.5), 0);
    c /= n * n;
    c.rgb *= opts.w;
    if (opts.x > 0) c.rgb = float3(lut.Sample(ps, float2(c.r, 0.5)).r, lut.Sample(ps, float2(c.g, 0.5)).g, lut.Sample(ps, float2(c.b, 0.5)).b);
    // colour[0].w: the rows hold a colour matrix, applied to linear colour
    if (colour[0].w > 0) {
        float3x3 m = float3x3(colour[0].xyz, colour[1].xyz, colour[2].xyz);
        c.rgb = pow(saturate(mul(m, pow(saturate(c.rgb), 2.2))), 1 / 2.2);
    }
    return float4(c.rgb, opts.y > 0 ? c.a : 1);
}
)";

        // HDR10 output: the frame with the panel over it, its highlights stretched towards the display's peak
        const char* s_HDRHLSL = R"(
cbuffer P : register(b1) { float4 p0; float4 p1; };
Texture2D frame : register(t0);
Texture2D ui : register(t1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = t;
    return o;
}
static const float3 kLum = float3(0.2126, 0.7152, 0.0722);
static const float3x3 k709To2020 = {0.6274, 0.3293, 0.0433, 0.0691, 0.9195, 0.0114, 0.0164, 0.0880, 0.8956};
// gamma 2.2 as SDR monitors show it; sRGB's linear toe lifts the darks
float3 to_linear(float3 c) {
    return pow(c, 2.2);
}
// inverse Reinhard on luminance so hues keep: the brighter, the more it gains, white reaches most
float3 expand(float3 c, float most) {
    return c / (1 - dot(c, kLum) * (1 - 1 / most));
}
float3 pq(float3 nits) {
    float3 y = pow(saturate(nits / 10000), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);
}
// p0: SDR white nits, peak nits
float4 hdr10(O i) : SV_Target {
    int3 px = int3(i.p.xy, 0);
    float3 f = min(expand(to_linear(frame.Load(px).rgb), max(p0.y / p0.x, 1)) * p0.x, p0.y);
    float4 u = ui.Load(px);
    float3 panel = to_linear(u.a > 0 ? u.rgb / u.a : 0) * p0.x;
    return float4(pq(mul(k709To2020, lerp(f, panel, u.a))), 1);
}
)";

        // the output showing monitor mon, false when no adapter has it
        bool findOutput(IDXGIFactory4* factory, HMONITOR mon, DXGI_OUTPUT_DESC1& desc)
        {
            ComPtr<IDXGIAdapter1> adapter;
            for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++)
            {
                ComPtr<IDXGIOutput> output;
                for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++)
                {
                    ComPtr<IDXGIOutput6> output6;
                    if (FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc)))
                        continue;
                    if (desc.Monitor == mon)
                        return true;
                }
            }
            return false;
        }

        // Windows' SDR content brightness on monitor mon, in nits
        float sdrWhiteNits(HMONITOR mon)
        {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            UINT32 path_count = 0;
            UINT32 mode_count = 0;
            if (!GetMonitorInfoW(mon, &info))
                return s_DefaultPaperNits;
            if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS)
            {
                return s_DefaultPaperNits;
            }
            std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
            std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
            LONG queried = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr);
            if (queried != ERROR_SUCCESS)
                return s_DefaultPaperNits;
            for (UINT32 i = 0; i < path_count; i++)
            {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
                source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
                source.header.size = sizeof(source);
                source.header.adapterId = paths[i].sourceInfo.adapterId;
                source.header.id = paths[i].sourceInfo.id;
                if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS)
                    continue;
                if (std::wcscmp(source.viewGdiDeviceName, info.szDevice) != 0)
                    continue;
                DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
                white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
                white.header.size = sizeof(white);
                white.header.adapterId = paths[i].targetInfo.adapterId;
                white.header.id = paths[i].targetInfo.id;
                if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS)
                    break;
                return float(white.SDRWhiteLevel) * s_SDRWhiteUnit;
            }
            return s_DefaultPaperNits;
        }

        const char* s_DepthHLSL = R"(
#ifdef MS
Texture2DMS<float> img : register(t0);
#else
Texture2D<float> img : register(t0);
#endif
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float psmain(O i) : SV_Depth {
#ifdef MS
    uint w, h, n;
    img.GetDimensions(w, h, n);
    return img.Load(int2(i.uv * float2(w, h)), 0);
#else
    return img.SampleLevel(ps, i.uv, 0);
#endif
}
)";

        float bits(uint32_t v)
        {
            float f;
            std::memcpy(&f, &v, 4);
            return f;
        }

        void color(uint32_t argb, float* o)
        {
            o[0] = ((argb >> 16) & 255) / 255.0f;
            o[1] = ((argb >> 8) & 255) / 255.0f;
            o[2] = (argb & 255) / 255.0f;
            o[3] = (argb >> 24) / 255.0f;
        }

        D3D12_BLEND blend(uint32_t v, bool alpha)
        {
            switch (v)
            {
            case 0:
                return D3D12_BLEND_ZERO;
            case 1:
                return D3D12_BLEND_ONE;
            case 0x300:
                return alpha ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_SRC_COLOR;
            case 0x301:
                return alpha ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_INV_SRC_COLOR;
            case 0x302:
                return D3D12_BLEND_SRC_ALPHA;
            case 0x303:
                return D3D12_BLEND_INV_SRC_ALPHA;
            case 0x304:
                return D3D12_BLEND_DEST_ALPHA;
            case 0x305:
                return D3D12_BLEND_INV_DEST_ALPHA;
            case 0x306:
                return alpha ? D3D12_BLEND_DEST_ALPHA : D3D12_BLEND_DEST_COLOR;
            case 0x307:
                return alpha ? D3D12_BLEND_INV_DEST_ALPHA : D3D12_BLEND_INV_DEST_COLOR;
            case 0x308:
                return D3D12_BLEND_SRC_ALPHA_SAT;
            case 0x8001:
            case 0x8003:
                return D3D12_BLEND_BLEND_FACTOR;
            case 0x8002:
            case 0x8004:
                return D3D12_BLEND_INV_BLEND_FACTOR;
            default:
                return D3D12_BLEND_ONE;
            }
        }

        D3D12_BLEND_OP blendOp(uint32_t v)
        {
            switch (v)
            {
            case 0x800A:
                return D3D12_BLEND_OP_SUBTRACT;
            case 0x800B:
                return D3D12_BLEND_OP_REV_SUBTRACT;
            case 0x8007:
                return D3D12_BLEND_OP_MIN;
            case 0x8008:
                return D3D12_BLEND_OP_MAX;
            default:
                return D3D12_BLEND_OP_ADD;
            }
        }

        D3D12_COMPARISON_FUNC cmp(uint32_t v)
        {
            uint32_t n = v >= 0x200 && v <= 0x207 ? v - 0x200 : 7;
            return D3D12_COMPARISON_FUNC(n + 1);
        }

        D3D12_STENCIL_OP stencilOp(uint32_t v)
        {
            switch (v)
            {
            case 0:
                return D3D12_STENCIL_OP_ZERO;
            case 0x1E01:
                return D3D12_STENCIL_OP_REPLACE;
            case 0x1E02:
                return D3D12_STENCIL_OP_INCR_SAT;
            case 0x1E03:
                return D3D12_STENCIL_OP_DECR_SAT;
            case 0x150A:
                return D3D12_STENCIL_OP_INVERT;
            case 0x8507:
                return D3D12_STENCIL_OP_INCR;
            case 0x8508:
                return D3D12_STENCIL_OP_DECR;
            default:
                return D3D12_STENCIL_OP_KEEP;
            }
        }

        // The game's 2D layer (menus, text, HUD) leaves oPos.w at 0: screen space. Clamped to 2^-64 its clip space
        // coordinates are near 1e-20 and AMD drops parts of those draws; w = 1 draws the same, as XYZRHW does
        std::string vertexProgram(const VertexShader& vs, uint16_t regs, uint64_t decode)
        {
            const std::string clamp = "    p.w = magclamp(p.w);\n";
            const std::string screen_space = "    p.w = p.w == 0 ? 1 : magclamp(p.w);\n";
            std::string src = VertexProgramHlsl(vs.program, regs, decode);
            size_t at = src.find(clamp);
            if (at != std::string::npos)
                src.replace(at, clamp.size(), screen_space);
            return src;
        }

        // A small draw whose every float2 input lies in 0..1: sprites, HUD pieces, text. Upscaled, the far edge's last half
        // texel is drawn too and wrap blends in the opposite edge (thin lines on HUD sprites); clamp takes the edge texel.
        bool unitTexcoords(const Assembled& a)
        {
            constexpr float kLo = -1e-4f;
            constexpr float kHi = 1.0001f;
            constexpr uint32_t kSmallDrawVertices = 4096;
            if (!a.vertices.empty() || !a.vertex_count || a.vertex_count > kSmallDrawVertices)
                return false;
            bool any = false;
            for (int r = 0; r < 16; r++)
            {
                const VertexElement& e = a.elements[size_t(r)];
                if (!(a.regs >> r & 1) || e.format != DXGI_FORMAT_R32G32_FLOAT)
                    continue;
                const VertexBuffer& vb = a.buffers[e.buffer];
                if (!vb.src || !vb.stride || uint64_t(a.vertex_count) * vb.stride > vb.bytes)
                    return false;
                for (uint32_t v = 0; v < a.vertex_count; v++)
                {
                    float uv[2];
                    std::memcpy(uv, vb.src + size_t(v) * vb.stride + e.offset, sizeof(uv));
                    if (!(uv[0] >= kLo && uv[0] <= kHi && uv[1] >= kLo && uv[1] <= kHi))
                        return false;
                }
                any = true;
            }
            return any;
        }

        constexpr uint32_t s_TaddressWrap = 1;
        constexpr uint32_t s_TaddressClamp = 3;

        // UnitTexcoords only changes stages that wrap
        bool anyStageWraps(const State& s)
        {
            for (const auto& t : s.tss)
            {
                if (t[kTssAddressU] == s_TaddressWrap || t[kTssAddressV] == s_TaddressWrap)
                    return true;
            }
            return false;
        }

        D3D12_TEXTURE_ADDRESS_MODE address(uint32_t v)
        {
            switch (v)
            {
            case 2:
                return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
            case 3:
            case 5:
                return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            case 4:
                return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            default:
                return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            }
        }

        DXGI_FORMAT hostFormat(Host h)
        {
            switch (h)
            {
            case Host::BC1:
                return DXGI_FORMAT_BC1_UNORM;
            case Host::BC2:
                return DXGI_FORMAT_BC2_UNORM;
            case Host::BC3:
                return DXGI_FORMAT_BC3_UNORM;
            case Host::R32F:
                return DXGI_FORMAT_R32_FLOAT;
            default:
                return DXGI_FORMAT_B8G8R8A8_UNORM;
            }
        }

        constexpr uint32_t s_FmtD16 = 0x2C;    // D3DFMT_D16
        constexpr uint32_t s_FmtLinD16 = 0x30; // D3DFMT_LIN_D16

        // TexInfo::shadow of a depth texture
        uint8_t shadowDepthKind(uint32_t format)
        {
            return format == s_FmtD16 || format == s_FmtLinD16 ? 2 : 1;
        }

        // bytes per row of a 32 bit surface in guest memory, rounded to 64
        uint32_t guestPitch(uint32_t width)
        {
            return (width * 4 + 63) & ~63u;
        }

        // rows of a texture upload start D3D12_TEXTURE_DATA_PITCH_ALIGNMENT apart
        uint32_t uploadPitch(uint32_t row_bytes)
        {
            return (row_bytes + 255) & ~255u;
        }

        D3D12_RESOURCE_DESC bufferDesc(uint64_t bytes)
        {
            D3D12_RESOURCE_DESC bd{};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bd.Width = bytes;
            bd.Height = 1;
            bd.DepthOrArraySize = 1;
            bd.MipLevels = 1;
            bd.SampleDesc.Count = 1;
            bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            return bd;
        }

        // one level, one sample: callers set Flags where they differ
        D3D12_RESOURCE_DESC texture2DDesc(DXGI_FORMAT fmt, uint64_t w, uint32_t h)
        {
            D3D12_RESOURCE_DESC td{};
            td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            td.Width = w;
            td.Height = h;
            td.DepthOrArraySize = 1;
            td.MipLevels = 1;
            td.Format = fmt;
            td.SampleDesc.Count = 1;
            return td;
        }

        // MemSig hashes a surface up to kSigWholeMax bytes whole, a bigger one as evenly spaced samples
        constexpr uint32_t s_SigWholeMax = 65536;
        constexpr uint32_t s_SigSamples = 64;
        constexpr uint32_t s_SigSampleBytes = 64;

        uint64_t memSig(uint32_t data, uint32_t total)
        {
            const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(data));
            uint64_t sig = Hash(&total, sizeof(total));
            s_Perf.Sigs++;
            s_Perf.SigBytes += total <= s_SigWholeMax ? total : s_SigSamples * s_SigSampleBytes;
            if (total <= s_SigWholeMax)
                return Hash(p, total, sig);
            for (uint32_t i = 0; i < s_SigSamples; i++)
            {
                const uint8_t* sample = p + uint64_t(total - s_SigSampleBytes) * i / (s_SigSamples - 1);
                sig = Hash(sample, s_SigSampleBytes, sig);
            }
            return sig;
        }

        // MemSig samples a big surface and misses small writes (XFONT text): after a Sync every byte is compared
        bool changed(const Target& t)
        {
            if (t.drawn || t.read.empty())
                return false;
            uint32_t row = t.gw * 4;
            uint32_t pitch = guestPitch(t.gw);
            const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
            for (uint32_t y = 0; y < t.gh; y++)
            {
                if (std::memcmp(p + size_t(y) * pitch, &t.read[size_t(y) * row], row))
                    return true;
            }
            return false;
        }

        // a lock alone proves nothing, reads lock too: only changed bytes mean the CPU wrote it
        bool latchCPUWrite(Target& t)
        {
            uint64_t e = DirtyEpoch(t.data);
            if (e <= t.epoch)
                return false;
            t.epoch = e;
            uint64_t sig = memSig(t.data, t.bytes);
            if (sig == t.sig && !changed(t))
                return false;
            t.sig = sig;
            return true;
        }

        uint32_t ms(const Target& t)
        {
            return t.res->GetDesc().SampleDesc.Count;
        }

        struct Tex
        {
            ComPtr<ID3D12Resource> Res;
            TextureDesc D;
            DXGI_FORMAT Fmt = DXGI_FORMAT_UNKNOWN;
            uint32_t Levels = 1;
            uint64_t Sig = 0;
            uint64_t Frame = 0;
            uint64_t Palette = 0; // hash of the colours a P8 texture was decoded with
            uint8_t Flags = 0;    // Extension::Decoded's
        };

        struct PsoKey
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
            DXGI_FORMAT RTV = s_BGRA;      // the target's format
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
            bool Rt[4] = {};             // stage samples a render target
            float K[4] = { 1, 1, 1, 1 }; // Extension::Sample's k
            float Wide[4] = {};          // host texels per console texel of a target read into a smaller one, 0 otherwise
            bool Blur[4] = {};           // wide for a blur between small targets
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

        class D3D12Backend final : public Backend, public Context
        {
        public:
            bool Init(uint32_t width, uint32_t height) override;
            void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) override;
            void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override;
            void drawInternal(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices);
            void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override;
            void Present(const Surface& front) override;
            void Sync(uint32_t data, uint32_t size) override;
            void SyncLate(uint32_t data) override;
            bool DeliverLate(uint32_t data) override;
            void RecordLate(uint32_t data) override;
            void Flush() override;
            void SetGamma(const uint8_t* ramp) override;
            void WaitGpuFrame(uint64_t n) override;

            ID3D12Device* Device() override
            {
                return m_Dev.Get();
            }

            ID3D12GraphicsCommandList* List() override
            {
                return m_Cl.Get();
            }

            void Release(ComPtr<ID3D12Resource> r) override
            {
                currentFrame().Garbage.push_back(std::move(r));
            }

            D3D12_CPU_DESCRIPTOR_HANDLE View(const Target& t) override
            {
                return cpu(m_RTVHeap.Get(), t.view, m_RTVInc);
            }

            void Unbind() override
            {
                m_BoundRt = m_BoundDs = nullptr;
            }

            void Capture(Target& t, const char* tag, float mul) override;

            void GuestSize(uint32_t& w, uint32_t& h) const override
            {
                w = m_GuestW;
                h = m_GuestH;
            }

            uint64_t Presents() const override
            {
                return m_Presents;
            }

        private:
            struct Frame
            {
                ComPtr<ID3D12CommandAllocator> Alloc;
                ComPtr<ID3D12Resource> Upload;
                uint8_t* Map = nullptr;
                uint64_t Used = 0;
                uint64_t Fence = 0;
                std::vector<ComPtr<ID3D12Resource>> Garbage;
                std::vector<ComPtr<IUnknown>> OutputReferences;
                std::unordered_map<std::uint64_t, std::shared_ptr<void>> VideoLeases;
                uint32_t SRV = 0;
            };

            struct Alloc
            {
                ID3D12Resource* Res;
                uint64_t Off;
                uint8_t* CPU;
                D3D12_GPU_VIRTUAL_ADDRESS GPU;
            };

            Alloc upload(uint64_t size, uint64_t align = 256);

            Frame& currentFrame()
            {
                return m_Frames[m_Frame % s_Frames];
            }

            uint32_t allocSRVSlots(uint32_t n);

            D3D12_CPU_DESCRIPTOR_HANDLE cpu(ID3D12DescriptorHeap* h, uint32_t i, uint32_t inc)
            {
                auto c = h->GetCPUDescriptorHandleForHeapStart();
                c.ptr += size_t(i) * inc;
                return c;
            }

            D3D12_GPU_DESCRIPTOR_HANDLE gpu(ID3D12DescriptorHeap* h, uint32_t i, uint32_t inc)
            {
                auto g = h->GetGPUDescriptorHandleForHeapStart();
                g.ptr += uint64_t(i) * inc;
                return g;
            }

            void Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want) override;
            void begin();
            void submit(bool wait);
            void waitFence(uint64_t value);
            void setFullViewport(uint32_t w, uint32_t h);
            void setBlitTarget(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h);

            // a surface's place in targets_: its key, console size and entry, end when it has none
            struct TargetSlot
            {
                uint32_t Data;
                uint64_t Key;
                uint32_t Gw;
                uint32_t Gh;
                std::unordered_map<uint64_t, Target>::iterator It;
                bool Sized; // the entry is there at the surface's size
            };

            Target* findTarget(const Surface& s, bool depth);
            Target* ensureTarget(const Surface& s, bool depth);
            // ensureTarget's steps, in call order
            TargetSlot findTargetSlot(const Surface& s, bool depth, uint64_t alt);
            void releaseTarget(std::unordered_map<uint64_t, Target>::iterator it);
            bool createTargetResource(Target& t, const Surface& s);
            bool createTargetView(Target& t);
            // uploadTarget, then its step
            void uploadTarget(Target& t, const Surface& s);
            ComPtr<ID3D12Resource> createPixelTexture(const std::vector<uint8_t>& px, uint32_t pitch, uint32_t w, uint32_t h);

            void Blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], bool gamma, bool alpha, uint32_t taps = 1, float mul = 1, DXGI_FORMAT rtv = s_BGRA) override
            {
                blit(src, fmt, uvrect, BlitOptions{ .Gamma = gamma, .Alpha = alpha, .Taps = taps, .Mul = mul, .RTV = rtv });
            }

            void blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], const BlitOptions& o);
            uint32_t ensureBlitSamplers();
            void drawFullScreen(ID3D12PipelineState* pso, D3D12_GPU_VIRTUAL_ADDRESS cb, uint32_t srv_slot, std::optional<uint32_t> sampler_slot = {});
            ID3D12Resource* Feedback(Target& t) override;
            ID3D12Resource* flat(Target& t, D3D12_RESOURCE_STATES*& st);
            uint32_t samples(uint32_t want);

            void resolve(Target& t)
            {
                if (t.range != 1 && m_Ext)
                    m_Ext->Resolve(*this, t);
            }

            void Pass(const char* hlsl, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8], float blend) override
            {
                pass(hlsl, "vs", entry, rtv, rh, w, h, src, fmt, p, blend);
            }

            // pass, then its step
            void drawPass(ID3D12PipelineState* pipeline, D3D12_CPU_DESCRIPTOR_HANDLE view, uint32_t width, uint32_t height, ID3D12Resource* const textures[3], const DXGI_FORMAT formats[3], const float constants[8], float blend);
            bool pass(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8], float blend);
            ID3D12PipelineState* ensurePassPipeline(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv, float blend);
            bool bindTargets(const State& s);
            bool depthCopy(const State& s);
            bool depthPass(ID3D12Resource* src, uint32_t src_samples, D3D12_CPU_DESCRIPTOR_HANDLE dh, uint32_t w, uint32_t h, uint32_t samples);
            ID3D12PipelineState* ensureDepthCopyPipeline(bool ms, uint32_t samples);
            Target* m_DrawRt = nullptr; // the draw's targets, the bound ones go when a texture's copy is drawn
            Target* m_DrawDs = nullptr;
            // Draw, in call order, each callee right after its caller
            bool assembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices, Assembled& a);
            void ensureVertexShader(const State& s, const Assembled& a, DrawShaders& sh);
            bool bindStageTexturesAndTargets(const State& s, DrawTextures& stages);
            ID3D12Resource* bindTexture(const State& s, int stage, DrawTextures& stages);
            ID3D12Resource* bindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, bool box, DrawTextures& stages);
            ID3D12Resource* bindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi, DrawTextures& stages);
            bool createTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, uint64_t key);
            void uploadTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint8_t* p, const uint32_t* colours, bool same);
            ID3D12Resource* bindVideoTexture(const TextureDesc& descriptor);
            void uploadTextureLevel(Tex& tx, uint32_t f, uint32_t l, std::span<const uint8_t> px, uint32_t pitch);
            void ensurePixelShader(const PixelKey& pk, DrawShaders& sh, const d3d::MaterialPrograms& materials);
            void buildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, PsoKey& k);
            void keyDepthStencil(const State& s, const Assembled& a, PsoKey& k);
            ID3D12PipelineState* ensurePipeline(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps);
            void fillPipelineDesc(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps, D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) const;
            float targetScale() const; // host pixels per console pixel of the bound target
            float renderTargetShift(const State& s, const DrawShaders& sh) const;
            void uploadConstants(const State& s, const DrawShaders& sh, const PsoKey& k, const DrawTextures& stages, GuestExtent size, DrawConstants& c);
            void fillTextureConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages, DrawConstants& c);
            void fillTexelConstants(int i, const TextureDesc& d, const DrawTextures& stages, DrawConstants& c);
            void captureDraw(const State& s, uint32_t prim, uint32_t count, const PsoKey& k, const DrawConstants& c, const DrawTextures& stages);
            void captureTextures(const State& s, const DrawTextures& stages);
            void endDrawCapture(const State& s, const Assembled& a, uint32_t count, const DrawConstants& c);
            void captureInputs(const State& s, const Assembled& a, const DrawConstants& c);
            void captureShaders(const State& s, const Assembled& a, const DrawShaders& sh, const PixelKey& pk, const d3d::MaterialPrograms& materials);
            void captureShader(const char* kind, uint64_t key, const std::string& src);
            void setTextureViewsAndSamplers(const State& s, const Assembled& a, DrawTextures& stages);
            uint32_t ensureStageSamplers(const State& s, const DrawTextures& stages, bool clamp);
            void setViewportScissor(const State& s, GuestExtent guest);
            void setBlendFactorStencilRef(const State& s);
            void drawGeometry(const Assembled& a);
            void uploadVertexBuffers(const Assembled& a);
            // shaders by source hash: compile returns the bytecode and sets hash
            ID3DBlob* compile(const std::string& src, const char* entry, const char* profile, uint64_t& hash);
            // blit's pipeline
            ID3D12PipelineState* ensureBlitPipeline(DXGI_FORMAT rtv, bool over, uint32_t samples);
            D3D12_GRAPHICS_PIPELINE_STATE_DESC fullScreenPipelineDesc(ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT rtv) const;
            // Init, in order, each callee right after its caller
            bool createDevice();
            bool createSwapChain(HWND hwnd);
            void createHeaps();
            uint32_t createHeap(D3D12_DESCRIPTOR_HEAP_TYPE t, uint32_t n, bool visible, ComPtr<ID3D12DescriptorHeap>& out);
            void createBackBufferViews();
            bool createRootSignature();
            void createFrames();
            void createGammaLUT();
            void loadSettings();
            // Present, in call order, each callee right after its caller
            void finishCapture(const Surface& front);
            void startCapture();
            void updateHDRDisplay();
            void resizeSwap();
            bool resizeBackBuffers(uint32_t w, uint32_t h, DXGI_FORMAT fmt, DXGI_COLOR_SPACE_TYPE space);
            void uploadGammaRamp();
            void drawFrame(Target* t, uint32_t bi);
            ID3D12Resource* prepareShownFrame(Target* t);
            ID3D12Resource* applyFrameEffect(ID3D12Resource* input, DXGI_FORMAT format, uint32_t width, uint32_t height);
            bool buildFrameEffect(const blackout::FrameProgram& program, DXGI_FORMAT format, uint32_t width, uint32_t height);
            void releaseEffectTargets();
            bool createEffectImage(ComPtr<ID3D12Resource>& texture, const blackout::FrameImage& image);
            void drawSDRFrame(Target* t, ID3D12Resource* r, D3D12_CPU_DESCRIPTOR_HANDLE bb);
            bool ensureOutTargets();
            bool createOutTarget(int i, DXGI_FORMAT fmt);
            void drawHDRFrame(Target* t, ID3D12Resource* r, D3D12_CPU_DESCRIPTOR_HANDLE bb);
            void blitFrame(Target& t, ID3D12Resource* r, DXGI_FORMAT rtv);
            void recordOutputPasses(D3D12_CPU_DESCRIPTOR_HANDLE destination);
            std::uint64_t m_OutputRevision{ UINT64_MAX };
            std::vector<std::weak_ptr<const blackout::OutputPass>> m_OutputPasses;
            void renderUI();

            D3D12_CPU_DESCRIPTOR_HANDLE outView(int i)
            {
                return cpu(m_RTVHeap.Get(), s_RTVCount + s_Frames + i, m_RTVInc);
            }

            void releaseOldTextures();
            void resetFrame();
            void countFPS();
            void applySettings();

            float Scale() const override
            {
                return m_Scale;
            }

            ComPtr<ID3D12Resource> shrink(ID3D12Resource* src, D3D12_RESOURCE_STATES& st, DXGI_FORMAT fmt, uint32_t w, uint32_t h, const ShrinkOptions& o = {});
            bool readBack(ID3D12Resource* res, uint32_t w, uint32_t h, std::vector<uint8_t>& out);

            // a resource capSave shrinks to w x h and writes, in state *state, colour times mul
            struct CapImage
            {
                ID3D12Resource* Res;
                D3D12_RESOURCE_STATES* State;
                DXGI_FORMAT Fmt;
                uint32_t W;
                uint32_t H;
                float Mul = 1;
            };

            void capSave(const CapImage& img, const char* name);
            void capSave(Target& t, const char* name, float mul);
            void capStep(const Surface& rt);

            // Clear's arguments past the state
            struct ClearArgs
            {
                uint32_t Count;
                const uint8_t* Rects;
                uint32_t Flags;
                uint32_t Color;
                float Z;
                uint32_t Stencil;
            };

            void clearTarget(Target& t, const State& s, const ClearArgs& c, std::vector<D3D12_RECT>& rs);

            // Copy's guest lists: count src_rects, dst_points 0 or one per rect
            struct CopyList
            {
                uint32_t Count;
                uint32_t SrcRects;
                uint32_t DstPoints;
            };

            void copyByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t, const CopyList& l);
            void copyByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t, const CopyList& l);

            // the target as a guest sized BGRA copy source, and the shrunk copy that holds it when it is not one already
            struct CopySource
            {
                ID3D12Resource* Res;
                ComPtr<ID3D12Resource> Down;
            };

            CopySource prepareCopySource(Target& t, const ShrinkOptions& o);
            // RecordLate's steps, under late_lock_
            struct Late;
            void resetLate(Late& l, const Target& t);
            ID3D12Resource* prepareLateSource(Target& t, Late& l);
            void recordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src);

            ComPtr<IDXGIFactory4> m_Factory;
            ComPtr<ID3D12Device> m_Dev;
            ComPtr<ID3D12CommandQueue> m_Queue;
            ComPtr<IDXGISwapChain3> m_Swap;
            ComPtr<ID3D12Resource> m_Bb[s_Frames];
            ComPtr<ID3D12Fence> m_Fence;
            HANDLE m_Event = nullptr;
            uint64_t m_FenceValue = 0;
            Frame m_Frames[s_Frames];
            uint64_t m_Frame = 0;
            ComPtr<ID3D12GraphicsCommandList> m_Cl;
            ComPtr<ID3D12DescriptorHeap> m_SRVHeap;
            ComPtr<ID3D12DescriptorHeap> m_SmpHeap;
            ComPtr<ID3D12DescriptorHeap> m_RTVHeap;
            ComPtr<ID3D12DescriptorHeap> m_DSVHeap;
            ComPtr<ID3D12DescriptorHeap> m_UIHeap;
            uint32_t m_SRVInc = 0;
            uint32_t m_SmpInc = 0;
            uint32_t m_RTVInc = 0;
            uint32_t m_DSVInc = 0;
            std::vector<uint32_t> m_FreeRTV;
            std::vector<uint32_t> m_FreeDSV;
            ComPtr<ID3D12RootSignature> m_Root;
            std::unordered_map<uint64_t, ComPtr<ID3DBlob>> m_Blobs;
            std::unordered_map<uint64_t, uint64_t> m_ShaderSrc; // vertex and pixel program keys to source hash
            std::unordered_map<uint64_t, ComPtr<ID3D12PipelineState>> m_Psos;
            std::unordered_map<uint64_t, uint32_t> m_Samplers;
            uint32_t m_SmpUsed = 0;
            std::unordered_map<uint64_t, Target> m_Targets;
            std::unordered_map<uint64_t, Tex> m_Textures; // by data address, a P8 texture's with its palette's above
            std::shared_ptr<const blackout::VideoTexture> m_VideoProvider;
            std::shared_ptr<const blackout::VideoSurfaceProvider> m_VideoSurfaces;
            Tex m_VideoTexture;
            uint64_t m_VideoSerial{}, m_LastVideoPresent{};
            std::unordered_map<uint64_t, ComPtr<ID3D12PipelineState>> m_BlitPsos;
            Extension* m_Ext = nullptr;
            // one frame capture: every draw in a text file, each target as the frame leaves it, the textures it read
            bool m_PauseRequested = false, m_PauseFlash = false, m_PauseActive = false;
            uint64_t m_PauseCanvasFrame = UINT64_MAX;
            ComPtr<ID3D12Resource> m_PauseBackground;
            D3D12_RESOURCE_STATES m_PauseBackgroundState = D3D12_RESOURCE_STATE_COPY_DEST;
            Target m_PauseOutput;
            void releasePausedScene();
            void pauseOverlay(const State& s, bool enabled);
            void selectSurfaceDensity(Target& target, bool foreground, bool discard);
            bool exchangeSurface(Target& target, PresentationSurface& storage, bool discard);
            void releaseAlternate(PresentationSurface& storage);
            std::unordered_map<Target*, PresentationSurface> m_PresentationSurfaces;
            std::uint32_t m_ForegroundTarget{};
            bool configureCanvas(Target& canvas, std::uint32_t width, std::uint32_t height, std::uint32_t samples);
            void readLayerSampling();
            ID3D12Resource* sceneBackground(Target& target, D3D12_RESOURCE_STATES*& state);
            bool m_IncludeForeground = true;
            bool m_SceneEffect = false;
            bool m_ScenePending = false;
            std::shared_ptr<const blackout::FrameEffect> m_FrameProvider;
            const blackout::FrameProgram* m_FrameProgram{};
            void copyToCanvas(ID3D12Resource* source, D3D12_RESOURCE_STATES& state, Target& canvas);
            D3D12_VIEWPORT presentationViewport() const;
            FILE* m_Cap = nullptr;
            std::filesystem::path m_CapDir;
            uint32_t m_CapI = 0;
            uint32_t m_CapRt = 0;
            std::vector<std::array<uint32_t, 26>> m_CapLights;
            std::unordered_set<uint64_t> m_CapSh;
            ComPtr<ID3D12Resource> m_Lut;
            D3D12_RESOURCE_STATES m_LutState = D3D12_RESOURCE_STATE_COPY_DEST;
            uint8_t m_Ramp[768] = {};
            bool m_RampDirty = false;
            bool m_Gamma = false;
            Target* m_BoundRt = nullptr;
            Target* m_BoundDs = nullptr;
            uint32_t m_GuestW = 640;
            uint32_t m_GuestH = 480;
            uint32_t m_BbW = 0;
            uint32_t m_BbH = 0;
            float m_Scale = 1.0f;
            std::shared_ptr<const blackout::RasterSampling> m_RasterSampling;
            uint32_t m_MSAA = 1;    // samples in use
            uint32_t m_MSAASet = 0; // the setting they came from
            uint32_t m_DrawList = UINT32_MAX;

            // surfaces locked without a wait: copies in flight, the newest finished one goes to guest memory
            struct Late
            {
                ComPtr<ID3D12Resource> Rb[s_Frames];
                ComPtr<ID3D12Resource> Down;
                D3D12_RESOURCE_STATES DownState = D3D12_RESOURCE_STATE_COPY_SOURCE;
                uint64_t Fence[s_Frames] = {};
                uint64_t Frame[s_Frames] = {};
                uint64_t Delivered = 0;
                uint32_t Gw = 0;
                uint32_t Gh = 0;
                uint32_t RowPitch = 0;
                uint32_t Next = 0;
            };

            std::unordered_map<uint32_t, Late> m_Late;
            std::mutex m_LateLock;                                   // DeliverLate runs on the title's thread
            std::atomic<uint64_t> m_PresentsSeen{ 0 };               // presents_ for DeliverLate
            std::atomic<uint64_t> m_PresentFence[s_Frames + 1] = {}; // by presents_, for WaitGpuFrame
            Assembled m_Asm;                                         // kept between draws for its buffers
            bool m_Tearing = false;
            // HDR10 output: the window's display, the output asked and in use, the frame and panel targets it draws first
            HMONITOR m_HDRMon = nullptr;
            bool m_HDRDisplay = false;
            bool m_HDRWant = false;
            bool m_HDROut = false;
            float m_PaperNits = s_DefaultPaperNits;
            float m_PeakNits = s_DefaultPeakNits;
            ComPtr<ID3D12Resource> m_Out[s_OutTargets];
            D3D12_RESOURCE_STATES m_OutState[s_OutTargets] = {};
            uint32_t m_OutW = 0;
            uint32_t m_OutH = 0;

            struct EffectTarget
            {
                ComPtr<ID3D12Resource> Texture;
                D3D12_RESOURCE_STATES State = D3D12_RESOURCE_STATE_RENDER_TARGET;
                DXGI_FORMAT Format{};
                D3D12_CPU_DESCRIPTOR_HANDLE View{};
                ID3D12PipelineState* Pipeline{};
            };

            std::vector<EffectTarget> m_EffectTargets;
            std::vector<ComPtr<ID3D12Resource>> m_EffectImages;
            ComPtr<ID3D12DescriptorHeap> m_EffectViews;
            std::shared_ptr<const blackout::FrameEffect> m_EffectProvider;
            const blackout::FrameProgram* m_EffectProgram{};
            uint32_t m_EffectWidth{}, m_EffectHeight{};
            DXGI_FORMAT m_EffectFormat{};
            bool m_EffectReady{};
            uint64_t m_Presents = 0;
            double m_FPS = 0;
            std::chrono::steady_clock::time_point m_FPST = std::chrono::steady_clock::now();
            uint64_t m_FPSN = 0;
        };

        bool D3D12Backend::Init(uint32_t width, uint32_t height)
        {
            d3d::MaterialPrograms::initialize();
            m_GuestW = width;
            m_GuestH = height;
            HWND hwnd = static_cast<HWND>(app::Window());
            if (!createDevice())
                return false;
            if (!createSwapChain(hwnd))
                return false;
            createHeaps();
            createBackBufferViews();
            if (!createRootSignature())
                return false;
            createFrames();
            createGammaLUT();
            prompts::prepareUIAtlas();
            ImGui_ImplDX12_Init(m_Dev.Get(), s_Frames, DXGI_FORMAT_B8G8R8A8_UNORM, m_UIHeap.Get(), m_UIHeap->GetCPUDescriptorHandleForHeapStart(), m_UIHeap->GetGPUDescriptorHandleForHeapStart());
            loadSettings();
            begin();
            LOGI("d3d12: %ux%u guest, %ux%u window, render scale %.3f", width, height, m_BbW, m_BbH, m_Scale);
            return true;
        }

        bool D3D12Backend::createDevice()
        {
            if (GetEnvironmentVariableW(L"XBE_D3D12_DEBUG", nullptr, 0))
            {
                ComPtr<ID3D12Debug> dbg;
                if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg))))
                    dbg->EnableDebugLayer();
            }
            if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&m_Factory))))
                return false;
            // dedicated GPU first on hybrid laptops
            ComPtr<IDXGIFactory6> f6;
            ComPtr<IDXGIAdapter1> adapter;
            if (SUCCEEDED(m_Factory.As(&f6)))
            {
                f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            }
            if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_Dev))) &&
                FAILED(D3D12CreateDevice((adapter = nullptr).Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_Dev))))
            {
                LOGE("d3d12: no device");
                return false;
            }
            DXGI_ADAPTER_DESC1 ad{};
            if (adapter)
                adapter->GetDesc1(&ad);
            LOGI("d3d12: adapter %ls", adapter ? ad.Description : L"default");
            D3D12_COMMAND_QUEUE_DESC qd{};
            qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            m_Dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&m_Queue));
            ComPtr<IDXGIFactory5> f5;
            BOOL tear = FALSE;
            if (SUCCEEDED(m_Factory.As(&f5)))
                f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof(tear));
            m_Tearing = tear;
            return true;
        }

        bool D3D12Backend::createSwapChain(HWND hwnd)
        {
            RECT rc;
            GetClientRect(hwnd, &rc);
            m_BbW = std::max<LONG>(rc.right - rc.left, 1);
            m_BbH = std::max<LONG>(rc.bottom - rc.top, 1);
            DXGI_SWAP_CHAIN_DESC1 sd{};
            sd.Width = m_BbW;
            sd.Height = m_BbH;
            sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            sd.SampleDesc.Count = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.BufferCount = s_Frames;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            sd.Flags = m_Tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
            ComPtr<IDXGISwapChain1> sc1;
            if (FAILED(m_Factory->CreateSwapChainForHwnd(m_Queue.Get(), hwnd, &sd, nullptr, nullptr, &sc1)))
            {
                LOGE("d3d12: no swap chain");
                return false;
            }
            m_Factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
            sc1.As(&m_Swap);
            return true;
        }

        uint32_t D3D12Backend::createHeap(D3D12_DESCRIPTOR_HEAP_TYPE t, uint32_t n, bool visible, ComPtr<ID3D12DescriptorHeap>& out)
        {
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type = t;
            hd.NumDescriptors = n;
            hd.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
            m_Dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&out));
            return m_Dev->GetDescriptorHandleIncrementSize(t);
        }

        // RTVs: the targets' pool, then the back buffers, the output targets
        void D3D12Backend::createHeaps()
        {
            constexpr uint32_t kRtvTotal = s_RTVCount + s_Frames + s_OutTargets;
            m_SRVInc = createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, s_SRVCount, true, m_SRVHeap);
            m_SmpInc = createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, s_SamplerCount, true, m_SmpHeap);
            m_RTVInc = createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kRtvTotal, false, m_RTVHeap);
            m_DSVInc = createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, s_DSVCount, false, m_DSVHeap);
            createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, true, m_UIHeap);
            for (uint32_t i = s_RTVCount; i-- > 0;) m_FreeRTV.push_back(i);
            for (uint32_t i = s_DSVCount; i-- > 0;) m_FreeDSV.push_back(i);
        }

        void D3D12Backend::createBackBufferViews()
        {
            for (int i = 0; i < s_Frames; i++)
            {
                m_Swap->GetBuffer(i, IID_PPV_ARGS(&m_Bb[i]));
                m_Dev->CreateRenderTargetView(m_Bb[i].Get(), nullptr, cpu(m_RTVHeap.Get(), s_RTVCount + i, m_RTVInc));
            }
        }

        bool D3D12Backend::createRootSignature()
        {
            D3D12_DESCRIPTOR_RANGE ranges[2] = {};
            ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            ranges[0].NumDescriptors = 4;
            ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
            ranges[1].NumDescriptors = 4;
            D3D12_ROOT_PARAMETER params[5] = {};
            params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            params[0].Descriptor.ShaderRegister = 0;
            params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            params[1].Descriptor.ShaderRegister = 1;
            for (int i = 0; i < 2; i++)
            {
                params[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                params[2 + i].DescriptorTable.NumDescriptorRanges = 1;
                params[2 + i].DescriptorTable.pDescriptorRanges = &ranges[i];
                params[2 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            }
            D3D12_ROOT_SIGNATURE_DESC rsd{};
            params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            params[4].Constants = { 2, 0, 16 };
            params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
            rsd.NumParameters = UINT(std::size(params));
            rsd.pParameters = params;
            rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
            ComPtr<ID3DBlob> rs;
            ComPtr<ID3DBlob> err;
            if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rs, &err)))
                return false;
            m_Dev->CreateRootSignature(0, rs->GetBufferPointer(), rs->GetBufferSize(), IID_PPV_ARGS(&m_Root));
            return true;
        }

        void D3D12Backend::createFrames()
        {
            for (auto& f : m_Frames)
            {
                m_Dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.Alloc));
                D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_UPLOAD };
                D3D12_RESOURCE_DESC bd = bufferDesc(s_UploadSize);
                m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&f.Upload));
                f.Upload->Map(0, nullptr, reinterpret_cast<void**>(&f.Map));
            }
            m_Dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_Fence));
            m_Event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            m_Dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_Frames[0].Alloc.Get(), nullptr, IID_PPV_ARGS(&m_Cl));
        }

        // gamma ramp as a 256 x 1 lookup
        void D3D12Backend::createGammaLUT()
        {
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
            D3D12_RESOURCE_DESC td = texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, 256, 1);
            m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_Lut));
        }

        void D3D12Backend::readLayerSampling()
        {
            const auto layers = mods::service<blackout::LayerSampling>(blackout::LayerSamplingService);
            m_FrameProvider = mods::service<blackout::FrameEffect>(blackout::FrameEffectService);
            m_FrameProgram = m_FrameProvider ? m_FrameProvider->select() : nullptr;
            m_IncludeForeground = !layers || layers->includesForeground();
            m_SceneEffect = !m_IncludeForeground && m_FrameProgram && layers->Effect == m_FrameProvider.get();
            m_ScenePending = false;
        }

        void D3D12Backend::loadSettings()
        {
            m_Scale = app::RenderScale(m_GuestH);
            readLayerSampling();
            m_RasterSampling = mods::service<blackout::RasterSampling>(blackout::RasterSamplingService);
            m_MSAASet = m_RasterSampling ? m_RasterSampling->sceneSamples() : 0;
            m_MSAA = samples(m_MSAASet);
            m_Ext = g_extension.get();
            if (m_Ext)
            {
                m_Ext->Settings();
                m_Ext->Reset(*this);
            }
        }

        void D3D12Backend::begin()
        {
            ID3D12DescriptorHeap* heaps[] = { m_SRVHeap.Get(), m_SmpHeap.Get() };
            m_Cl->SetDescriptorHeaps(2, heaps);
            m_Cl->SetGraphicsRootSignature(m_Root.Get());
            m_BoundRt = m_BoundDs = nullptr;
        }

        void D3D12Backend::submit(bool wait)
        {
            m_Cl->Close();
            ID3D12CommandList* lists[] = { m_Cl.Get() };
            m_Queue->ExecuteCommandLists(1, lists);
            m_Queue->Signal(m_Fence.Get(), ++m_FenceValue);
            Frame& f = currentFrame();
            f.Fence = m_FenceValue;
            if (wait)
            {
                waitFence(m_FenceValue);
                f.Alloc->Reset();
                f.Garbage.clear();
                f.VideoLeases.clear();
                f.OutputReferences.clear();
                f.Used = 0;
                m_Cl->Reset(f.Alloc.Get(), nullptr);
                begin();
            }
        }

        void D3D12Backend::Flush()
        {
            submit(true);
        }

        void D3D12Backend::waitFence(uint64_t value)
        {
            m_Fence->SetEventOnCompletion(value, m_Event);
            WaitForSingleObject(m_Event, INFINITE);
        }

        void D3D12Backend::setFullViewport(uint32_t w, uint32_t h)
        {
            D3D12_VIEWPORT vp{ 0, 0, float(w), float(h), 0, 1 };
            D3D12_RECT scissor{ 0, 0, LONG(w), LONG(h) };
            m_Cl->RSSetViewports(1, &vp);
            m_Cl->RSSetScissorRects(1, &scissor);
        }

        // one w x h colour target for a blit, the draw's bound targets forgotten
        void D3D12Backend::setBlitTarget(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h)
        {
            m_Cl->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
            m_BoundRt = m_BoundDs = nullptr;
            setFullViewport(w, h);
        }

        D3D12Backend::Alloc D3D12Backend::upload(uint64_t size, uint64_t align)
        {
            Frame& f = currentFrame();
            s_Perf.Upload += size;
            uint64_t o = (f.Used + align - 1) & ~(align - 1);
            if (o + size <= s_UploadSize)
            {
                f.Used = o + size;
                return { f.Upload.Get(), o, f.Map + o, f.Upload->GetGPUVirtualAddress() + o };
            }
            // too big for the ring: a buffer of its own, released with the frame
            s_Perf.Overflow++;
            ComPtr<ID3D12Resource> r;
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_UPLOAD };
            constexpr uint64_t kOwnAlign = 0x10000; // a committed buffer's size granularity
            D3D12_RESOURCE_DESC bd = bufferDesc((size + kOwnAlign - 1) & ~(kOwnAlign - 1));
            m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&r));
            uint8_t* p = nullptr;
            r->Map(0, nullptr, reinterpret_cast<void**>(&p));
            f.Garbage.push_back(r);
            return { r.Get(), 0, p, r->GetGPUVirtualAddress() };
        }

        uint32_t D3D12Backend::allocSRVSlots(uint32_t n)
        {
            Frame& f = currentFrame();
            const uint32_t per = s_SRVCount / s_Frames;
            if (f.SRV + n > per)
            {
                LOG_FIRST(4, "d3d12: descriptor ring wrapped within a frame");
                f.SRV = 0;
            }
            uint32_t i = uint32_t(m_Frame % s_Frames) * per + f.SRV;
            f.SRV += n;
            return i;
        }

        void D3D12Backend::Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want)
        {
            if (cur == want)
                return;
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = r;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = cur;
            b.Transition.StateAfter = want;
            m_Cl->ResourceBarrier(1, &b);
            cur = want;
        }

        // targets_ key of a surface's colour or depth target
        uint64_t targetMapKey(uint32_t data, bool depth)
        {
            return uint64_t(data) << 1 | (depth ? 1 : 0);
        }

        // a resized target gives back its view and its resources
        void D3D12Backend::releaseTarget(std::unordered_map<uint64_t, Target>::iterator it)
        {
            if (auto alternate = m_PresentationSurfaces.find(&it->second); alternate != m_PresentationSurfaces.end())
            {
                releaseAlternate(alternate->second);
                m_PresentationSurfaces.erase(alternate);
            }
            if (m_BoundRt == &it->second || m_BoundDs == &it->second)
                m_BoundRt = m_BoundDs = nullptr;
            (it->second.depth ? m_FreeDSV : m_FreeRTV).push_back(it->second.view);
            currentFrame().Garbage.push_back(it->second.res);
            if (it->second.fb)
                currentFrame().Garbage.push_back(it->second.fb);
            m_Targets.erase(it);
        }

        // the host texture of a new target, at render scale or the extension's; the scene and its depth multisampled
        bool D3D12Backend::createTargetResource(Target& t, const Surface& s)
        {
            float sc = m_Scale;
            if (m_Ext)
                m_Ext->MakeTarget(s, t.depth, t.gw, t.gh, sc, t.fmt);
            t.w = std::max(1u, uint32_t(std::lround(t.gw * sc)));
            t.h = std::max(1u, uint32_t(std::lround(t.gh * sc)));
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
            D3D12_RESOURCE_DESC td = texture2DDesc(DXGI_FORMAT_UNKNOWN, t.w, t.h);
            // the game's small maps and blur chain stay as they are
            td.SampleDesc.Count = t.gw == m_GuestW && t.gh == m_GuestH ? m_MSAA : 1;
            D3D12_CLEAR_VALUE cv{};
            if (t.depth)
            {
                td.Format = sceneDepthResourceFormat();
                td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
                cv.Format = sceneDepthDSVFormat();
                cv.DepthStencil.Depth = 1;
                t.state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            }
            else
            {
                td.Format = t.fmt;
                td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                cv.Format = td.Format;
                t.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
            }
            if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, t.state, &cv, IID_PPV_ARGS(&t.res))))
            {
                LOGE("d3d12: no %ux%u target with %u samples", t.w, t.h, td.SampleDesc.Count);
                return false;
            }
            return true;
        }

        // a view from the free pool, cleared; false when the pool is empty
        bool D3D12Backend::createTargetView(Target& t)
        {
            auto& pool = t.depth ? m_FreeDSV : m_FreeRTV;
            if (pool.empty())
                return false;
            t.view = pool.back();
            pool.pop_back();
            if (t.depth)
            {
                D3D12_DEPTH_STENCIL_VIEW_DESC dv{};
                dv.Format = sceneDepthDSVFormat();
                bool ms = gpu::ms(t) > 1;
                dv.ViewDimension = ms ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
                m_Dev->CreateDepthStencilView(t.res.Get(), &dv, cpu(m_DSVHeap.Get(), t.view, m_DSVInc));
                float one = 1;
                m_Cl->ClearDepthStencilView(cpu(m_DSVHeap.Get(), t.view, m_DSVInc), D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, one, 0, 0, nullptr);
            }
            else
            {
                m_Dev->CreateRenderTargetView(t.res.Get(), nullptr, cpu(m_RTVHeap.Get(), t.view, m_RTVInc));
                float black[4] = { 0, 0, 0, 0 };
                m_Cl->ClearRenderTargetView(cpu(m_RTVHeap.Get(), t.view, m_RTVInc), black, 0, nullptr);
            }
            return true;
        }

        // alt: the extension's bits of the key
        D3D12Backend::TargetSlot D3D12Backend::findTargetSlot(const Surface& s, bool depth, uint64_t alt)
        {
            TargetSlot slot;
            slot.Data = mem::VirtualFromPhysical(s.data);
            slot.Key = targetMapKey(slot.Data, depth) | alt;
            SurfaceSize(s, slot.Gw, slot.Gh);
            slot.It = m_Targets.find(slot.Key);
            slot.Sized = slot.It != m_Targets.end() && slot.It->second.gw == slot.Gw && slot.It->second.gh == slot.Gh;
            return slot;
        }

        // the surface's target at its size, null when there is none
        Target* D3D12Backend::findTarget(const Surface& s, bool depth)
        {
            if (!s.header)
                return nullptr;
            uint64_t alt = 0;
            if (m_Ext && !m_Ext->TargetKey(s, depth, alt))
                return nullptr;
            TargetSlot slot = findTargetSlot(s, depth, alt);
            if (!slot.Sized)
                return nullptr;
            return &slot.It->second;
        }

        // the surface's target, made again at its size when that changed
        Target* D3D12Backend::ensureTarget(const Surface& s, bool depth)
        {
            if (!s.header)
                return nullptr;
            uint64_t alt = 0;
            if (m_Ext && !m_Ext->TargetKey(s, depth, alt))
                return nullptr;
            TargetSlot slot = findTargetSlot(s, depth, alt);
            if (slot.Sized)
                return &slot.It->second;
            if (slot.It != m_Targets.end())
                releaseTarget(slot.It);
            Target t;
            t.depth = depth;
            t.gw = slot.Gw;
            t.gh = slot.Gh;
            if (!createTargetResource(t, s))
                return nullptr;
            s_Perf.Targets++;
            // an empty pool drops the new resource with t
            if (!createTargetView(t))
                return nullptr;
            t.data = slot.Data;
            t.bytes = guestPitch(slot.Gw) * slot.Gh;
            if (depth)
                t.bytes = slot.Gw * slot.Gh * 4;
            t.epoch = DirtyEpoch(slot.Data);
            t.sig = memSig(slot.Data, t.bytes);
            Target& ref = m_Targets[slot.Key];
            ref = std::move(t);
            return &ref;
        }

        // the sample count the adapter has for the scene's formats, the one asked for or the next under it
        uint32_t D3D12Backend::samples(uint32_t want)
        {
            uint32_t n = std::clamp(want, 1u, 8u);
            auto has = [&](DXGI_FORMAT f)
            {
                D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{ f, n };
                HRESULT hr = m_Dev->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof(q));
                return SUCCEEDED(hr) && q.NumQualityLevels;
            };
            while (n > 1 && !(has(s_BGRA) && has(sceneDepthDSVFormat()))) n--;
            LOGI("d3d12: MSAA %ux (asked %u)", n, want);
            return n;
        }

        uint32_t simpleState(const State& s, uint32_t method)
        {
            return s.simple[method >> 2];
        }

        bool D3D12Backend::bindTargets(const State& s)
        {
            if (m_PauseActive && m_PauseFlash)
            {
                Transition(m_PauseOutput.res.Get(), m_PauseOutput.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                auto handle = cpu(m_RTVHeap.Get(), m_PauseOutput.view, m_RTVInc);
                m_Cl->OMSetRenderTargets(1, &handle, FALSE, nullptr);
                m_BoundRt = &m_PauseOutput;
                m_BoundDs = nullptr;
                return true;
            }
            Target* rt = ensureTarget(s.rt, false);
            if (rt && rt->gw == m_GuestW && rt->gh == m_GuestH)
            {
                const bool depthIndependent = !s.rs[kRsStencilEnable] && (!s.rs[kRsZEnable] || (!simpleState(s, kMZWriteEnable) && cmp(simpleState(s, kMZFunc)) == D3D12_COMPARISON_FUNC_ALWAYS));
                selectSurfaceDensity(*rt, m_ForegroundTarget && s.rt.data == m_ForegroundTarget && depthIndependent, false);
            }
            Target* ds = s.rs[kRsZEnable] || s.rs[kRsStencilEnable] ? ensureTarget(s.zs, true) : nullptr;
            if (rt && ds && (rt->w != ds->w || rt->h != ds->h || ms(*rt) != ms(*ds)))
                ds = nullptr;
            if (!rt && !ds)
                return false;
            if (rt)
            {
                if (latchCPUWrite(*rt))
                    uploadTarget(*rt, s.rt);
                Transition(rt->res.Get(), rt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                rt->drawn = true;
            }
            if (ds)
            {
                Transition(ds->res.Get(), ds->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                ds->drawn = true;
            }
            if (rt != m_BoundRt || ds != m_BoundDs)
            {
                D3D12_CPU_DESCRIPTOR_HANDLE rh = rt ? cpu(m_RTVHeap.Get(), rt->view, m_RTVInc) : D3D12_CPU_DESCRIPTOR_HANDLE{};
                D3D12_CPU_DESCRIPTOR_HANDLE dh = ds ? cpu(m_DSVHeap.Get(), ds->view, m_DSVInc) : D3D12_CPU_DESCRIPTOR_HANDLE{};
                m_Cl->OMSetRenderTargets(rt ? 1 : 0, rt ? &rh : nullptr, FALSE, ds ? &dh : nullptr);
                m_BoundRt = rt;
                m_BoundDs = ds;
            }
            return true;
        }

        // a depth buffer drawn as colour into another depth buffer's memory: copied as depth
        bool D3D12Backend::depthCopy(const State& s)
        {
            TextureDesc d;
            if (!s.rt.header || !s.textures[0] || !Describe(s.textures[0], d) || Format(d.format).depth || d.cube ||
                d.depth != 1)
            {
                return false;
            }
            auto di = m_Targets.find(targetMapKey(mem::VirtualFromPhysical(s.rt.data), true));
            auto si = m_Targets.find(targetMapKey(d.data, true));
            if (di == m_Targets.end() || si == m_Targets.end() || di == si)
                return false;
            Target& dst = di->second;
            Target& src = si->second;
            D3D12_RESOURCE_STATES* st;
            ID3D12Resource* from = flat(src, st);
            if (!from)
                return false;
            if (m_Cap)
                fprintf(m_Cap, "%04u depth copy %08X to %08X\n", m_CapI++, src.data, dst.data);
            Transition(from, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            Transition(dst.res.Get(), dst.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            if (!depthPass(from, 1, cpu(m_DSVHeap.Get(), dst.view, m_DSVInc), dst.w, dst.h, ms(dst)))
                return false;
            dst.drawn = true;
            return true;
        }

        // depthPass's pipeline, kept in blit_psos_: writes depth only, always passing; null when it can't be made
        ID3D12PipelineState* D3D12Backend::ensureDepthCopyPipeline(bool ms, uint32_t samples)
        {
            auto& pso = m_BlitPsos[~(uint64_t(ms) | uint64_t(samples) << 1)];
            if (pso)
                return pso.Get();
            std::string hlsl = std::string(ms ? "#define MS\n" : "") + s_DepthHLSL;
            uint64_t hash;
            ID3DBlob* vs = compile(hlsl, "vs", "vs_5_0", hash);
            ID3DBlob* ps = compile(hlsl, "psmain", "ps_5_0", hash);
            if (!vs || !ps)
                return nullptr;
            D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
            p.pRootSignature = m_Root.Get();
            p.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
            p.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
            p.SampleMask = UINT_MAX;
            p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            p.RasterizerState.DepthClipEnable = TRUE;
            p.DepthStencilState.DepthEnable = TRUE;
            p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            p.DSVFormat = sceneDepthDSVFormat();
            p.SampleDesc.Count = samples;
            if (FAILED(m_Dev->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&pso))))
                return nullptr;
            return pso.Get();
        }

        // src's depth over the w x h depth target at dh, a multisampled src's first sample
        bool D3D12Backend::depthPass(ID3D12Resource* src, uint32_t src_samples, D3D12_CPU_DESCRIPTOR_HANDLE dh, uint32_t w, uint32_t h, uint32_t samples)
        {
            bool ms = src_samples > 1;
            ID3D12PipelineState* pso = ensureDepthCopyPipeline(ms, samples);
            if (!pso)
                return false;
            m_Cl->OMSetRenderTargets(0, nullptr, FALSE, &dh);
            setFullViewport(w, h);
            uint32_t slot = allocSRVSlots(1);
            D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format = sceneDepthSRVFormat();
            sv.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
            sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            if (!ms)
                sv.Texture2D.MipLevels = 1;
            m_Dev->CreateShaderResourceView(src, &sv, cpu(m_SRVHeap.Get(), slot, m_SRVInc));
            Alloc cb = upload(256, 256);
            drawFullScreen(pso, cb.GPU, slot);
            m_BoundRt = m_BoundDs = nullptr;
            return true;
        }

        // the pixels the CPU changed since the last Sync, opaque, the rest 0; t.read takes them
        std::vector<uint8_t> latchCPUChanges(Target& t)
        {
            std::vector<uint8_t> px(t.read.size(), 0);
            uint32_t guest_pitch = guestPitch(t.gw);
            const uint8_t* guest = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
            for (uint32_t y = 0; y < t.gh; y++)
            {
                for (uint32_t x = 0; x < t.gw; x++)
                {
                    const uint8_t* c = guest + size_t(y) * guest_pitch + x * 4;
                    size_t i = (size_t(y) * t.gw + x) * 4;
                    if (!std::memcmp(c, &t.read[i], 4))
                        continue;
                    std::memcpy(&t.read[i], c, 4);
                    std::memcpy(&px[i], c, 3);
                    px[i + 3] = 255;
                }
            }
            return px;
        }

        // BGRA pixels into a new w x h texture, left as a shader resource
        ComPtr<ID3D12Resource> D3D12Backend::createPixelTexture(const std::vector<uint8_t>& px, uint32_t pitch, uint32_t w, uint32_t h)
        {
            ComPtr<ID3D12Resource> tex;
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
            D3D12_RESOURCE_DESC td = texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, w, h);
            m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
            uint32_t row = uploadPitch(w * 4);
            Alloc a = upload(uint64_t(row) * h, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            for (uint32_t y = 0; y < h; y++) std::memcpy(a.CPU + size_t(y) * row, &px[size_t(y) * pitch], w * 4);
            D3D12_TEXTURE_COPY_LOCATION dst{ tex.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
            D3D12_TEXTURE_COPY_LOCATION src{ a.Res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
            src.PlacedFootprint.Offset = a.Off;
            src.PlacedFootprint.Footprint = { DXGI_FORMAT_B8G8R8A8_UNORM, w, h, 1, row };
            m_Cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
            Transition(tex.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            return tex;
        }

        // CPU pixels of a color surface into its host target, scaled
        void D3D12Backend::uploadTarget(Target& t, const Surface& s)
        {
            s_Perf.Rtups++;
            TextureDesc d;
            if (!Describe(s.header, d) || Format(d.format).depth)
                return;
            std::vector<uint8_t> px;
            uint32_t pitch;
            // after a Sync only the pixels the CPU changed go over the picture, which stays at render scale
            bool over = !t.drawn && d.width == t.gw && d.height == t.gh && t.read.size() == size_t(t.gw) * t.gh * 4;
            if (over)
            {
                LOG_FIRST(4, "d3d12: CPU pixels drawn over target %08X", t.data);
                pitch = t.gw * 4;
                px = latchCPUChanges(t);
            }
            else
            {
                DecodeLevel(d, 0, 0, static_cast<const uint8_t*>(kernel::HostPtr(d.data)), nullptr, px, pitch);
            }
            ComPtr<ID3D12Resource> tex = createPixelTexture(px, pitch, d.width, d.height);
            Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            setBlitTarget(cpu(m_RTVHeap.Get(), t.view, m_RTVInc), t.w, t.h);
            float uv[4] = { 0, 0, 1, 1 };
            float mul = 1 / t.range;
            blit(tex.Get(), s_BGRA, uv, { .Alpha = true, .Mul = mul, .RTV = t.fmt, .Over = over, .Samples = ms(t) });
            currentFrame().Garbage.push_back(tex);
            t.epoch = DirtyEpoch(t.data);
            t.sig = memSig(t.data, t.bytes);
        }

        // samplers_ key of the full screen passes' samplers, apart from the stage samplers' hashed keys
        constexpr uint64_t s_BlitSamplerKey = 0xB117;

        // four clamp samplers: linear at slot 0, point at slots 1 to 3
        uint32_t D3D12Backend::ensureBlitSamplers()
        {
            uint64_t key = s_BlitSamplerKey;
            auto it = m_Samplers.find(key);
            uint32_t si;
            if (it == m_Samplers.end())
            {
                if (m_SmpUsed + 4 > s_SamplerCount)
                {
                    m_Samplers.clear();
                    m_SmpUsed = 0;
                }
                si = m_SmpUsed;
                m_SmpUsed += 4;
                for (int i = 0; i < 4; i++)
                {
                    D3D12_SAMPLER_DESC sd{};
                    sd.Filter = i == 0 ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
                    sd.AddressU = sd.AddressV = sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                    sd.MaxLOD = D3D12_FLOAT32_MAX;
                    m_Dev->CreateSampler(&sd, cpu(m_SmpHeap.Get(), si + i, m_SmpInc));
                }
                m_Samplers[key] = si;
            }
            else
            {
                si = it->second;
            }
            return si;
        }

        // the full screen triangle: cb at b0 and b1, views at srv_slot; without a sampler slot ensureBlitSamplers gives it
        void D3D12Backend::drawFullScreen(ID3D12PipelineState* pso, D3D12_GPU_VIRTUAL_ADDRESS cb, uint32_t srv_slot, std::optional<uint32_t> sampler_slot)
        {
            m_Cl->SetPipelineState(pso);
            m_Cl->SetGraphicsRootConstantBufferView(0, cb);
            m_Cl->SetGraphicsRootConstantBufferView(1, cb);
            m_Cl->SetGraphicsRootDescriptorTable(2, gpu(m_SRVHeap.Get(), srv_slot, m_SRVInc));
            // without a slot the passes take the blit samplers, looked up at this point as they always were
            uint32_t si = sampler_slot ? *sampler_slot : ensureBlitSamplers();
            m_Cl->SetGraphicsRootDescriptorTable(3, gpu(m_SmpHeap.Get(), si, m_SmpInc));
            m_Cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_Cl->DrawInstanced(3, 1, 0, 0);
        }

        void D3D12Backend::blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], const BlitOptions& o)
        {
            uint32_t slot = allocSRVSlots(2);
            D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format = fmt;
            sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sv.Texture2D.MipLevels = 1;
            m_Dev->CreateShaderResourceView(src, &sv, cpu(m_SRVHeap.Get(), slot, m_SRVInc));
            sv.Format = s_BGRA;
            m_Dev->CreateShaderResourceView(m_Lut.Get(), &sv, cpu(m_SRVHeap.Get(), slot + 1, m_SRVInc));
            uint32_t si = ensureBlitSamplers();
            Alloc cb = upload(256, 256);
            float c[20] = { uvrect[0], uvrect[1], uvrect[2], uvrect[3],
                            o.Gamma ? 1.0f : 0.0f, o.Alpha ? 1.0f : 0.0f, float(o.Taps), o.Mul };
            if (o.Colour)
            {
                for (int row = 0; row < 3; row++) std::memcpy(c + 8 + row * 4, o.Colour + row * 3, 3 * sizeof(float));
                c[11] = 1.0f;
            }
            std::memcpy(cb.CPU, c, sizeof(c));
            drawFullScreen(ensureBlitPipeline(o.RTV, o.Over, o.Samples), cb.GPU, slot, si);
        }

        ID3DBlob* D3D12Backend::compile(const std::string& source, const char* entry, const char* profile, uint64_t& hash)
        {
            const std::string src = portableShaderHlsl(source);
            // one source can hold several entry points
            uint64_t profile_seed = Hash(profile, std::strlen(profile));
            uint64_t entry_seed = Hash(entry, std::strlen(entry), profile_seed);
            hash = Hash(src.data(), src.size(), entry_seed);
            auto it = m_Blobs.find(hash);
            if (it != m_Blobs.end())
                return it->second.Get();
            ComPtr<ID3DBlob> code;
            ComPtr<ID3DBlob> err;
            PerfScope perf_compile{ s_Perf.Compile };
            s_Perf.Shaders++;
            HRESULT hr = D3DCompile(src.data(), src.size(), nullptr, nullptr, nullptr, entry, profile, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err);
            if (FAILED(hr))
            {
                LOGE("d3d12: %s compile failed: %s", profile, err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
                LOGE("%s", src.c_str());
                m_Blobs[hash] = nullptr;
                return nullptr;
            }
            m_Blobs[hash] = code;
            return code.Get();
        }

        // a full screen pass's pipeline: solid, no culling, one target, writing all channels; callers set the blend
        D3D12_GRAPHICS_PIPELINE_STATE_DESC D3D12Backend::fullScreenPipelineDesc(ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT rtv) const
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
            d.pRootSignature = m_Root.Get();
            d.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
            d.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
            d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            d.SampleMask = UINT_MAX;
            d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            d.RasterizerState.DepthClipEnable = TRUE;
            d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            d.NumRenderTargets = 1;
            d.RTVFormats[0] = rtv;
            d.SampleDesc.Count = 1;
            return d;
        }

        ID3D12PipelineState* D3D12Backend::ensureBlitPipeline(DXGI_FORMAT rtv, bool over, uint32_t samples)
        {
            auto& pso = m_BlitPsos[uint64_t(rtv) | uint64_t(over) << 32 | uint64_t(samples) << 40];
            if (pso)
                return pso.Get();
            uint64_t h;
            ID3DBlob* vs = compile(s_BlitHLSL, "vs", "vs_5_0", h);
            ID3DBlob* ps = compile(s_BlitHLSL, "psmain", "ps_5_0", h);
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d = fullScreenPipelineDesc(vs, ps, rtv);
            if (over)
            {
                auto& blend = d.BlendState.RenderTarget[0];
                // premultiplied colour, the target keeps its alpha
                blend.BlendEnable = TRUE;
                blend.SrcBlend = D3D12_BLEND_ONE;
                blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
                blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
                blend.DestBlendAlpha = D3D12_BLEND_ONE;
                blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            }
            d.SampleDesc.Count = samples;
            m_Dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso));
            return pso.Get();
        }

        // pass's pipeline for the shader, kept in blit_psos_; null when it can't be made
        ID3D12PipelineState* D3D12Backend::ensurePassPipeline(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv, float blend)
        {
            uint64_t seed = uint64_t(rtv) << 1 | (blend >= 0 ? 1 : 0);
            uint64_t source_seed = Hash(hlsl, std::strlen(hlsl), seed);
            uint64_t entry_seed = Hash(entry, std::strlen(entry), source_seed);
            auto& pso = m_BlitPsos[Hash(vs_entry, std::strlen(vs_entry), entry_seed)];
            if (pso)
                return pso.Get();
            uint64_t hv;
            uint64_t hp;
            ID3DBlob* vs = compile(hlsl, vs_entry, "vs_5_0", hv);
            ID3DBlob* ps = compile(hlsl, entry, "ps_5_0", hp);
            if (!vs || !ps)
                return nullptr;
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d = fullScreenPipelineDesc(vs, ps, rtv);
            if (blend >= 0)
            {
                auto& b = d.BlendState.RenderTarget[0];
                b.BlendEnable = TRUE;
                b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_BLEND_FACTOR;
                b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_INV_BLEND_FACTOR;
                b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            }
            if (FAILED(m_Dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
                return nullptr;
            return pso.Get();
        }

        bool D3D12Backend::pass(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8], float blend)
        {
            ID3D12PipelineState* pso = ensurePassPipeline(hlsl, vs_entry, entry, rtv, blend);
            if (!pso)
                return false;
            drawPass(pso, rh, w, h, src, fmt, p, blend);
            return true;
        }

        void D3D12Backend::drawPass(ID3D12PipelineState* pso, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8], float blend)
        {
            uint32_t slot = allocSRVSlots(4);
            for (int i = 0; i < 4; i++)
            {
                D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
                sv.Format = i < 3 && src[i] ? fmt[i] : s_BGRA;
                sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                sv.Texture2D.MipLevels = 1;
                m_Dev->CreateShaderResourceView(i < 3 ? src[i] : nullptr, &sv, cpu(m_SRVHeap.Get(), slot + i, m_SRVInc));
            }
            Alloc cb = upload(256, 256);
            std::memcpy(cb.CPU, p, 8 * sizeof(float));
            m_Cl->OMSetRenderTargets(1, &rh, FALSE, nullptr);
            setFullViewport(w, h);
            if (blend >= 0)
            {
                float f[4] = { blend, blend, blend, blend };
                m_Cl->OMSetBlendFactor(f);
            }
            drawFullScreen(pso, cb.GPU, slot);
            m_BoundRt = m_BoundDs = nullptr;
        }

        // a single sample copy of the target to read: while drawing to it, or of a multisampled one
        ID3D12Resource* D3D12Backend::Feedback(Target& t)
        {
            uint32_t samples = ms(t);
            // every write takes a multisampled target out of this state: the last copy still holds
            D3D12_RESOURCE_STATES read = t.depth ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
                                                 : D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
            if (t.fb && samples > 1 && t.state == read)
            {
                Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                return t.fb.Get();
            }
            if (!t.fb)
            {
                D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
                D3D12_RESOURCE_DESC td = t.res->GetDesc();
                td.SampleDesc.Count = 1;
                td.Alignment = 0;
                if (!t.depth)
                    td.Flags = D3D12_RESOURCE_FLAG_NONE;
                t.fb_state = t.depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_COPY_DEST;
                if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, t.fb_state, nullptr, IID_PPV_ARGS(&t.fb))))
                {
                    return nullptr;
                }
            }
            if (t.depth)
            {
                if (m_FreeDSV.empty())
                    return nullptr;
                Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                D3D12_DEPTH_STENCIL_VIEW_DESC dv{};
                dv.Format = sceneDepthDSVFormat();
                dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
                // borrows the next free view without taking it, only for this recording
                D3D12_CPU_DESCRIPTOR_HANDLE dh = cpu(m_DSVHeap.Get(), m_FreeDSV.back(), m_DSVInc);
                m_Dev->CreateDepthStencilView(t.fb.Get(), &dv, dh);
                if (!depthPass(t.res.Get(), samples, dh, t.w, t.h, 1))
                {
                    Release(std::move(t.fb));
                    return nullptr;
                }
                Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                return t.fb.Get();
            }
            bool ms = samples > 1;
            Transition(t.res.Get(), t.state, ms ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : D3D12_RESOURCE_STATE_COPY_SOURCE);
            Transition(t.fb.Get(), t.fb_state, ms ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_COPY_DEST);
            if (ms)
            {
                m_Cl->ResolveSubresource(t.fb.Get(), 0, t.res.Get(), 0, t.fmt);
            }
            else
            {
                m_Cl->CopyResource(t.fb.Get(), t.res.Get());
            }
            Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            return t.fb.Get();
        }

        // what a read of the target takes, in state st: the target itself, or a multisampled one's single sample copy
        ID3D12Resource* D3D12Backend::flat(Target& t, D3D12_RESOURCE_STATES*& st)
        {
            bool ms = gpu::ms(t) > 1;
            st = ms ? &t.fb_state : &t.state;
            return ms ? Feedback(t) : t.res.Get();
        }

        // the key's vertex attributes, ATTR0 to ATTR15 in register order; returns how many
        uint32_t fillInputLayout(const PsoKey& k, D3D12_INPUT_ELEMENT_DESC el[16])
        {
            uint32_t n = 0;
            for (uint32_t r = 0; r < 16; r++)
            {
                if (!((k.Regs >> r) & 1))
                    continue;
                uint32_t e = k.Elements[r];
                el[n++] = { "ATTR", r, DXGI_FORMAT(e & 0xFF), (e >> 8) & 0xFF, e >> 16,
                            D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 };
            }
            return n;
        }

        D3D12_PRIMITIVE_TOPOLOGY_TYPE topologyType(uint32_t topo)
        {
            switch (topo)
            {
            case 0:
                return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
            case 1:
                return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
            default:
                return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            }
        }

        constexpr uint32_t s_FillWireframe = 0x1B01; // D3DFILL_WIREFRAME
        constexpr uint32_t s_CullCw = 0x900;         // D3DCULL_CW

        void fillDepthStencilDesc(const PsoKey& k, D3D12_DEPTH_STENCIL_DESC& ds)
        {
            ds.DepthEnable = k.Zen;
            ds.DepthWriteMask = k.Zwrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            ds.DepthFunc = cmp(k.Zfunc);
            ds.StencilEnable = k.Sten;
            ds.StencilReadMask = UINT8(k.Smask);
            ds.StencilWriteMask = UINT8(k.Swmask);
            D3D12_DEPTH_STENCILOP_DESC so{ stencilOp(k.Sfail), stencilOp(k.Szfail), stencilOp(k.Spass), cmp(k.Sfunc) };
            ds.FrontFace = ds.BackFace = so;
        }

        // everything of the pipeline but its input layout
        void D3D12Backend::fillPipelineDesc(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps, D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) const
        {
            d.pRootSignature = m_Root.Get();
            d.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
            d.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
            auto& b = d.BlendState.RenderTarget[0];
            b.BlendEnable = k.Blend;
            b.SrcBlend = blend(k.Src, false);
            b.DestBlend = blend(k.Dst, false);
            b.BlendOp = blendOp(k.Op);
            b.SrcBlendAlpha = blend(k.Src, true);
            b.DestBlendAlpha = blend(k.Dst, true);
            b.BlendOpAlpha = blendOp(k.Op);
            b.RenderTargetWriteMask = UINT8(k.Wmask);
            d.SampleMask = UINT_MAX;
            d.RasterizerState.FillMode = k.Fill == s_FillWireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
            d.RasterizerState.CullMode = k.Cull ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
            d.RasterizerState.FrontCounterClockwise = k.Ccw;
            d.RasterizerState.DepthBias = k.Zbias;
            d.RasterizerState.SlopeScaledDepthBias = k.Zslope;
            d.RasterizerState.DepthClipEnable = !k.Unclipped;
            d.RasterizerState.MultisampleEnable = k.MSAA != 0;
            fillDepthStencilDesc(k, d.DepthStencilState);
            d.PrimitiveTopologyType = topologyType(k.Topo);
            d.NumRenderTargets = k.HasRt ? 1 : 0;
            d.RTVFormats[0] = k.HasRt ? DXGI_FORMAT(k.Rtfmt) : DXGI_FORMAT_UNKNOWN;
            d.DSVFormat = k.HasDs ? sceneDepthDSVFormat() : DXGI_FORMAT_UNKNOWN;
            d.SampleDesc.Count = std::max(k.MSAA, 1u);
        }

        ID3D12PipelineState* D3D12Backend::ensurePipeline(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps)
        {
            uint64_t h = Hash(&k, sizeof(k));
            auto it = m_Psos.find(h);
            if (it != m_Psos.end())
                return it->second.Get();
            D3D12_INPUT_ELEMENT_DESC el[16];
            uint32_t n = fillInputLayout(k, el);
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
            d.InputLayout = { el, n };
            fillPipelineDesc(k, vs, ps, d);
            ComPtr<ID3D12PipelineState> pso;
            s_Perf.Psos++;
            if (FAILED(m_Dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
                LOGE("d3d12: pipeline creation failed");
            m_Psos[h] = pso;
            return pso.Get();
        }

        TexKind textureKind(const TextureDesc& d)
        {
            if (d.cube)
                return kTexCube;
            if (d.depth > 1)
                return kTex3D;
            return kTex2D;
        }

        constexpr float s_UpscaledMin = 1.01f; // host texels per console texel past rounding: the target is upscaled

        ID3D12Resource* D3D12Backend::bindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, bool box, DrawTextures& stages)
        {
            TexInfo& info = stages.Info[stage];
            D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.Sv[stage];
            if (&t == m_DrawDs)
                return nullptr;
            bool feedback = &t == m_DrawRt;
            stages.Rt[stage] = true;
            info.flags |= kTexTarget;
            if (!t.depth && latchCPUWrite(t))
            {
                Surface su;
                su.header = s.textures[size_t(stage)];
                uploadTarget(t, su);
            }
            info.kind = kTex2D;
            // a pass shrinking it averages each tap over a console texel, else upscaled taps skip texels and ghost
            Target* rt = findTarget(s.rt, false);
            float k = float(t.w) / (t.gw * stages.K[stage]);
            // a blur between the small targets reads texel for texel, whatever their sizes
            bool blur = rt && t.gw < m_GuestW && rt->gw < m_GuestW;
            if (!t.depth && box && k > s_UpscaledMin && rt && rt != &t &&
                (blur || t.gw > rt->gw || t.gh > rt->gh))
            {
                stages.Wide[stage] = k;
                stages.Blur[stage] = blur;
                info.flags |= kTexWide;
            }
            if (m_Ext)
                m_Ext->Sampled(d, &t, 0, info);
            sv.Format = t.depth ? sceneDepthSRVFormat() : t.fmt;
            // the console reads the pixels it is about to overwrite: give the draw a copy
            if (feedback)
                return Feedback(t);
            if (t.depth)
                info.shadow = shadowDepthKind(d.format);
            info.kind = kTex2D;
            D3D12_RESOURCE_STATES* st;
            ID3D12Resource* r = flat(t, st);
            if (r)
                Transition(r, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            return r;
        }

        bool sameTexture(const Tex& tx, const TextureDesc& d)
        {
            return tx.Res && tx.D.format == d.format && tx.D.width == d.width && tx.D.height == d.height &&
                   tx.D.depth == d.depth && tx.D.levels == d.levels && tx.D.cube == d.cube && tx.D.pitch == d.pitch;
        }

        // false when the texture could not be made, its entry dropped
        bool D3D12Backend::createTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, uint64_t key)
        {
            s_Perf.Newtex++;
            if (tx.Res)
                currentFrame().Garbage.push_back(tx.Res);
            tx = Tex{};
            tx.D = d;
            tx.Fmt = hostFormat(fi.host);
            bool bc = fi.compressed;
            uint32_t w = d.width;
            uint32_t h = d.height;
            tx.Levels = d.levels;
            if (bc && ((w & 3) || (h & 3)))
            {
                w = (w + 3) & ~3u;
                h = (h + 3) & ~3u;
                tx.Levels = 1;
            }
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
            D3D12_RESOURCE_DESC td{};
            td.Dimension = d.depth > 1 ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            td.Width = w;
            td.Height = h;
            td.DepthOrArraySize = UINT16(d.cube ? 6 : d.depth);
            td.MipLevels = UINT16(tx.Levels);
            td.Format = tx.Fmt;
            td.SampleDesc.Count = 1;
            if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tx.Res))))
            {
                m_Textures.erase(key);
                return false;
            }
            return true;
        }

        void copyLevelRows(uint8_t* out, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp, UINT rows, UINT64 row_size, std::span<const uint8_t> px, uint32_t pitch)
        {
            uint32_t slices = fp.Footprint.Depth;
            size_t src_rows = pitch ? px.size() / pitch / std::max(slices, 1u) : 0;
            for (uint32_t z = 0; z < slices; z++)
            {
                for (uint32_t y = 0; y < rows; y++)
                {
                    uint8_t* dst = out + (size_t(z) * rows + y) * fp.Footprint.RowPitch;
                    if (y < src_rows)
                    {
                        std::memcpy(dst, &px[(size_t(z) * src_rows + y) * pitch], std::min<size_t>(pitch, row_size));
                    }
                    else
                    {
                        std::memset(dst, 0, size_t(row_size));
                    }
                }
            }
        }

        void D3D12Backend::uploadTextureLevel(Tex& tx, uint32_t f, uint32_t l, std::span<const uint8_t> px, uint32_t pitch)
        {
            D3D12_RESOURCE_DESC rd = tx.Res->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
            UINT rows;
            UINT64 row_size;
            UINT64 bytes;
            uint32_t sub = f * tx.Levels + l;
            m_Dev->GetCopyableFootprints(&rd, sub, 1, 0, &fp, &rows, &row_size, &bytes);
            Alloc a = upload(bytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            copyLevelRows(a.CPU, fp, rows, row_size, px, pitch);
            fp.Offset = a.Off;
            D3D12_TEXTURE_COPY_LOCATION dl{ tx.Res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
            dl.SubresourceIndex = sub;
            D3D12_TEXTURE_COPY_LOCATION sl{ a.Res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
            sl.PlacedFootprint = fp;
            m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        }

        void D3D12Backend::uploadTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint8_t* p, const uint32_t* colours, bool same)
        {
            D3D12_RESOURCE_STATES st = same ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST;
            Transition(tx.Res.Get(), st, D3D12_RESOURCE_STATE_COPY_DEST);
            uint32_t faces = d.cube ? 6 : 1;
            std::vector<uint8_t> px;
            for (uint32_t f = 0; f < faces; f++)
            {
                for (uint32_t l = 0; l < tx.Levels; l++)
                {
                    uint32_t pitch;
                    DecodeLevel(d, l, f, p, colours, px, pitch);
                    if (m_Ext)
                        m_Ext->Decoded(d, fi, f, l, px, pitch, tx.Flags);
                    uploadTextureLevel(tx, f, l, px, pitch);
                }
            }
            Transition(tx.Res.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }

        void fillTextureView(const Tex& tx, const TextureDesc& d, D3D12_SHADER_RESOURCE_VIEW_DESC& sv)
        {
            sv.Format = tx.Fmt;
            if (d.cube)
            {
                sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
                sv.TextureCube.MipLevels = tx.Levels;
            }
            else if (d.depth > 1)
            {
                sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                sv.Texture3D.MipLevels = tx.Levels;
            }
            else
            {
                sv.Texture2D.MipLevels = tx.Levels;
            }
        }

        // a P8 texture's palette: its colours, their address (part of the texture's key) and their hash, all 0 without one
        struct StagePalette
        {
            uint32_t Colours[256] = {};
            uint32_t VA = 0;
            uint64_t Hash = 0;
        };

        // a P8 texture is decoded with the stage's palette: 256 colours, fewer by the size code in the top two bits
        void readStagePalette(const State& s, int stage, const TextureDesc& d, StagePalette& palette)
        {
            constexpr uint32_t kFmtP8 = 0x0B;      // D3DFMT_P8
            constexpr uint32_t kPaletteCommon = 0; // D3DPalette: Common, its top two bits the size code
            constexpr uint32_t kPaletteData = 4;   // D3DPalette: Data, physical address of the colours
            constexpr uint32_t kPaletteSizeShift = 30;
            if (d.format != kFmtP8 || !s.palettes[size_t(stage)])
                return;
            uint32_t header = s.palettes[size_t(stage)];
            palette.VA = mem::VirtualFromPhysical(kernel::R32(header + kPaletteData));
            uint32_t size_code = kernel::R32(header + kPaletteCommon) >> kPaletteSizeShift;
            size_t bytes = (std::size(palette.Colours) >> size_code) * sizeof(uint32_t);
            std::memcpy(palette.Colours, kernel::HostPtr(palette.VA), bytes);
            palette.Hash = Hash(palette.Colours, sizeof(palette.Colours));
        }

        // a texture in guest memory: made again when its layout changed, uploaded again when its bytes did
        ID3D12Resource* D3D12Backend::bindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi, DrawTextures& stages)
        {
            TexInfo& info = stages.Info[stage];
            StagePalette palette;
            readStagePalette(s, stage, d, palette);
            const uint64_t key = uint64_t(palette.VA) << 32 | d.data;
            const uint32_t* colours = palette.VA ? palette.Colours : nullptr;
            Tex& tx = m_Textures[key];
            uint32_t total = TotalSize(d);
            bool same = sameTexture(tx, d);
            if (!same && !createTexture(tx, d, fi, key))
                return nullptr;
            // cheap change check once per frame: lock epochs plus a sample of the bytes
            if (tx.Frame != m_Presents + 1 || !same || tx.Palette != palette.Hash)
            {
                tx.Frame = m_Presents + 1;
                tx.Palette = palette.Hash;
                const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(d.data));
                auto perf_t = PerfClock::now();
                uint64_t sig = memSig(d.data, total) ^ DirtyEpoch(d.data) ^ palette.Hash;
                s_Perf.Sig += perfMs(perf_t);
                if (sig != tx.Sig || !same)
                {
                    PerfScope perf_up{ s_Perf.Texup };
                    s_Perf.Texups++;
                    s_Perf.TexupBytes += total;
                    tx.Sig = sig;
                    uploadTexture(tx, d, fi, p, colours, same);
                }
            }
            stages.Materials.bind(stage, d.data);
            fillTextureView(tx, d, stages.Sv[stage]);
            if (fi.depth)
                info.shadow = shadowDepthKind(d.format);
            if (m_Ext)
                m_Ext->Sampled(d, nullptr, tx.Flags, info);
            return tx.Res.Get();
        }

        ID3D12Resource* D3D12Backend::bindVideoTexture(const TextureDesc& descriptor)
        {
            if (descriptor.format != 0x12 || !descriptor.linear)
                return nullptr;
            const auto data = mem::PhysicalFromVirtual(descriptor.data);
            blackout::VideoTextureFrame frame{};
            std::shared_ptr<void> lease;
            if (m_VideoSurfaces)
            {
                blackout::VideoSurface surface{};
                if (!m_VideoSurfaces->Acquire(data, &surface))
                    return nullptr;
                lease = { surface.Lease, [provider = m_VideoSurfaces](void* value)
                {
                    provider->Release(value);
                } };
                frame = surface.Frame;
                if (surface.RGBA)
                {
                    ++s_Perf.VideoSurfaceBinds;
                    if (currentFrame().VideoLeases.try_emplace(frame.Serial, std::move(lease)).second && surface.Ready &&
                        surface.Ready->GetCompletedValue() < surface.FenceValue)
                        m_Queue->Wait(surface.Ready, surface.FenceValue);
                    return surface.RGBA;
                }
            }
            else
            {
                if (!m_VideoProvider || !m_VideoProvider->acquire(data, frame))
                    return nullptr;
                lease = { nullptr, [provider = m_VideoProvider](void*)
                {
                    provider->release();
                } };
            }
            m_LastVideoPresent = m_Presents;
            auto& texture = m_VideoTexture;
            if (texture.Res && frame.Serial == m_VideoSerial)
                return texture.Res.Get();
            if (!frame.Pixels || !frame.Width || !frame.Height || frame.Width > 8192 || frame.Height > 8192 ||
                frame.Pitch < frame.Width * 4 || frame.Pitch > 8192 * 4)
                return nullptr;
            if (texture.Res && (texture.D.width != frame.Width || texture.D.height != frame.Height))
                Release(std::move(texture.Res));
            auto state = D3D12_RESOURCE_STATE_COPY_DEST;
            if (!texture.Res)
            {
                texture.Fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
                texture.D.width = frame.Width;
                texture.D.height = frame.Height;
                D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
                auto desc = texture2DDesc(texture.Fmt, frame.Width, frame.Height);
                if (FAILED(m_Dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&texture.Res))))
                    return nullptr;
            }
            else
            {
                state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                Transition(texture.Res.Get(), state, D3D12_RESOURCE_STATE_COPY_DEST);
            }
            uploadTextureLevel(texture, 0, 0, { frame.Pixels, std::size_t(frame.Pitch) * frame.Height }, frame.Pitch);
            Transition(texture.Res.Get(), state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            ++s_Perf.VideoCPUUploads;
            m_VideoSerial = frame.Serial;
            return texture.Res.Get();
        }

        ID3D12Resource* D3D12Backend::bindTexture(const State& s, int stage, DrawTextures& stages)
        {
            TexInfo& info = stages.Info[stage];
            D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.Sv[stage];
            info = {};
            sv = {};
            stages.Rt[stage] = false;
            stages.K[stage] = 1;
            stages.Wide[stage] = 0;
            sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            sv.Texture2D.MipLevels = 1;
            TextureDesc d;
            if (!s.textures[size_t(stage)] || !Describe(s.textures[size_t(stage)], d))
                return nullptr;
            const FormatInfo& fi = Format(d.format);
            info.kind = textureKind(d);
            info.rect = d.linear;
            if (auto* video = bindVideoTexture(d))
            {
                sv.Format = video->GetDesc().Format;
                return video;
            }

            // rendered by the GPU: sample the target itself; DXT data loaded over a target's memory is not it
            uint64_t alt = 0;
            bool box = true;
            if (m_Ext)
                m_Ext->Sample(d.data, fi.depth, stage, alt, stages.K[stage], box);
            auto tit = m_Targets.find(targetMapKey(d.data, fi.depth) | alt);
            if (tit != m_Targets.end() && !d.cube && d.depth == 1 && !fi.compressed)
            {
                return bindTargetTexture(s, stage, d, tit->second, box, stages);
            }
            return bindGuestTexture(s, stage, d, fi, stages);
        }

        // D3DTEXF: 1 point, 2 linear, 3 anisotropic
        constexpr uint32_t s_TexfLinear = 2;
        constexpr uint32_t s_TexfAnisotropic = 3;

        D3D12_SAMPLER_DESC stageSampler(const State& s, int i, const DrawTextures& stages, bool clamp, const blackout::RasterSampling* sampling)
        {
            D3D12_SAMPLER_DESC sd = {};
            const auto& t = s.tss[size_t(i)];
            uint32_t mag = t[kTssMagFilter];
            uint32_t min = t[kTssMinFilter];
            uint32_t mip = t[kTssMipFilter];
            auto lin = [](uint32_t f)
            {
                return f >= s_TexfLinear;
            };
            D3D12_FILTER_TYPE fmin = lin(min) ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
            D3D12_FILTER_TYPE fmag = lin(mag) ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
            D3D12_FILTER_TYPE fmip = mip == s_TexfLinear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
            sd.Filter = D3D12_FILTER(fmin << 4 | fmag << 2 | fmip);
            bool anisotropic = min == s_TexfAnisotropic || mag == s_TexfAnisotropic;
            uint32_t an = anisotropic ? std::max<uint32_t>(t[kTssMaxAnisotropy], 1) : 1;
            if (sampling)
            {
                const auto& view = stages.Sv[i];
                const auto levels = view.ViewDimension == D3D12_SRV_DIMENSION_TEXTURE3D ? view.Texture3D.MipLevels : view.ViewDimension == D3D12_SRV_DIMENSION_TEXTURECUBE ? view.TextureCube.MipLevels
                                                                                                                                                                           : view.Texture2D.MipLevels;
                an = sampling->anisotropy({ lin(min), mip != 0, stages.Info[i].shadow != 0, levels }, an);
            }
            if (an > 1)
            {
                sd.Filter = D3D12_FILTER_ANISOTROPIC;
                sd.MaxAnisotropy = std::min<uint32_t>(an, 16);
            }
            // clamp: the draw's coordinates all lie in 0..1 (UnitTexcoords), so wrap is read as clamp
            uint32_t u = t[kTssAddressU];
            uint32_t v = t[kTssAddressV];
            sd.AddressU = address(clamp && u == s_TaddressWrap ? s_TaddressClamp : u);
            sd.AddressV = address(clamp && v == s_TaddressWrap ? s_TaddressClamp : v);
            sd.AddressW = address(t[kTssAddressW]);
            sd.MipLODBias = bits(t[kTssMipLodBias]);
            sd.MinLOD = float(t[kTssMaxMipLevel]);
            sd.MaxLOD = mip ? D3D12_FLOAT32_MAX : sd.MinLOD;
            color(t[kTssBorderColor], sd.BorderColor);
            if (stages.Info[i].shadow)
            {
                // the console tests texel OP r, D3D12 tests r OP texel
                static const uint8_t s_Swap[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };
                sd.Filter = lin(min) || lin(mag) ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT
                                                 : D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
                sd.ComparisonFunc = D3D12_COMPARISON_FUNC(s_Swap[cmp(s.rs[kRsShadowFunc]) - 1] + 1);
                sd.MaxAnisotropy = 0;
            }
            return sd;
        }

        uint32_t D3D12Backend::ensureStageSamplers(const State& s, const DrawTextures& stages, bool clamp)
        {
            D3D12_SAMPLER_DESC sd[4];
            for (int i = 0; i < 4; i++) sd[i] = stageSampler(s, i, stages, clamp, m_RasterSampling.get());
            uint64_t key = Hash(sd, sizeof(sd));
            auto it = m_Samplers.find(key);
            if (it != m_Samplers.end())
                return it->second;
            if (m_SmpUsed + 4 > s_SamplerCount)
            {
                m_Samplers.clear();
                m_SmpUsed = 0;
            }
            uint32_t base = m_SmpUsed;
            m_SmpUsed += 4;
            for (int i = 0; i < 4; i++) m_Dev->CreateSampler(&sd[i], cpu(m_SmpHeap.Get(), base + i, m_SmpInc));
            m_Samplers[key] = base;
            return base;
        }

        constexpr uint32_t s_QuadVertices = 6; // a quad drawn as two triangles

        DrawShaders classifyShaders(const State& s, const Assembled& a)
        {
            DrawShaders sh;
            // a shader made from a declaration alone (no program) is the fixed function pipeline on those inputs
            sh.Prog = (s.vs_handle & 1) && s.vs && !s.vs->program.empty();
            sh.FixedTransform = !sh.Prog && !a.pretransformed;
            if (!sh.Prog)
                sh.Fk = MakeFixedKey(s);
            return sh;
        }

        // the program's hash is cached in the guest shader object
        void ensureProgramHash(const State& s)
        {
            if (!s.vs->hash)
                s.vs->hash = Hash(s.vs->program.data(), s.vs->program.size() * 4) | 1;
        }

        // vertex shader cache key salts
        constexpr uint64_t s_DeclarationSalt = 0x10000;   // fixed function seed, above the 16 bit register mask
        constexpr uint64_t s_PretransformedSalt = 0x5A5A; // screen space fixed function vertices, apart from untransformed

        uint64_t vertexKey(const State& s, const Assembled& a, const DrawShaders& sh)
        {
            uint64_t seed = sh.Prog ? s.vs->hash ^ a.regs : Hash(&s.vs_handle, 4, a.regs | s_DeclarationSalt);
            uint64_t vkey = Hash(&a.decode, 8, seed);
            if (!sh.Prog && a.pretransformed)
                vkey ^= s_PretransformedSalt;
            if (!sh.Prog)
                vkey = Hash(&sh.Fk, sizeof(sh.Fk), vkey);
            return vkey;
        }

        std::string vertexHlsl(const State& s, const Assembled& a, const DrawShaders& sh)
        {
            std::string src = sh.Prog ? vertexProgram(*s.vs, a.regs, a.decode) : FixedVertexHlsl(a.regs, a.pretransformed, a.decode, sh.Fk);
            return src;
        }

        // sets sh.vh and sh.vs_code, compiling the shader on a cache miss
        void D3D12Backend::ensureVertexShader(const State& s, const Assembled& a, DrawShaders& sh)
        {
            auto vit = m_ShaderSrc.find(sh.Vkey);
            if (vit != m_ShaderSrc.end())
            {
                sh.Vh = vit->second;
                sh.VsCode = m_Blobs[sh.Vh].Get();
                return;
            }
            sh.VsCode = compile(vertexHlsl(s, a, sh), "main", "vs_5_0", sh.Vh);
            m_ShaderSrc[sh.Vkey] = sh.Vh;
        }

        // textures may have recorded copies that unbound the targets or moved them out of their target states
        bool D3D12Backend::bindStageTexturesAndTargets(const State& s, DrawTextures& stages)
        {
            auto perf_t = PerfClock::now();
            m_DrawRt = m_BoundRt;
            m_DrawDs = m_BoundDs;
            for (int i = 0; i < 4; i++) stages.Res[i] = bindTexture(s, i, stages);
            s_Perf.Bind += perfMs(perf_t);
            if (m_BoundRt != m_DrawRt || m_BoundDs != m_DrawDs)
                return bindTargets(s);
            if (m_BoundRt)
                Transition(m_BoundRt->res.Get(), m_BoundRt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            if (m_BoundDs)
                Transition(m_BoundDs->res.Get(), m_BoundDs->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            return true;
        }

        constexpr uint64_t s_PixelKeySalt = 0x9E3779B97F4A7C15ull;
        constexpr uint64_t s_NearDepthSalt = 0xC2B2AE3D27D4EB4Full;

        // c-38, the viewport scale; its w the plane d3d8.cpp NearDepth set, 0 without
        constexpr uint32_t s_ViewportScaleRow = 58;

        bool nearDepth(const State& s)
        {
            return s.vsc[s_ViewportScaleRow][3] > 0;
        }

        // The pixel shader writes the depth. Past the near plane it is the rasterizer's, squeezed behind a small front share
        // of the range; nearer, the parts the plane would clip fill that share linearly in view depth (pos.w), in order
        std::string nearDepthHlsl(std::string src)
        {
            const std::string head = "float4 main(VOut i, bool front : SV_IsFrontFace) : SV_Target {\n";
            const std::string with_depth =
                "float4 main(VOut i, bool front : SV_IsFrontFace, out float depth : SV_Depth) : SV_Target {\n"
                "    const float front_share = 1.0 / 4096;\n"
                "    float plane = c[" +
                std::to_string(s_ViewportScaleRow) + "].w;\n"
                                                     "    float past = front_share + (1 - front_share) * i.pos.z;\n"
                                                     "    depth = i.pos.w < plane ? front_share * i.pos.w / plane : past;\n";
            size_t at = src.find(head);
            if (at != std::string::npos)
                src.replace(at, head.size(), with_depth);
            return src;
        }

        // sets sh.ph and sh.ps_code, compiling the shader on a cache miss
        void D3D12Backend::ensurePixelShader(const PixelKey& pk, DrawShaders& sh, const d3d::MaterialPrograms& materials)
        {
            // pixel shaders share the map with vertex shaders, the salt keeps their keys apart
            auto pit = m_ShaderSrc.find(sh.Pkey ^ s_PixelKeySalt);
            if (pit != m_ShaderSrc.end())
            {
                sh.Ph = pit->second;
                sh.PsCode = m_Blobs[sh.Ph].Get();
                return;
            }
            std::string src = materials.shaderSource(pk);
            if (sh.NearDepth)
                src = nearDepthHlsl(std::move(src));
            sh.PsCode = compile(src, "main", "ps_5_0", sh.Ph);
            m_ShaderSrc[sh.Pkey ^ s_PixelKeySalt] = sh.Ph;
        }

        void keyBlend(const State& s, PsoKey& k)
        {
            k.Blend = simpleState(s, kMBlendEnable) != 0;
            if (k.Blend)
            {
                k.Src = simpleState(s, kMSrcBlend);
                k.Dst = simpleState(s, kMDestBlend);
                k.Op = simpleState(s, kMBlendOp);
            }
            uint32_t cw = simpleState(s, kMColorWriteEnable);
            // console ARGB bytes to D3D12 RGBA bits
            k.Wmask = ((cw >> 16) & 1) | ((cw >> 8) & 1) << 1 | (cw & 1) << 2 | ((cw >> 24) & 1) << 3;
        }

        constexpr float s_Depth24Max = 16777215.0f; // 2^24 minus 1: a 24 bit depth buffer's units per 1.0

        void D3D12Backend::keyDepthStencil(const State& s, const Assembled& a, PsoKey& k)
        {
            k.Zen = s.rs[kRsZEnable] != 0;
            if (k.Zen)
            {
                k.Zwrite = simpleState(s, kMZWriteEnable) != 0;
                k.Zfunc = simpleState(s, kMZFunc);
            }
            k.Sten = s.rs[kRsStencilEnable] != 0;
            if (k.Sten)
            {
                k.Sfunc = simpleState(s, kMStencilFunc);
                k.Smask = simpleState(s, kMStencilMask) & 0xFF;
                k.Swmask = simpleState(s, kMStencilWriteMask) & 0xFF;
                k.Sfail = s.rs[kRsStencilFail];
                k.Szfail = simpleState(s, kMStencilZFail);
                k.Spass = simpleState(s, kMStencilPass);
            }
            // polygon offset: bias in depth buffer units, the target is always 24 bit; the slope is per console pixel,
            // and an upscaled target's pixels are smaller
            if (a.topology == Topology::Triangles && simpleState(s, kMSolidOffsetEnable))
            {
                k.Zbias = int32_t(std::lround(bits(simpleState(s, kMDepthOffset)) * s_Depth24Max / s.zscale));
                k.Zslope = bits(simpleState(s, kMSlopeScale)) * (m_BoundDs ? float(m_BoundDs->w) / m_BoundDs->gw : 1.0f);
            }
        }

        void keyRasterizer(const State& s, const Assembled& a, PsoKey& k)
        {
            uint32_t cull = s.rs[kRsCullMode];
            k.Cull = cull != 0 && a.topology == Topology::Triangles;
            k.Ccw = cull == s_CullCw; // culling clockwise leaves counter clockwise as the front
            k.Fill = s.rs[kRsFillMode];
            k.Unclipped = nearDepth(s);
        }

        void D3D12Backend::buildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, PsoKey& k)
        {
            std::memset(&k, 0, sizeof(k));
            k.Vs = vh;
            k.Ps = ph;
            k.Regs = a.regs;
            for (int r = 0; r < 16; r++)
            {
                if ((a.regs >> r) & 1)
                {
                    const VertexElement& e = a.elements[size_t(r)];
                    k.Elements[r] = e.format | uint32_t(e.buffer) << 8 | uint32_t(e.offset) << 16;
                }
            }
            k.Topo = uint32_t(a.topology);
            k.HasRt = m_BoundRt != nullptr;
            k.HasDs = m_BoundDs != nullptr;
            k.Rtfmt = m_BoundRt ? m_BoundRt->fmt : 0;
            uint32_t samples = ms(m_BoundRt ? *m_BoundRt : *m_BoundDs);
            k.MSAA = samples > 1 ? samples : 0;
            keyBlend(s, k);
            if (k.HasDs)
                keyDepthStencil(s, a, k);
            keyRasterizer(s, a, k);
        }

        // alpha test off: compare always, in Cmp() minus 1 terms like the enabled test
        constexpr float s_AlphaTestAlways = float(D3D12_COMPARISON_FUNC_ALWAYS - 1);

        void fillFogConstants(const State& s, DrawConstants& c)
        {
            if (!s.rs[kRsFogEnable])
                return;
            c.fog[0] = bits(s.rs[kRsFogStart]);
            c.fog[1] = bits(s.rs[kRsFogEnd]);
            c.fog[2] = bits(s.rs[kRsFogDensity]);
            c.fog[3] = float(s.rs[kRsFogTableMode]);
        }

        void fillSurfaceConstants(const State& s, GuestExtent size, DrawConstants& c)
        {
            c.surf[0] = float(size.W);
            c.surf[1] = float(size.H);
            c.surf[2] = 1.0f / s.zscale;
            color(s.rs[kRsFogColor], c.fog_color);
            c.misc[0] = float(simpleState(s, kMAlphaRef) & 0xFF);
            c.misc[1] = simpleState(s, kMAlphaTestEnable) ? float(cmp(simpleState(s, kMAlphaFunc)) - 1) : s_AlphaTestAlways;
            c.misc[2] = float(cmp(s.rs[kRsShadowFunc]) - 1);
            c.misc[3] = s.rs[kRsSpecularEnable] ? 1.0f : 0.0f;
        }

        void fillCombinerConstants(const State& s, DrawConstants& c)
        {
            for (int i = 0; i < 8; i++)
            {
                color(simpleState(s, kMPsConstant0 + i * 4), c.pc[i * 2]);
                color(simpleState(s, kMPsConstant1 + i * 4), c.pc[i * 2 + 1]);
            }
            color(simpleState(s, kMPsFinalConstant0), c.pc[16]);
            color(simpleState(s, kMPsFinalConstant1), c.pc[17]);
            color(s.rs[kRsTextureFactor], c.tfactor);
        }

        constexpr float s_GlowBoxTexels = 3.0f;     // console texels across the box each wide tap averages
        constexpr float s_BlurTapTexels = 7.0f / 6; // console texels between a blur's taps

        void D3D12Backend::fillTexelConstants(int i, const TextureDesc& d, const DrawTextures& stages, DrawConstants& c)
        {
            c.texsize[i][0] = float(d.width);
            c.texsize[i][1] = float(d.height);
            if (!stages.Rt[i])
                return;
            float k = stages.K[i];
            // a 3 console texel box per tap keeps the console chain's glow width and brightness; a blur's taps
            // are 7/6 texel apart, so each covers that much, a sample per host texel
            if (stages.Wide[i] > 0)
            {
                bool blur = stages.Blur[i];
                float fw = blur ? s_BlurTapTexels : s_GlowBoxTexels;
                float per_texel = blur ? 1.0f : 0.5f;
                float n = std::ceil(fw * stages.Wide[i] * per_texel);
                c.spread[i][0] = fw / (n * float(d.width) * k);
                c.spread[i][1] = fw / (n * float(d.height) * k);
                c.spread[i][2] = n;
            }
        }

        void D3D12Backend::fillTextureConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages, DrawConstants& c)
        {
            for (int i = 0; i < 4; i++)
            {
                TextureDesc d;
                if (s.textures[size_t(i)] && Describe(s.textures[size_t(i)], d))
                    fillTexelConstants(i, d, stages, c);
                if (stages.Rt[i])
                    c.rtshift[i] = renderTargetShift(s, sh);
                const auto& t = s.tss[size_t(i)];
                c.bump[i][0] = bits(t[kTssBumpEnvMat00]);
                c.bump[i][1] = bits(t[kTssBumpEnvMat01]);
                c.bump[i][2] = bits(t[kTssBumpEnvMat10]);
                c.bump[i][3] = bits(t[kTssBumpEnvMat11]);
                c.bumpl[i][0] = bits(t[kTssBumpEnvLScale]);
                c.bumpl[i][1] = bits(t[kTssBumpEnvLOffset]);
            }
        }

        void matMul(const float* x, const float* y, float* o)
        {
            for (int r = 0; r < 4; r++)
            {
                for (int col = 0; col < 4; col++)
                {
                    o[r * 4 + col] = x[r * 4] * y[col] + x[r * 4 + 1] * y[4 + col] + x[r * 4 + 2] * y[8 + col] +
                                     x[r * 4 + 3] * y[12 + col];
                }
            }
        }

        // HLSL mul(row vector, matrix) with column major packing wants the transpose
        void transpose(const float* m, float* o)
        {
            for (int r = 0; r < 4; r++)
            {
                for (int col = 0; col < 4; col++) o[col * 4 + r] = m[r * 4 + col];
            }
        }

        void inverseTranspose3x3(const float* wv, float* n)
        {
            float det = wv[0] * (wv[5] * wv[10] - wv[6] * wv[9]) - wv[1] * (wv[4] * wv[10] - wv[6] * wv[8]) +
                        wv[2] * (wv[4] * wv[9] - wv[5] * wv[8]);
            float id = det != 0 ? 1.0f / det : 0.0f;
            for (int r = 0; r < 3; r++)
            {
                for (int col = 0; col < 3; col++)
                {
                    int r1 = (r + 1) % 3;
                    int r2 = (r + 2) % 3;
                    int c1 = (col + 1) % 3;
                    int c2 = (col + 2) % 3;
                    n[r * 4 + col] = (wv[r1 * 4 + c1] * wv[r2 * 4 + c2] - wv[r1 * 4 + c2] * wv[r2 * 4 + c1]) * id;
                }
            }
        }

        // D3DTRANSFORMSTATETYPE indices into s.transforms
        constexpr size_t s_TsView = 2;
        constexpr size_t s_TsProjection = 3;
        constexpr size_t s_TsTexture0 = 16;
        constexpr size_t s_TsWorld = 256;

        void fillTransformConstants(const State& s, GuestExtent size, DrawConstants& c)
        {
            uint32_t gw = size.W;
            uint32_t gh = size.H;
            // world, view, projection, then the viewport inside the target
            float wv[16];
            float wvp[16];
            matMul(s.transforms[s_TsWorld].data(), s.transforms[s_TsView].data(), wv);
            matMul(wv, s.transforms[s_TsProjection].data(), wvp);
            const auto& v = s.viewport;
            float sx = float(v.w) / gw;
            float sy = float(v.h) / gh;
            float ox = (2.0f * v.x + v.w) / gw - 1;
            float oy = 1 - (2.0f * v.y + v.h) / gh;
            float vpm[16] = { sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, v.max_z - v.min_z, 0, ox, oy, v.min_z, 1 };
            float full[16];
            matMul(wvp, vpm, full);
            transpose(full, c.wvp);
            transpose(wv, c.wv);
            // normals take the inverse transpose of the upper 3x3
            float n[16] = {};
            inverseTranspose3x3(wv, n);
            transpose(n, c.wvn);
            for (int t = 0; t < 4; t++) transpose(s.transforms[s_TsTexture0 + size_t(t)].data(), c.tm[t]);
        }

        // D3DLIGHT8 as floats: Type, Diffuse[4], Specular[4], Ambient[4], Position[3], Direction[3], Range, Falloff,
        // Attenuation0 to 2, Theta, Phi
        constexpr int s_LightFloats = 26;
        constexpr int s_LightDiffuse = 1;
        constexpr int s_LightSpecular = 5;
        constexpr int s_LightAmbient = 9;
        constexpr int s_LightPosition = 13;
        constexpr int s_LightDirection = 16;
        constexpr int s_LightRange = 19;
        constexpr int s_LightFalloff = 20;
        constexpr int s_LightAttenuation0 = 21;
        constexpr int s_LightAttenuation1 = 22;
        constexpr int s_LightAttenuation2 = 23;
        constexpr int s_LightTheta = 24;
        constexpr int s_LightPhi = 25;

        void lightToView(const std::array<uint32_t, s_LightFloats>& l, const float* vm, float (&o)[7][4])
        {
            float f[s_LightFloats];
            std::memcpy(f, l.data(), sizeof(f));
            for (int j = 0; j < 4; j++)
            {
                o[0][j] = f[s_LightDiffuse + j];
                o[1][j] = f[s_LightSpecular + j];
                o[2][j] = f[s_LightAmbient + j];
            }
            const float* pos = f + s_LightPosition;
            const float* dir = f + s_LightDirection;
            for (int j = 0; j < 3; j++)
            {
                o[3][j] = pos[0] * vm[j] + pos[1] * vm[4 + j] + pos[2] * vm[8 + j] + vm[12 + j];
                o[4][j] = dir[0] * vm[j] + dir[1] * vm[4 + j] + dir[2] * vm[8 + j];
            }
            o[3][3] = f[s_LightRange];
            o[4][3] = f[s_LightFalloff];
            o[5][0] = f[s_LightAttenuation0];
            o[5][1] = f[s_LightAttenuation1];
            o[5][2] = f[s_LightAttenuation2];
            o[6][0] = std::cos(f[s_LightTheta] * 0.5f);
            o[6][1] = std::cos(f[s_LightPhi] * 0.5f);
        }

        void fillLightConstants(const State& s, const FixedKey& fk, DrawConstants& c)
        {
            std::memcpy(c.mat, s.material.data(), sizeof(float) * 16);
            c.mat[4][0] = s.material[16];
            color(s.rs[kRsAmbient], c.amb);
            // lights to view space
            const float* vm = s.transforms[s_TsView].data();
            for (int i = 0; i < 8; i++)
            {
                if (!((fk.types >> (i * 2)) & 3))
                    continue;
                lightToView(s.lights[size_t(i)], vm, c.lt[i]);
            }
        }

        float D3D12Backend::targetScale() const
        {
            const Target* t = m_BoundRt ? m_BoundRt : m_BoundDs;
            if (!t || !t->gw)
                return 1;
            return float(t->w) / float(t->gw);
        }

        // the XDK's screen space offset puts the console's positions half a pixel right and down of the host's, unless a
        // program writes them without c-37; render target reads move back that far (TexUv)
        float D3D12Backend::renderTargetShift(const State& s, const DrawShaders& sh) const
        {
            bool offset = !sh.Prog || ReadsViewportOffset(s.vs->program);
            return offset ? -0.5f * targetScale() : 0.0f;
        }

        void D3D12Backend::uploadConstants(const State& s, const DrawShaders& sh, const PsoKey& k, const DrawTextures& stages, GuestExtent size, DrawConstants& c)
        {
            Alloc vc = upload(sizeof(s.vsc), 256);
            std::memcpy(vc.CPU, s.vsc.data(), sizeof(s.vsc));
            Alloc dc = upload(sizeof(DrawConstants), 256);
            fillSurfaceConstants(s, size, c);
            fillFogConstants(s, c);
            fillCombinerConstants(s, c);
            if (m_Ext)
                m_Ext->Constants(reinterpret_cast<float (*)[4]>(vc.CPU), c.ext, m_BoundRt, k.Blend ? k.Src : 1);
            fillTextureConstants(s, sh, stages, c);
            stages.Materials.bindParameters(*m_Cl.Get(), 4);
            if (sh.FixedTransform)
            {
                fillTransformConstants(s, size, c);
                fillLightConstants(s, sh.Fk, c);
            }
            std::memcpy(dc.CPU, &c, sizeof(c));
            m_Cl->SetGraphicsRootConstantBufferView(0, vc.GPU);
            m_Cl->SetGraphicsRootConstantBufferView(1, dc.GPU);
        }

        void D3D12Backend::captureTextures(const State& s, const DrawTextures& stages)
        {
            for (int i = 0; i < 4; i++)
            {
                ID3D12Resource* res = stages.Res[i];
                TextureDesc d;
                if (!s.textures[size_t(i)] || !Describe(s.textures[size_t(i)], d))
                    continue;
                bool tg = m_Targets.count(targetMapKey(d.data, Format(d.format).depth));
                fprintf(m_Cap, " | t%d %08X fmt %X %ux%u%s%s", i, d.data, d.format, d.width, d.height, tg ? " target" : "", res ? "" : " unbound");
                const auto& sampler = s.tss[size_t(i)];
                fprintf(m_Cap, " mips=%u min=%u mag=%u mip=%u bias=%.4g maxmip=%u aniso=%u", stages.Sv[i].ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2D ? stages.Sv[i].Texture2D.MipLevels : d.levels, sampler[kTssMinFilter], sampler[kTssMagFilter], sampler[kTssMipFilter], double(bits(sampler[kTssMipLodBias])), sampler[kTssMaxMipLevel], sampler[kTssMaxAnisotropy]);
                auto effective = stageSampler(s, i, stages, false, m_RasterSampling.get());
                fprintf(m_Cap, " host-filter=%u host-aniso=%u host-bias=%.4g lod=%.4g..%.4g", unsigned(effective.Filter), effective.MaxAnisotropy, double(effective.MipLODBias), double(effective.MinLOD), double(effective.MaxLOD));
                if (res)
                {
                    auto actual = res->GetDesc();
                    fprintf(m_Cap, " uploaded=%llux%u", (unsigned long long)actual.Width, actual.Height);
                }
            }
        }

        // s.vsc holds the 192 vertex shader constants in hardware order: D3D register + 96
        constexpr int s_VsConstants = 192;
        constexpr int s_VsConstantBias = 96;

        void D3D12Backend::captureInputs(const State& s, const Assembled& a, const DrawConstants& c)
        {
            fprintf(m_Cap, "\n     verts");
            uint32_t n = 0;
            for (int r = 0; r < 16; r++) n += (a.regs >> r) & 1;
            for (size_t v = 0; v < std::min<size_t>(4, n ? a.vertices.size() / (n * 4) : 0); v++)
            {
                fprintf(m_Cap, " [");
                for (uint32_t k = 0; k < n * 4; k++) fprintf(m_Cap, " %g", a.vertices[v * n * 4 + k]);
                fprintf(m_Cap, " ]");
            }
            for (int r = 0; r < s_VsConstants; r++)
            {
                const auto& v = s.vsc[r];
                if (v[0] || v[1] || v[2] || v[3])
                {
                    fprintf(m_Cap, "\n     c%d %g %g %g %g", r - s_VsConstantBias, v[0], v[1], v[2], v[3]);
                }
            }
            fprintf(m_Cap, "\n     pc");
            for (size_t r = 0; r < std::size(c.pc); r++)
            {
                fprintf(m_Cap, " (%.3f %.3f %.3f %.3f)", c.pc[r][0], c.pc[r][1], c.pc[r][2], c.pc[r][3]);
            }
        }

        // the draw's line: its state, then its textures
        void D3D12Backend::captureDraw(const State& s, uint32_t prim, uint32_t count, const PsoKey& k, const DrawConstants& c, const DrawTextures& stages)
        {
            fprintf(m_Cap, "%04u draw rt %08X ds %08X prim %u count %u vs %08X ps %08X blend %u %X %X zen %u %X zwrite %u zbias %d %.2f cull %u cw %X c0 %.3f %.3f %.3f %.3f", m_CapI++, s.rt.data, m_BoundDs ? s.zs.data : 0, prim, count, s.vs_handle, s.ps ? s.ps->handle : 0, k.Blend, k.Src, k.Dst, k.Zen, k.Zfunc, k.Zwrite, k.Zbias, k.Zslope, k.Cull, k.Wmask, c.pc[0][0], c.pc[0][1], c.pc[0][2], c.pc[0][3]);
            captureTextures(s, stages);
        }

        // small draws: their inputs and constants; then ends the draw's line
        void D3D12Backend::endDrawCapture(const State& s, const Assembled& a, uint32_t count, const DrawConstants& c)
        {
            if (count <= s_QuadVertices)
                captureInputs(s, a, c);
            fputc('\n', m_Cap);
            // Native light selection changes per object. A checkpoint alone only sees
            // the final selection, so retain each distinct submitted local light.
            for (unsigned slot = 0; slot < s.lights.size(); ++slot)
            {
                if (!(s.light_enable & (1u << slot)))
                    continue;
                const auto& light = s.lights[slot];
                if (light[0] != 1 && light[0] != 2)
                    continue;
                if (std::find(m_CapLights.begin(), m_CapLights.end(), light) != m_CapLights.end())
                    continue;
                m_CapLights.push_back(light);
                float values[26];
                std::memcpy(values, light.data(), sizeof(values));
                fprintf(m_Cap, "Local light %zu slot=%u draw=%u type=%u data", m_CapLights.size() - 1, slot, m_CapI - 1, light[0]);
                for (unsigned j = 1; j < 26; ++j) fprintf(m_Cap, " %.9g", values[j]);
                fputc('\n', m_Cap);
            }
        }

        // each shader once, as translated
        void D3D12Backend::captureShader(const char* kind, uint64_t key, const std::string& src)
        {
            if (!m_CapSh.insert(key).second)
                return;
            char name[48];
            snprintf(name, sizeof(name), "%s_%016llX.hlsl", kind, (unsigned long long)key);
            if (FILE* f = _wfopen((m_CapDir / name).c_str(), L"w"))
            {
                fwrite(src.data(), 1, src.size(), f);
                fclose(f);
            }
            fprintf(m_Cap, "     %s\n", name);
        }

        void D3D12Backend::captureShaders(const State& s, const Assembled& a, const DrawShaders& sh, const PixelKey& pk, const d3d::MaterialPrograms& materials)
        {
            captureShader("vs", sh.Vkey, vertexHlsl(s, a, sh));
            captureShader("ps", sh.Pkey, materials.shaderSource(pk));
        }

        D3D12_SRV_DIMENSION nullViewDimension(uint8_t kind)
        {
            if (kind == kTexCube)
                return D3D12_SRV_DIMENSION_TEXTURECUBE;
            if (kind == kTex3D)
                return D3D12_SRV_DIMENSION_TEXTURE3D;
            return D3D12_SRV_DIMENSION_TEXTURE2D;
        }

        // a stage without a texture gets a null view of its kind; the samplers read the views after
        void D3D12Backend::setTextureViewsAndSamplers(const State& s, const Assembled& a, DrawTextures& stages)
        {
            uint32_t slot = allocSRVSlots(4);
            for (int i = 0; i < 4; i++)
            {
                D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.Sv[i];
                if (!stages.Res[i])
                {
                    sv.ViewDimension = nullViewDimension(stages.Info[i].kind);
                    sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                }
                m_Dev->CreateShaderResourceView(stages.Res[i], &sv, cpu(m_SRVHeap.Get(), slot + i, m_SRVInc));
            }
            m_Cl->SetGraphicsRootDescriptorTable(2, gpu(m_SRVHeap.Get(), slot, m_SRVInc));
            uint32_t samplers = ensureStageSamplers(s, stages, anyStageWraps(s) && unitTexcoords(a));
            m_Cl->SetGraphicsRootDescriptorTable(3, gpu(m_SmpHeap.Get(), samplers, m_SmpInc));
        }

        // viewport covers the target, the guest viewport is in the shader; scissor clips to it
        void D3D12Backend::setViewportScissor(const State& s, GuestExtent guest)
        {
            float W = float(m_BoundRt ? m_BoundRt->w : m_BoundDs->w);
            float H = float(m_BoundRt ? m_BoundRt->h : m_BoundDs->h);
            D3D12_VIEWPORT vp{ 0, 0, W, H, 0, 1 };
            m_Cl->RSSetViewports(1, &vp);
            const float sx = W / guest.W, sy = H / guest.H;
            LONG x0 = LONG(s.viewport.x * sx);
            LONG y0 = LONG(s.viewport.y * sy);
            LONG x1 = LONG((s.viewport.x + s.viewport.w) * sx);
            LONG y1 = LONG((s.viewport.y + s.viewport.h) * sy);
            if (s.scissor_count)
            {
                x0 = std::max(x0, LONG(s.scissors[0] * sx));
                y0 = std::max(y0, LONG(s.scissors[1] * sy));
                x1 = std::min(x1, LONG(s.scissors[2] * sx));
                y1 = std::min(y1, LONG(s.scissors[3] * sy));
            }
            D3D12_RECT rect{ std::clamp<LONG>(x0, 0, LONG(W)), std::clamp<LONG>(y0, 0, LONG(H)),
                             std::clamp<LONG>(x1, 0, LONG(W)), std::clamp<LONG>(y1, 0, LONG(H)) };
            m_Cl->RSSetScissorRects(1, &rect);
        }

        void D3D12Backend::setBlendFactorStencilRef(const State& s)
        {
            float bf[4];
            color(simpleState(s, kMBlendColor), bf);
            m_Cl->OMSetBlendFactor(bf);
            uint32_t ref = simpleState(s, kMStencilRef) & 0xFF;
            m_Cl->OMSetStencilRef(ref);
        }

        D3D_PRIMITIVE_TOPOLOGY primitiveTopology(const Assembled& a)
        {
            if (a.topology == Topology::Points)
                return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
            if (a.topology == Topology::Lines)
            {
                return a.strip ? D3D_PRIMITIVE_TOPOLOGY_LINESTRIP : D3D_PRIMITIVE_TOPOLOGY_LINELIST;
            }
            return a.strip ? D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        }

        void D3D12Backend::uploadVertexBuffers(const Assembled& a)
        {
            D3D12_VERTEX_BUFFER_VIEW vbv[16];
            for (uint32_t i = 0; i < a.buffer_count; i++)
            {
                const VertexBuffer& b = a.buffers[i];
                Alloc vb = upload(b.bytes, 16);
                std::memcpy(vb.CPU, b.src, b.bytes);
                vbv[i] = { vb.GPU, b.bytes, b.stride };
            }
            m_Cl->IASetVertexBuffers(0, a.buffer_count, vbv);
        }

        void D3D12Backend::drawGeometry(const Assembled& a)
        {
            uploadVertexBuffers(a);
            m_Cl->IASetPrimitiveTopology(primitiveTopology(a));
            if (a.index_count)
            {
                uint32_t ibytes = a.index_count * (a.index16 ? 2 : 4);
                Alloc ib = upload(ibytes, 4);
                std::memcpy(ib.CPU, a.index_src, ibytes);
                D3D12_INDEX_BUFFER_VIEW ibv{ ib.GPU, ibytes, a.index16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT };
                m_Cl->IASetIndexBuffer(&ibv);
                m_Cl->DrawIndexedInstanced(a.index_count, 1, 0, a.base_vertex, 0);
            }
            else
            {
                m_Cl->DrawInstanced(a.draw_count, 1, 0, 0);
            }
        }

        // calls the extension's EndDraw on every return from Draw once made
        struct DrawEnd
        {
            Extension* E;

            ~DrawEnd()
            {
                if (E)
                    E->EndDraw();
            }
        };

        // Assemble, timed and counted
        bool D3D12Backend::assembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices, Assembled& a)
        {
            auto perf_t = PerfClock::now();
            bool assembled = Assemble(s, prim, start, count, indices, a);
            s_Perf.Assemble += perfMs(perf_t);
            s_Perf.Verts += a.vertex_count;
            s_Perf.Raw += a.vertices.empty();
            return assembled;
        }

        void D3D12Backend::Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices)
        {
            if (m_PauseActive)
            {
                if (m_PauseFlash)
                    drawInternal(s, prim, start, count, indices);
                return;
            }
            drawInternal(s, prim, start, count, indices);
        }

        void D3D12Backend::drawInternal(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices)
        {
            PerfScope perf_draw{ s_Perf.Draw };
            s_Perf.Draws++;
            if (m_Cap)
                capStep(s.rt);
            if (depthCopy(s))
                return;
            DrawEnd draw_end{ m_Ext };
            if (m_Ext)
                m_Ext->BeginDraw(s);
            Assembled& a = m_Asm;
            if (!assembleDraw(s, prim, start, count, indices, a))
                return;
            if (!bindTargets(s))
                return;
            if (m_Ext && m_Ext->Bound(*this, s, m_BoundRt, m_BoundDs, a.pretransformed) && !bindTargets(s))
                return;

            // vertex shader
            DrawShaders sh = classifyShaders(s, a);
            if (sh.Prog)
                ensureProgramHash(s);
            sh.Vkey = vertexKey(s, a, sh);
            ensureVertexShader(s, a, sh);

            // stage textures, then the pixel shader made for them
            DrawTextures stages;
            if (!bindStageTexturesAndTargets(s, stages))
                return;
            PixelKey pk = MakePixelKey(s, stages.Info);
            sh.NearDepth = nearDepth(s);
            const auto& materials = stages.Materials;
            sh.Pkey = materials.shaderKey(Hash(&pk, sizeof(pk))) ^ (sh.NearDepth ? s_NearDepthSalt : 0);
            ensurePixelShader(pk, sh, materials);
            if (!sh.VsCode || !sh.PsCode)
                return;

            // pipeline
            PsoKey k;
            buildPipelineKey(s, a, sh.Vh, sh.Ph, k);
            ID3D12PipelineState* pso = ensurePipeline(k, sh.VsCode, sh.PsCode);
            if (!pso)
                return;
            m_Cl->SetPipelineState(pso);

            // constants
            GuestExtent size;
            SurfaceSize(m_BoundRt ? s.rt : s.zs, size.W, size.H);
            DrawConstants c{};
            uploadConstants(s, sh, k, stages, size, c);

            if (m_Cap)
            {
                captureDraw(s, prim, count, k, c, stages);
                endDrawCapture(s, a, count, c);
                captureShaders(s, a, sh, pk, materials);
            }

            // texture views and samplers, viewport and scissor, blend factor and stencil reference
            setTextureViewsAndSamplers(s, a, stages);
            setViewportScissor(s, size);
            setBlendFactorStencilRef(s);

            // geometry
            drawGeometry(a);
            if (m_SceneEffect && m_DrawList != UINT32_MAX && !m_ForegroundTarget && m_DrawRt && m_DrawRt->gw == m_GuestW && m_DrawRt->gh == m_GuestH)
                m_ScenePending = true;
        }

        // a guest rect scaled to the target and clamped to it
        D3D12_RECT scaledRect(const Target& t, int x0, int y0, int x1, int y1)
        {
            const float sx = float(t.w) / t.gw, sy = float(t.h) / t.gh;
            return { std::clamp<LONG>(LONG(x0 * sx), 0, t.w), std::clamp<LONG>(LONG(y0 * sy), 0, t.h),
                     std::clamp<LONG>(LONG(x1 * sx), 0, t.w), std::clamp<LONG>(LONG(y1 * sy), 0, t.h) };
        }

        void D3D12Backend::releasePausedScene()
        {
            if (m_PauseBackground)
                currentFrame().Garbage.push_back(m_PauseBackground);
            if (m_PauseOutput.res)
            {
                currentFrame().Garbage.push_back(m_PauseOutput.res);
                m_FreeRTV.push_back(m_PauseOutput.view);
            }
            if (m_PauseOutput.fb)
                Release(std::move(m_PauseOutput.fb));
            m_PauseBackground.Reset();
            m_PauseOutput = {};
            m_PauseActive = m_PauseFlash = false;
            m_PauseCanvasFrame = UINT64_MAX;
            m_BoundRt = m_BoundDs = nullptr;
        }

        D3D12_VIEWPORT D3D12Backend::presentationViewport() const
        {
            const auto bounds = game::presentationBounds(float(m_BbW), float(m_BbH), game::aspect());
            return { bounds.Left, bounds.Top, bounds.Width, bounds.Height, 0, 1 };
        }

        bool D3D12Backend::configureCanvas(Target& canvas, std::uint32_t w, std::uint32_t h, std::uint32_t samples)
        {
            if (canvas.res && canvas.w == w && canvas.h == h && ms(canvas) == samples)
                return true;
            auto desc = texture2DDesc(canvas.fmt, w, h);
            desc.SampleDesc.Count = samples;
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
            ComPtr<ID3D12Resource> output;
            if (FAILED(m_Dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&output))))
                return false;
            if (!canvas.res)
            {
                if (m_FreeRTV.empty())
                    return false;
                canvas.view = m_FreeRTV.back();
                m_FreeRTV.pop_back();
            }
            if (canvas.res)
                Release(std::move(canvas.res));
            if (canvas.fb)
                Release(std::move(canvas.fb));
            canvas.res = std::move(output);
            canvas.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
            canvas.w = w;
            canvas.h = h;
            m_Dev->CreateRenderTargetView(canvas.res.Get(), nullptr, View(canvas));
            return true;
        }

        void D3D12Backend::releaseAlternate(PresentationSurface& storage)
        {
            auto& alternate = storage.Alternate;
            if (alternate.res)
            {
                m_FreeRTV.push_back(alternate.view);
                Release(std::move(alternate.res));
            }
            if (alternate.fb)
                Release(std::move(alternate.fb));
        }

        ID3D12Resource* D3D12Backend::sceneBackground(Target& target, D3D12_RESOURCE_STATES*& state)
        {
            auto* source = flat(target, state);
            if (source && m_SceneEffect && m_ScenePending)
            {
                Transition(source, *state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                auto* filtered = applyFrameEffect(source, target.fmt, target.w, target.h);
                if (filtered != source)
                    state = &m_EffectTargets.back().State;
                m_ScenePending = false;
                return filtered;
            }
            return source;
        }

        bool D3D12Backend::exchangeSurface(Target& target, PresentationSurface& storage, bool discard)
        {
            if (!discard)
            {
                D3D12_RESOURCE_STATES* state;
                auto* source = storage.Presenting ? flat(target, state) : sceneBackground(target, state);
                if (!source)
                    return false;
                copyToCanvas(source, *state, storage.Alternate);
            }
            storage.exchange(target);
            m_BoundRt = m_BoundDs = nullptr;
            return true;
        }

        void D3D12Backend::selectSurfaceDensity(Target& target, bool foreground, bool discard)
        {
            const auto existing = m_PresentationSurfaces.find(&target);
            if (!foreground)
            {
                if (existing != m_PresentationSurfaces.end() && existing->second.Presenting)
                    exchangeSurface(target, existing->second, discard);
                return;
            }
            const auto viewport = presentationViewport();
            const auto width = std::uint32_t(std::max(1.f, viewport.Width));
            const auto height = std::uint32_t(std::max(1.f, viewport.Height));
            const auto samples = m_IncludeForeground ? m_MSAA : 1u;
            if (existing != m_PresentationSurfaces.end() && existing->second.Presenting)
            {
                if (width == target.w && height == target.h && ms(target) == samples)
                    return;
                if (!exchangeSurface(target, existing->second, discard))
                    return;
            }
            const bool filterScene = m_SceneEffect && m_ScenePending;
            if (target.w >= width && target.h >= height && ms(target) == samples && !filterScene)
                return;
            auto& storage = m_PresentationSurfaces[&target];
            if (m_Presents < storage.RetryFrame)
                return;
            storage.Alternate.fmt = target.fmt;
            if (!configureCanvas(storage.Alternate, width, height, samples) || !exchangeSurface(target, storage, discard))
                storage.RetryFrame = m_Presents + 60;
        }

        void D3D12Backend::pauseOverlay(const State& s, bool enabled)
        {
            m_PauseFlash = enabled;
            if (!enabled || !m_PauseRequested)
                return;
            if (!m_PauseBackground)
            {
                Target* scene = findTarget(s.rt, false);
                if (!scene || !scene->res)
                    return;
                D3D12_RESOURCE_STATES* state;
                auto* source = sceneBackground(*scene, state);
                if (!source)
                    return;
                D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
                auto desc = source->GetDesc();
                desc.Flags = D3D12_RESOURCE_FLAG_NONE;
                if (FAILED(m_Dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_PauseBackground))))
                    return;
                Transition(source, *state, D3D12_RESOURCE_STATE_COPY_SOURCE);
                m_Cl->CopyResource(m_PauseBackground.Get(), source);
                m_PauseBackgroundState = D3D12_RESOURCE_STATE_COPY_DEST;
                m_PauseOutput.fmt = scene->fmt;
                m_PauseOutput.gw = scene->gw;
                m_PauseOutput.gh = scene->gh;
                m_PauseOutput.range = scene->range;
            }
            const auto viewport = presentationViewport();
            const auto width = std::uint32_t(std::max(1.f, viewport.Width)), height = std::uint32_t(std::max(1.f, viewport.Height));
            const auto samples = m_IncludeForeground ? m_MSAA : 1u;
            if (m_PauseOutput.w != width || m_PauseOutput.h != height || (m_PauseOutput.res && ms(m_PauseOutput) != samples))
                m_PauseCanvasFrame = UINT64_MAX;
            if (!configureCanvas(m_PauseOutput, width, height, samples) && !m_PauseOutput.res)
            {
                releasePausedScene();
                return;
            }
            m_PauseActive = true;
            if (m_PauseCanvasFrame == m_Presents)
                return;
            m_PauseCanvasFrame = m_Presents;
            copyToCanvas(m_PauseBackground.Get(), m_PauseBackgroundState, m_PauseOutput);
        }

        void D3D12Backend::copyToCanvas(ID3D12Resource* source, D3D12_RESOURCE_STATES& state, Target& canvas)
        {
            const auto desc = source->GetDesc();
            if (desc.Width == canvas.w && desc.Height == canvas.h && ms(canvas) == 1)
            {
                Transition(source, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
                Transition(canvas.res.Get(), canvas.state, D3D12_RESOURCE_STATE_COPY_DEST);
                m_Cl->CopyResource(canvas.res.Get(), source);
            }
            else
            {
                Transition(source, state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                Transition(canvas.res.Get(), canvas.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                setBlitTarget(View(canvas), canvas.w, canvas.h);
                const float uv[]{ 0, 0, 1, 1 };
                blit(source, canvas.fmt, uv, { .Alpha = true, .RTV = canvas.fmt, .Samples = ms(canvas) });
            }
            m_BoundRt = m_BoundDs = nullptr;
        }

        // rs: the rects buffer, reused across targets
        void D3D12Backend::clearTarget(Target& t, const State& s, const ClearArgs& c, std::vector<D3D12_RECT>& rs)
        {
            rs.clear();
            if (c.Count && c.Rects)
            {
                for (uint32_t i = 0; i < c.Count; i++)
                {
                    int32_t r[4];
                    std::memcpy(r, c.Rects + size_t(i) * sizeof(r), sizeof(r));
                    rs.push_back(scaledRect(t, r[0], r[1], r[2], r[3]));
                }
            }
            else
            {
                const auto& v = s.viewport;
                rs.push_back(scaledRect(t, int(v.x), int(v.y), int(v.x + v.w), int(v.y + v.h)));
            }
            if (t.depth)
            {
                Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                D3D12_CLEAR_FLAGS cf = D3D12_CLEAR_FLAGS(((c.Flags & kClearZ) ? D3D12_CLEAR_FLAG_DEPTH : 0) | ((c.Flags & kClearStencil) ? D3D12_CLEAR_FLAG_STENCIL : 0));
                m_Cl->ClearDepthStencilView(cpu(m_DSVHeap.Get(), t.view, m_DSVInc), cf, std::clamp(c.Z, 0.0f, 1.0f), UINT8(c.Stencil), UINT(rs.size()), rs.data());
            }
            else
            {
                // pixels the CPU wrote before this clear go in first, a later upload would paint over the clear
                if (latchCPUWrite(t))
                    uploadTarget(t, s.rt);
                Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                float col[4];
                color(c.Color, col);
                for (int i = 0; t.range != 1 && i < 3; i++) col[i] /= t.range;
                m_Cl->ClearRenderTargetView(cpu(m_RTVHeap.Get(), t.view, m_RTVInc), col, UINT(rs.size()), rs.data());
            }
            t.drawn = true;
        }

        void D3D12Backend::Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil)
        {
            if (flags & s_ClearPauseScene)
            {
                m_PauseRequested = color != 0;
                if (!m_PauseRequested && m_PauseActive)
                    releasePausedScene();
                return;
            }
            if (flags & s_ClearFlashOverlay)
            {
                pauseOverlay(s, color != 0);
                return;
            }
            if (flags & s_ClearHUD)
            {
                m_ForegroundTarget = color ? s.rt.data : 0;
                if (m_Cap)
                    fprintf(m_Cap, "%04u HUD %s rt %08X ds %08X\n", m_CapI++, color ? "begin" : "end", s.rt.data, s.zs.data);
                return;
            }
            if (m_PauseActive)
                return;
            if (flags & s_ClearDrawList)
            {
                if (m_Cap)
                    fprintf(m_Cap, "%04u draw list %u -> %u rt %08X\n", m_CapI++, m_DrawList, color, s.rt.data);
                m_DrawList = color;
                return;
            }
            PerfScope perf_clear{ s_Perf.Clear };
            if (m_Cap)
            {
                capStep(s.rt);
                fprintf(m_Cap, "%04u clear rt %08X ds %08X flags %X color %08X z %.3f\n", m_CapI++, s.rt.data, s.zs.data, flags, color, z);
            }
            Target* rt = (flags & kClearTarget) ? ensureTarget(s.rt, false) : nullptr;
            if (rt)
            {
                const bool whole = !count && !s.viewport.x && !s.viewport.y && s.viewport.w >= rt->gw && s.viewport.h >= rt->gh;
                selectSurfaceDensity(*rt, false, whole);
            }
            Target* ds = (flags & (kClearZ | kClearStencil)) ? ensureTarget(s.zs, true) : nullptr;
            uint32_t gw;
            uint32_t gh;
            SurfaceSize(rt ? s.rt : s.zs, gw, gh);
            std::vector<D3D12_RECT> rs;
            ClearArgs c{ .Count = count, .Rects = rects, .Flags = flags, .Color = color, .Z = z, .Stencil = stencil };
            for (Target* t : { rt, ds })
            {
                if (t)
                    clearTarget(*t, s, c, rs);
            }
        }

        // CopyRects' guest lists: src_rects RECTs, dst_points POINTs, all int32
        constexpr uint32_t s_GuestRectBytes = 16;
        constexpr uint32_t s_RectLeft = 0;
        constexpr uint32_t s_RectTop = 4;
        constexpr uint32_t s_RectRight = 8;
        constexpr uint32_t s_RectBottom = 12;
        constexpr uint32_t s_GuestPointBytes = 8;
        constexpr uint32_t s_PointX = 0;
        constexpr uint32_t s_PointY = 4;

        struct GuestRect
        {
            int32_t Left;
            int32_t Top;
            int32_t Right;
            int32_t Bottom;
        };

        struct GuestPoint
        {
            int32_t X;
            int32_t Y;
        };

        GuestRect readGuestRect(uint32_t rects, uint32_t i)
        {
            uint32_t r = rects + i * s_GuestRectBytes;
            GuestRect g;
            g.Left = int32_t(kernel::R32(r + s_RectLeft));
            g.Top = int32_t(kernel::R32(r + s_RectTop));
            g.Right = int32_t(kernel::R32(r + s_RectRight));
            g.Bottom = int32_t(kernel::R32(r + s_RectBottom));
            return g;
        }

        GuestPoint readGuestPoint(uint32_t points, uint32_t i)
        {
            uint32_t p = points + i * s_GuestPointBytes;
            GuestPoint g;
            g.X = int32_t(kernel::R32(p + s_PointX));
            g.Y = int32_t(kernel::R32(p + s_PointY));
            return g;
        }

        // a drawn copy's rect in guest pixels: the source corners and where it lands
        struct DrawnRect
        {
            float X0 = 0;
            float Y0 = 0;
            float X1 = 0;
            float Y1 = 0;
            float Dx = 0;
            float Dy = 0;
        };

        // without dst_points the rect lands where it is
        DrawnRect readDrawnRect(uint32_t src_rects, uint32_t dst_points, uint32_t i)
        {
            GuestRect g = readGuestRect(src_rects, i);
            DrawnRect r;
            r.X0 = float(g.Left);
            r.Y0 = float(g.Top);
            r.X1 = float(g.Right);
            r.Y1 = float(g.Bottom);
            r.Dx = r.X0;
            r.Dy = r.Y0;
            if (dst_points)
            {
                GuestPoint p = readGuestPoint(dst_points, i);
                r.Dx = float(p.X);
                r.Dy = float(p.Y);
            }
            return r;
        }

        // a guest coordinate read as unsigned, times the host scale
        UINT scaleUnsigned(int32_t v, float sc)
        {
            return UINT(uint32_t(v) * sc);
        }

        // a drawn copy's taps round down a ratio a hair over a whole number
        constexpr float s_TapsSlack = 1e-3f;

        // one blit per rect: for formats that differ or a multisampled target
        void D3D12Backend::copyByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t, const CopyList& l)
        {
            Transition(src_res, src_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            Transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            D3D12_CPU_DESCRIPTOR_HANDLE rh = cpu(m_RTVHeap.Get(), dst_t.view, m_RTVInc);
            m_Cl->OMSetRenderTargets(1, &rh, FALSE, nullptr);
            float src_scale = float(src_t.w) / src_t.gw;
            const float dst_scale = float(dst_t.w) / dst_t.gw, dstYScale = float(dst_t.h) / dst_t.gh;
            bool listed = l.Count && l.SrcRects;
            uint32_t n = listed ? l.Count : 1;
            for (uint32_t i = 0; i < n; i++)
            {
                float whole_w = float(std::min(src_t.gw, dst_t.gw));
                float whole_h = float(std::min(src_t.gh, dst_t.gh));
                DrawnRect r{ .X0 = 0, .Y0 = 0, .X1 = whole_w, .Y1 = whole_h };
                if (listed)
                    r = readDrawnRect(l.SrcRects, l.DstPoints, i);
                if (r.X1 <= r.X0 || r.Y1 <= r.Y0)
                    continue;
                D3D12_VIEWPORT vp{ r.Dx * dst_scale, r.Dy * dstYScale, (r.X1 - r.X0) * dst_scale, (r.Y1 - r.Y0) * dstYScale,
                                   0, 1 };
                LONG right = std::min(LONG(vp.TopLeftX + vp.Width), LONG(dst_t.w));
                LONG bottom = std::min(LONG(vp.TopLeftY + vp.Height), LONG(dst_t.h));
                D3D12_RECT scissor{ LONG(vp.TopLeftX), LONG(vp.TopLeftY), right, bottom };
                if (scissor.right <= scissor.left || scissor.bottom <= scissor.top)
                    continue;
                m_Cl->RSSetViewports(1, &vp);
                m_Cl->RSSetScissorRects(1, &scissor);
                float uv[4] = { r.X0 / src_t.gw, r.Y0 / src_t.gh, (r.X1 - r.X0) / src_t.gw, (r.Y1 - r.Y0) / src_t.gh };
                uint32_t taps = uint32_t(std::ceil(std::max(src_scale / dst_scale, 1.0f) - s_TapsSlack));
                float mul = 1 / dst_t.range;
                BlitOptions o{ .Alpha = true, .Taps = taps, .Mul = mul, .RTV = dst_t.fmt, .Samples = ms(dst_t) };
                blit(src_res, src_t.fmt, uv, o);
            }
            dst_t.drawn = true;
            m_BoundRt = m_BoundDs = nullptr;
        }

        // one CopyTextureRegion per rect, clamped to both targets
        void D3D12Backend::copyByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t, const CopyList& l)
        {
            Transition(src_res, src_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            Transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION dl{ dst_t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
            D3D12_TEXTURE_COPY_LOCATION sl{ src_res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
            const float dst_scale = float(dst_t.w) / dst_t.gw, dstYScale = float(dst_t.h) / dst_t.gh;
            bool listed = l.Count && l.SrcRects;
            uint32_t n = listed ? l.Count : 1;
            for (uint32_t i = 0; i < n; i++)
            {
                D3D12_BOX b{ 0, 0, 0, std::min(src_t.w, dst_t.w), std::min(src_t.h, dst_t.h), 1 };
                uint32_t dx = 0;
                uint32_t dy = 0;
                if (listed)
                {
                    GuestRect r = readGuestRect(l.SrcRects, i);
                    b.left = scaleUnsigned(r.Left, dst_scale);
                    b.top = scaleUnsigned(r.Top, dstYScale);
                    b.right = std::min(scaleUnsigned(r.Right, dst_scale), src_t.w);
                    b.bottom = std::min(scaleUnsigned(r.Bottom, dstYScale), src_t.h);
                    dx = b.left;
                    dy = b.top;
                    if (l.DstPoints)
                    {
                        GuestPoint p = readGuestPoint(l.DstPoints, i);
                        dx = scaleUnsigned(p.X, dst_scale);
                        dy = scaleUnsigned(p.Y, dstYScale);
                    }
                }
                if (b.right <= b.left || b.bottom <= b.top || dx >= dst_t.w || dy >= dst_t.h)
                    continue;
                b.right = std::min<UINT>(b.right, b.left + dst_t.w - dx);
                b.bottom = std::min<UINT>(b.bottom, b.top + dst_t.h - dy);
                m_Cl->CopyTextureRegion(&dl, dx, dy, 0, &sl, &b);
            }
            dst_t.drawn = true;
            m_BoundRt = m_BoundDs = nullptr;
        }

        void D3D12Backend::Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points)
        {
            if (m_PauseActive && !m_PauseFlash)
                return;
            PerfScope perf_copy{ s_Perf.Copy };
            Target* src_t = findTarget(src, false);
            if (m_Cap)
            {
                const char* from = "memory";
                if (src_t)
                    from = src_t->drawn ? "target" : "idle target";
                fprintf(m_Cap, "%04u copy %08X %s to %08X\n", m_CapI++, src.data, from, dst.data);
            }
            // pixels the CPU made: the copy happens in memory, textures and targets pick it up from there
            if (!src_t || !src_t->drawn)
            {
                if (!CopySurfaceMemory(src, dst, count, src_rects, dst_points))
                {
                    LOG_FIRST(8, "d3d12: CopyRects %08X to %08X skipped", src.data, dst.data);
                }
                else if (Target* dst_t = findTarget(dst, false))
                {
                    uploadTarget(*dst_t, dst);
                }
                return;
            }
            resolve(*src_t);
            Target* dst_t = ensureTarget(dst, false);
            if (!dst_t || src_t == dst_t)
                return;
            D3D12_RESOURCE_STATES* st;
            ID3D12Resource* from = flat(*src_t, st);
            if (!from)
                return;
            CopyList l{ .Count = count, .SrcRects = src_rects, .DstPoints = dst_points };
            const bool sameDensity = std::uint64_t(src_t->w) * dst_t->gw == std::uint64_t(dst_t->w) * src_t->gw && std::uint64_t(src_t->h) * dst_t->gh == std::uint64_t(dst_t->h) * src_t->gh;
            if (!sameDensity || src_t->fmt != dst_t->fmt || ms(*dst_t) > 1)
            {
                // formats differ, or a multisampled target takes no copy: drawn across
                copyByDraw(*src_t, from, *st, *dst_t, l);
                return;
            }
            copyByRegion(*src_t, from, *st, *dst_t, l);
            if (m_Cap)
            {
                char name[32];
                snprintf(name, sizeof(name), "%04u_copy_%08X", m_CapI, dst_t->data);
                capSave(*dst_t, name, dst_t->range);
            }
        }

        // the output the window's display has: a factory made before Windows HDR was switched no longer tells
        void D3D12Backend::updateHDRDisplay()
        {
            HMONITOR mon = MonitorFromWindow(static_cast<HWND>(app::Window()), MONITOR_DEFAULTTONEAREST);
            if (mon == m_HDRMon && m_Factory->IsCurrent())
                return;
            m_HDRMon = mon;
            ComPtr<IDXGIFactory4> fresh;
            if (!m_Factory->IsCurrent() && SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&fresh))))
                m_Factory = fresh;
            DXGI_OUTPUT_DESC1 desc{};
            bool found = findOutput(m_Factory.Get(), mon, desc);
            m_HDRDisplay = found && desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            bool known_peak = found && desc.MaxLuminance > 0 && desc.MaxLuminance <= s_MaxPeakNits;
            m_PeakNits = known_peak ? desc.MaxLuminance : s_DefaultPeakNits;
            m_PaperNits = sdrWhiteNits(mon);
            game::HDRDisplay = m_HDRDisplay;
            LOGR("Display HDR: %s, peak %.0f nits, SDR white %.0f nits", m_HDRDisplay ? "on" : "off", m_PeakNits, m_PaperNits);
        }

        void D3D12Backend::resizeSwap()
        {
            HWND hwnd = static_cast<HWND>(app::Window());
            RECT rc;
            GetClientRect(hwnd, &rc);
            uint32_t w = std::max<LONG>(rc.right - rc.left, 1);
            uint32_t h = std::max<LONG>(rc.bottom - rc.top, 1);
            bool hdr = m_HDRDisplay && game::opt().HDROutput;
            if (w == m_BbW && h == m_BbH && hdr == m_HDRWant)
                return;
            Flush();
            for (auto& f : m_Frames)
            {
                if (f.Fence)
                    waitFence(f.Fence);
            }
            for (auto& b : m_Bb) b.Reset();
            m_HDRWant = hdr;
            m_HDROut = hdr && resizeBackBuffers(w, h, s_HDR10Format, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
            if (!m_HDROut)
                resizeBackBuffers(w, h, s_BGRA, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
            if (hdr && !m_HDROut)
                LOGR("Display HDR: the swap chain can't show HDR10, SDR it is");
            createBackBufferViews();
            m_BbW = w;
            m_BbH = h;
        }

        // false when the swap chain can't present in that colour space
        bool D3D12Backend::resizeBackBuffers(uint32_t w, uint32_t h, DXGI_FORMAT fmt, DXGI_COLOR_SPACE_TYPE space)
        {
            UINT flags = m_Tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
            if (FAILED(m_Swap->ResizeBuffers(s_Frames, w, h, fmt, flags)))
                return false;
            UINT support = 0;
            m_Swap->CheckColorSpaceSupport(space, &support);
            if (!(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
                return false;
            return SUCCEEDED(m_Swap->SetColorSpace1(space));
        }

        void D3D12Backend::drawFrame(Target* t, uint32_t bi)
        {
            D3D12_RESOURCE_STATES bs = D3D12_RESOURCE_STATE_PRESENT;
            ID3D12Resource* r = prepareShownFrame(t);
            Transition(m_Bb[bi].Get(), bs, D3D12_RESOURCE_STATE_RENDER_TARGET);
            D3D12_CPU_DESCRIPTOR_HANDLE rh = cpu(m_RTVHeap.Get(), s_RTVCount + bi, m_RTVInc);
            // without its targets an HDR10 back buffer stays black: the SDR pipelines don't match its format
            if (!m_HDROut)
            {
                drawSDRFrame(t, r, rh);
            }
            else if (ensureOutTargets())
            {
                drawHDRFrame(t, r, rh);
            }
            else
            {
                float black[4] = { 0, 0, 0, 1 };
                m_Cl->ClearRenderTargetView(rh, black, 0, nullptr);
            }
            Transition(m_Bb[bi].Get(), bs, D3D12_RESOURCE_STATE_PRESENT);
        }

        // what the frame shows: the resolved frame, ready for presentation
        ID3D12Resource* D3D12Backend::prepareShownFrame(Target* t)
        {
            if (!t)
                return nullptr;
            D3D12_RESOURCE_STATES* st;
            ID3D12Resource* r = m_SceneEffect ? sceneBackground(*t, st) : flat(*t, st);
            if (!r)
                return nullptr;
            Transition(r, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            return m_SceneEffect ? r : applyFrameEffect(r, t->fmt, t->w, t->h);
        }

        void D3D12Backend::releaseEffectTargets()
        {
            for (auto& target : m_EffectTargets)
                if (target.Texture)
                    Release(std::move(target.Texture));
            m_EffectTargets.clear();
            m_EffectViews.Reset();
        }

        bool D3D12Backend::buildFrameEffect(const blackout::FrameProgram& program, DXGI_FORMAT format, uint32_t width, uint32_t height)
        {
            if (!program.HLSL || !program.PassCount || !program.Passes || program.PassCount > UINT_MAX || (program.ImageCount && !program.Images))
                return false;
            D3D12_DESCRIPTOR_HEAP_DESC heap{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, static_cast<UINT>(program.PassCount) };
            if (FAILED(m_Dev->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_EffectViews))))
                return false;
            if (m_EffectImages.empty())
            {
                m_EffectImages.resize(program.ImageCount);
                for (size_t i = 0; i < program.ImageCount; ++i)
                {
                    const auto& image = program.Images[i];
                    if (!image.Pixels || !image.RowBytes || !image.Width || !image.Height || !createEffectImage(m_EffectImages[i], image))
                        return false;
                }
            }
            for (size_t i = 0; i < program.PassCount; ++i)
            {
                const auto& pass = program.Passes[i];
                if (!pass.Vertex || !pass.Pixel)
                    return false;
                for (const auto& binding : pass.Textures)
                    if ((binding.Source == blackout::FrameSource::Image && binding.Index >= program.ImageCount) ||
                        (binding.Source == blackout::FrameSource::Pass && binding.Index >= i))
                        return false;
                auto& target = m_EffectTargets.emplace_back();
                target.Format = pass.Output == DXGI_FORMAT_UNKNOWN ? format : pass.Output;
                target.Pipeline = ensurePassPipeline(program.HLSL, pass.Vertex, pass.Pixel, target.Format, -1);
                if (!target.Pipeline)
                    return false;
                auto desc = texture2DDesc(target.Format, width, height);
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                D3D12_HEAP_PROPERTIES properties{ D3D12_HEAP_TYPE_DEFAULT };
                if (FAILED(m_Dev->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, target.State, nullptr, IID_PPV_ARGS(&target.Texture))))
                    return false;
                target.View = cpu(m_EffectViews.Get(), static_cast<UINT>(i), m_RTVInc);
                m_Dev->CreateRenderTargetView(target.Texture.Get(), nullptr, target.View);
            }
            return true;
        }

        ID3D12Resource* D3D12Backend::applyFrameEffect(ID3D12Resource* input, DXGI_FORMAT format, uint32_t width, uint32_t height)
        {
            auto provider = m_FrameProvider;
            const auto* program = m_FrameProgram;
            const bool changed = provider != m_EffectProvider || program != m_EffectProgram;
            if (changed)
            {
                for (auto& image : m_EffectImages)
                    if (image)
                        Release(std::move(image));
                m_EffectImages.clear();
                m_EffectProvider = std::move(provider);
                m_EffectProgram = program;
            }
            if (changed || (program && (format != m_EffectFormat || width != m_EffectWidth || height != m_EffectHeight)))
            {
                releaseEffectTargets();
                m_EffectFormat = format;
                m_EffectWidth = width;
                m_EffectHeight = height;
                m_EffectReady = program && buildFrameEffect(*program, format, width, height);
                if (m_EffectReady)
                    LOGR("Frame effect: %zu passes at %ux%u", program->PassCount, width, height);
                if (program && !m_EffectReady)
                {
                    releaseEffectTargets();
                    for (auto& image : m_EffectImages)
                        if (image)
                            Release(std::move(image));
                    m_EffectImages.clear();
                    LOGE("Frame effect initialization failed for %ux%u", width, height);
                }
            }
            if (!m_EffectReady)
                return input;
            const float metrics[8]{ 1.f / width, 1.f / height, float(width), float(height) };
            for (size_t i = 0; i < program->PassCount; ++i)
            {
                auto& target = m_EffectTargets[i];
                const auto& pass = program->Passes[i];
                ID3D12Resource* textures[3]{};
                DXGI_FORMAT formats[3]{};
                for (size_t n = 0; n < std::size(textures); ++n)
                {
                    const auto& binding = pass.Textures[n];
                    switch (binding.Source)
                    {
                    case blackout::FrameSource::Input:
                        textures[n] = input;
                        formats[n] = format;
                        break;
                    case blackout::FrameSource::Image:
                        textures[n] = m_EffectImages[binding.Index].Get();
                        formats[n] = program->Images[binding.Index].Format;
                        break;
                    case blackout::FrameSource::Pass:
                        textures[n] = m_EffectTargets[binding.Index].Texture.Get();
                        formats[n] = m_EffectTargets[binding.Index].Format;
                        break;
                    case blackout::FrameSource::None:
                        break;
                    }
                }
                Transition(target.Texture.Get(), target.State, D3D12_RESOURCE_STATE_RENDER_TARGET);
                if (pass.Clear)
                {
                    constexpr float clear[4]{};
                    m_Cl->ClearRenderTargetView(target.View, clear, 0, nullptr);
                }
                drawPass(target.Pipeline, target.View, width, height, textures, formats, metrics, -1);
                Transition(target.Texture.Get(), target.State, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            }
            return m_EffectTargets.back().Texture.Get();
        }

        bool D3D12Backend::createEffectImage(ComPtr<ID3D12Resource>& r, const blackout::FrameImage& image)
        {
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
            D3D12_RESOURCE_DESC td = texture2DDesc(image.Format, image.Width, image.Height);
            D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
            if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, st, nullptr, IID_PPV_ARGS(&r))))
            {
                return false;
            }
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT rows{};
            UINT64 bytes{}, total{};
            m_Dev->GetCopyableFootprints(&td, 0, 1, 0, &footprint, &rows, &bytes, &total);
            if (!rows || total == UINT64_MAX || bytes > image.RowBytes)
                return false;
            Alloc a = upload(total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            for (UINT y = 0; y < rows; ++y)
                std::memcpy(a.CPU + size_t(y) * footprint.Footprint.RowPitch, image.Pixels + size_t(y) * image.RowBytes, bytes);
            D3D12_TEXTURE_COPY_LOCATION dl{ r.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
            D3D12_TEXTURE_COPY_LOCATION sl{ a.Res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
            sl.PlacedFootprint = footprint;
            sl.PlacedFootprint.Offset = a.Off;
            m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
            Transition(r.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            return true;
        }

        void D3D12Backend::drawSDRFrame(Target* t, ID3D12Resource* r, D3D12_CPU_DESCRIPTOR_HANDLE bb)
        {
            float black[4] = { 0, 0, 0, 1 };
            m_Cl->ClearRenderTargetView(bb, black, 0, nullptr);
            m_Cl->OMSetRenderTargets(1, &bb, FALSE, nullptr);
            m_BoundRt = m_BoundDs = nullptr;
            if (t)
                blitFrame(*t, r, s_BGRA);
            recordOutputPasses(bb);
            renderUI();
        }

        bool D3D12Backend::ensureOutTargets()
        {
            if (m_Out[s_OutFrame] && m_Out[s_OutPanel] && m_OutW == m_BbW && m_OutH == m_BbH)
                return true;
            m_OutW = m_BbW;
            m_OutH = m_BbH;
            return createOutTarget(s_OutFrame, s_OutFrameFormat) && createOutTarget(s_OutPanel, s_BGRA);
        }

        bool D3D12Backend::createOutTarget(int i, DXGI_FORMAT fmt)
        {
            if (m_Out[i])
                Release(std::move(m_Out[i]));
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
            D3D12_RESOURCE_DESC td = texture2DDesc(fmt, m_BbW, m_BbH);
            td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            m_OutState[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
            HRESULT hr = m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, m_OutState[i], nullptr, IID_PPV_ARGS(&m_Out[i]));
            if (FAILED(hr))
            {
                LOGE("d3d12: no %ux%u HDR10 output target", m_BbW, m_BbH);
                return false;
            }
            m_Dev->CreateRenderTargetView(m_Out[i].Get(), nullptr, outView(i));
            return true;
        }

        // frame and panel into their own targets, then both into the back buffer as HDR10, panel at SDR white
        void D3D12Backend::drawHDRFrame(Target* t, ID3D12Resource* r, D3D12_CPU_DESCRIPTOR_HANDLE bb)
        {
            D3D12_CPU_DESCRIPTOR_HANDLE frame = outView(s_OutFrame);
            D3D12_CPU_DESCRIPTOR_HANDLE panel = outView(s_OutPanel);
            float clear[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < s_OutTargets; i++)
            {
                Transition(m_Out[i].Get(), m_OutState[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
            }
            m_Cl->ClearRenderTargetView(frame, clear, 0, nullptr);
            m_Cl->ClearRenderTargetView(panel, clear, 0, nullptr);
            m_Cl->OMSetRenderTargets(1, &frame, FALSE, nullptr);
            m_BoundRt = m_BoundDs = nullptr;
            if (t)
                blitFrame(*t, r, s_OutFrameFormat);
            m_Cl->OMSetRenderTargets(1, &panel, FALSE, nullptr);
            recordOutputPasses(panel);
            renderUI();
            begin(); // renderUI left ImGui's heap and root signature bound
            for (int i = 0; i < s_OutTargets; i++)
            {
                Transition(m_Out[i].Get(), m_OutState[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            }
            ID3D12Resource* const src[3] = { m_Out[s_OutFrame].Get(), m_Out[s_OutPanel].Get(), nullptr };
            const DXGI_FORMAT fmt[3] = { s_OutFrameFormat, s_BGRA, s_BGRA };
            float p[8] = { m_PaperNits, m_PeakNits, 0, 0 };
            Pass(s_HDRHLSL, "hdr10", s_HDR10Format, bb, m_BbW, m_BbH, src, fmt, p, -1);
        }

        // the frame letterboxed to the game's aspect into the bound target
        void D3D12Backend::blitFrame(Target& t, ID3D12Resource* r, DXGI_FORMAT rtv)
        {
            float uv[4] = { 0, 0, 1, 1 };
            const auto vp = presentationViewport();
            D3D12_RECT scissor{ 0, 0, LONG(m_BbW), LONG(m_BbH) };
            m_Cl->RSSetViewports(1, &vp);
            m_Cl->RSSetScissorRects(1, &scissor);
            auto filter = mods::service<mods::ColourFilter>("display.colour-matrix.1");
            if (r)
                blit(r, t.fmt, uv, { .Gamma = m_Gamma, .RTV = rtv, .Colour = filter ? filter->matrix() : nullptr });
        }

        void D3D12Backend::recordOutputPasses(D3D12_CPU_DESCRIPTOR_HANDLE destination)
        {
            const auto revision = mods::serviceRevision();
            if (revision != m_OutputRevision)
            {
                m_OutputPasses.clear();
                for (const auto& service : mods::services(blackout::OutputPassPrefix))
                    m_OutputPasses.emplace_back(std::static_pointer_cast<const blackout::OutputPass>(service));
                m_OutputRevision = revision;
            }
            if (m_OutputPasses.empty())
                return;
            const auto vp = presentationViewport();
            const blackout::OutputFrame frame{ m_Dev.Get(), m_Cl.Get(), m_BbW, m_BbH, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, this,
                                               [](void* context, std::uint64_t size, std::uint32_t alignment, blackout::FrameUpload& allocation)
            {
                auto& backend = *static_cast<D3D12Backend*>(context);
                if (!size || size > s_UploadSize || !std::has_single_bit(alignment) || alignment > 65536)
                    return false;
                const auto& current = backend.currentFrame();
                const auto offset = (current.Used + alignment - 1) & ~std::uint64_t(alignment - 1);
                if (offset > s_UploadSize - size || !current.Map)
                    return false;
                const auto chunk = backend.upload(size, alignment);
                allocation = { chunk.Res, chunk.CPU, chunk.Off, chunk.GPU };
                return true;
            },
                                               [](void* context, IUnknown* object)
            {
                if (object)
                    static_cast<D3D12Backend*>(context)->currentFrame().OutputReferences.emplace_back(object);
            } };
            for (const auto& entry : m_OutputPasses)
            {
                if (auto pass = entry.lock())
                {
                    setBlitTarget(destination, m_BbW, m_BbH);
                    pass->record(frame);
                }
            }
            setBlitTarget(destination, m_BbW, m_BbH);
        }

        void D3D12Backend::renderUI()
        {
            std::lock_guard lock(app::UiLock());
            ImGui_ImplDX12_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            if (app::kGame.ui)
                app::kGame.ui(m_FPS);
            ImGui::Render();
            ID3D12DescriptorHeap* uh[] = { m_UIHeap.Get() };
            m_Cl->SetDescriptorHeaps(1, uh);
            ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), m_Cl.Get());
        }

        void D3D12Backend::finishCapture(const Surface& front)
        {
            capStep(Surface{});
            Target* final = m_PauseActive ? &m_PauseOutput : findTarget(front, false);
            if (final)
            {
                std::fprintf(m_Cap, "presenting %ux%u pixels (guest %ux%u)\n", final->w, final->h, final->gw, final->gh);
                capSave(*final, "final", final->range);
            }
            fclose(m_Cap);
            m_Cap = nullptr;
            LOGI("d3d12: frame captured to %s", m_CapDir.string().c_str());
        }

        void D3D12Backend::startCapture()
        {
            SYSTEMTIME tm;
            GetLocalTime(&tm);
            char stamp[32];
            snprintf(stamp, sizeof(stamp), "%02u%02u%02u", tm.wHour, tm.wMinute, tm.wSecond);
            std::error_code ec;
            m_CapDir = std::filesystem::weakly_canonical(app::ExeDir() / diag::CaptureDir() / stamp, ec);
            std::filesystem::create_directories(m_CapDir, ec);
            m_Cap = _wfopen((m_CapDir / "frame.txt").c_str(), L"w");
            m_CapI = m_CapRt = 0;
            m_CapLights.clear();
            m_CapSh.clear();
        }

        // ramp_ holds the red, green and blue ramps, 256 entries each
        constexpr int s_RampRed = 0;
        constexpr int s_RampGreen = 256;
        constexpr int s_RampBlue = 512;

        void D3D12Backend::uploadGammaRamp()
        {
            constexpr uint32_t kRampBytes = 256 * 4; // one BGRA texel per ramp entry
            m_RampDirty = false;
            Alloc a = upload(kRampBytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            bool identity = true;
            for (int i = 0; i < 256; i++)
            {
                uint8_t* p = a.CPU + i * 4;
                p[0] = m_Ramp[s_RampBlue + i];
                p[1] = m_Ramp[s_RampGreen + i];
                p[2] = m_Ramp[s_RampRed + i];
                p[3] = 255;
                identity &= m_Ramp[s_RampRed + i] == i && m_Ramp[s_RampGreen + i] == i && m_Ramp[s_RampBlue + i] == i;
            }
            m_Gamma = !identity;
            Transition(m_Lut.Get(), m_LutState, D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION dl{ m_Lut.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
            D3D12_TEXTURE_COPY_LOCATION sl{ a.Res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
            sl.PlacedFootprint.Offset = a.Off;
            sl.PlacedFootprint.Footprint = { DXGI_FORMAT_B8G8R8A8_UNORM, 256, 1, 1, kRampBytes };
            m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        }

        void D3D12Backend::releaseOldTextures()
        {
            constexpr uint64_t kSweepEvery = 60;   // presents between sweeps
            constexpr size_t kTexturesKept = 2048; // no sweep below this many
            constexpr uint64_t kIdleFrames = 600;
            // textures unused for ten seconds go, levels stream theirs in and out
            if (m_Presents % kSweepEvery != 0 || m_Textures.size() <= kTexturesKept)
                return;
            for (auto it = m_Textures.begin(); it != m_Textures.end();)
            {
                if (it->second.Frame + kIdleFrames < m_Presents)
                {
                    currentFrame().Garbage.push_back(it->second.Res);
                    it = m_Textures.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        void D3D12Backend::resetFrame()
        {
            Frame& f = currentFrame();
            if (f.Fence && m_Fence->GetCompletedValue() < f.Fence)
            {
                auto perf_wait = PerfClock::now();
                waitFence(f.Fence);
                s_Perf.Wait += perfMs(perf_wait);
            }
            f.Alloc->Reset();
            f.Garbage.clear();
            f.VideoLeases.clear();
            f.OutputReferences.clear();
            f.Used = 0;
            f.SRV = 0;
            m_Cl->Reset(f.Alloc.Get(), nullptr);
            begin();
        }

        void D3D12Backend::countFPS()
        {
            m_FPSN++;
            auto now = std::chrono::steady_clock::now();
            double el = std::chrono::duration<double>(now - m_FPST).count();
            if (el >= 0.5)
            {
                m_FPS = m_FPSN / el;
                m_FPSN = 0;
                m_FPST = now;
            }
        }

        void logPerf()
        {
            static PerfClock::time_point s_PerfStart = PerfClock::now();
            static uint64_t s_PerfFrames = 0;
            s_PerfFrames++;
            double el = perfMs(s_PerfStart);
            if (el >= 1000.0)
            {
                Perf& p = s_Perf;
                double n = double(s_PerfFrames);
                double host = p.Draw + p.Clear + p.Copy + p.Present + p.Sync;
                LOGR("perf: %.1f fps %.2f ms/frame | host %.2f (draw %.2f: assemble %.2f bind %.2f [check %.2f, upload %.2f] compile %.2f; "
                     "clear %.2f copy %.2f sync %.2f present %.2f [swap %.2f wait %.2f]) other %.2f",
                     n * 1000.0 / el, el / n, host / n, p.Draw / n, p.Assemble / n, p.Bind / n, p.Sig / n, p.Texup / n, p.Compile / n, p.Clear / n, p.Copy / n, p.Sync / n, p.Present / n, p.Swap / n, p.Wait / n, (el - host) / n);
                LOGR("perf: title thread per frame: recording %.2f ms, waiting %.2f ms (%.1f waits: read-back %.2f resource %.2f fence %.2f "
                     "flush %.2f copy %.2f, next frame %.2f) | read-backs waited for: %.1f lock, %.1f NOOVERWRITE",
                     g_perf_capture_ns.exchange(0) / n / 1e6, g_perf_wait_ns.exchange(0) / n / 1e6, g_perf_waits.exchange(0) / n, g_perf_wait_kind_ns[0].exchange(0) / n / 1e6, g_perf_wait_kind_ns[1].exchange(0) / n / 1e6, g_perf_wait_kind_ns[2].exchange(0) / n / 1e6, g_perf_wait_kind_ns[3].exchange(0) / n / 1e6, g_perf_wait_kind_ns[4].exchange(0) / n / 1e6, g_perf_wait_kind_ns[5].exchange(0) / n / 1e6, g_perf_sync_block.exchange(0) / n, g_perf_sync_late.exchange(0) / n);
                LOGR("perf: per frame %.0f draws (%.0f raw) %.0fk verts %.1f MB upload %.1f overflow | %.0f checks %.2f MB hashed | %.1f tex uploads "
                     "%.2f MB, %.1f new tex, %.1f new targets, %.1f target uploads, %.1f shrinks, %.1f read-backs %.1f late | %llu shaders %llu psos this second",
                     p.Draws / n, p.Raw / n, p.Verts / n / 1000.0, p.Upload / n / 1048576.0, p.Overflow / n, p.Sigs / n, p.SigBytes / n / 1048576.0, p.Texups / n, p.TexupBytes / n / 1048576.0, p.Newtex / n, p.Targets / n, p.Rtups / n, p.Shrinks / n, p.Syncs / n, p.Lates / n, (unsigned long long)p.Shaders, (unsigned long long)p.Psos);
                if (p.VideoSurfaceBinds || p.VideoCPUUploads)
                    LOGR("perf: video %llu GPU surface binds, %llu CPU texture uploads", (unsigned long long)p.VideoSurfaceBinds, (unsigned long long)p.VideoCPUUploads);
                s_Perf = Perf{};
                s_PerfStart = PerfClock::now();
                s_PerfFrames = 0;
            }
        }

        void D3D12Backend::Present(const Surface& front)
        {
            PerfScope perf_present{ s_Perf.Present };
            if (m_Cap)
            {
                finishCapture(front);
            }
            else if ((g_capture.exchange(false) || [](uint64_t frame)
            {
                static const uint64_t s_Requested = []
                {
                    const char* value = std::getenv("BLACK_CAPTURE_FRAME");
                    return value ? std::strtoull(value, nullptr, 10) : 0ull;
                }();
                return s_Requested && frame == s_Requested;
            }(m_Presents)) &&
                     captureOn())
            {
                startCapture();
            }
            updateHDRDisplay();
            resizeSwap();
            Target* t = ensureTarget(front, false);
            if (t && latchCPUWrite(*t))
                uploadTarget(*t, front);
            if (t)
                resolve(*t);
            if (m_RampDirty)
                uploadGammaRamp();
            Transition(m_Lut.Get(), m_LutState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

            uint32_t bi = m_Swap->GetCurrentBackBufferIndex();
            if (m_PauseActive)
                t = &m_PauseOutput;
            drawFrame(t, bi);
            submit(false);
            m_PresentFence[m_Presents % (s_Frames + 1)].store(m_FenceValue);
            bool vsync = app::Get().vsync;
            auto perf_swap = PerfClock::now();
            m_Swap->Present(vsync ? 1 : 0, !vsync && m_Tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
            s_Perf.Swap += perfMs(perf_swap);

            m_Presents++;
            m_PresentsSeen.store(m_Presents);
            m_Frame++;
            releaseOldTextures();
            resetFrame();
            countFPS();
            if (diag::Perf())
                logPerf();
            applySettings();
        }

        void D3D12Backend::applySettings()
        {
            auto surfaces = mods::service<blackout::VideoSurfaceProvider>(blackout::VideoSurfaceService);
            if (surfaces != m_VideoSurfaces)
            {
                m_VideoSerial = 0;
                if (surfaces)
                    surfaces->SetDevice(m_Dev.Get());
                m_VideoSurfaces = std::move(surfaces);
            }
            auto video = mods::service<blackout::VideoTexture>(blackout::VideoTextureService);
            if (m_VideoTexture.Res && (video != m_VideoProvider || m_Presents - m_LastVideoPresent > 3))
            {
                Release(std::move(m_VideoTexture.Res));
                m_VideoSerial = 0;
            }
            m_VideoProvider = std::move(video);
            float want = app::RenderScale(m_GuestH);
            bool remake = m_Ext && m_Ext->Settings();
            readLayerSampling();
            m_RasterSampling = mods::service<blackout::RasterSampling>(blackout::RasterSamplingService);
            uint32_t msaa = m_RasterSampling ? m_RasterSampling->sceneSamples() : 0;
            if (std::fabs(want - m_Scale) > 1e-4f || remake || msaa != m_MSAASet)
            {
                Flush();
                for (auto& [target, storage] : m_PresentationSurfaces)
                    releaseAlternate(storage);
                m_PresentationSurfaces.clear();
                for (auto& [key, tg] : m_Targets) (tg.depth ? m_FreeDSV : m_FreeRTV).push_back(tg.view);
                m_Targets.clear();
                m_Scale = want;
                if (msaa != m_MSAASet)
                {
                    m_MSAASet = msaa;
                    m_MSAA = samples(m_MSAASet);
                }
                if (m_Ext)
                    m_Ext->Reset(*this);
                m_BoundRt = m_BoundDs = nullptr;
            }
        }

        // the target resolved, then shrunk with o when it is not guest sized BGRA; res null on failure
        D3D12Backend::CopySource D3D12Backend::prepareCopySource(Target& t, const ShrinkOptions& o)
        {
            resolve(t);
            D3D12_RESOURCE_STATES* st;
            CopySource out{ flat(t, st), nullptr };
            if (!out.Res)
                return out;
            if (t.w != t.gw || t.h != t.gh || t.fmt != s_BGRA)
            {
                out.Down = shrink(out.Res, *st, t.fmt, t.gw, t.gh, o);
                out.Res = out.Down.Get();
            }
            else
            {
                Transition(out.Res, *st, D3D12_RESOURCE_STATE_COPY_SOURCE);
            }
            return out;
        }

        // the CPU reads a surface the GPU drew: bring the pixels back
        void D3D12Backend::Sync(uint32_t data, uint32_t)
        {
            auto it = m_Targets.find(targetMapKey(data, false));
            if (it == m_Targets.end() || !it->second.drawn)
                return;
            PerfScope perf_sync{ s_Perf.Sync };
            s_Perf.Syncs++;
            if (diag::Perf())
            {
                LOG_FIRST(16, "perf: read-back of %08X (%ux%u guest, %ux%u host)", data, it->second.gw, it->second.gh, it->second.w, it->second.h);
            }
            Target& t = it->second;
            // src.down, when there is one, stays alive until readBack is done
            CopySource src = prepareCopySource(t, {});
            if (!src.Res)
                return;
            std::vector<uint8_t> px;
            if (!readBack(src.Res, t.gw, t.gh, px))
                return;
            // color targets are 32 bit linear in guest memory, the pitch rounds to 64 bytes
            uint32_t pitch = guestPitch(t.gw);
            uint8_t* guest = static_cast<uint8_t*>(kernel::HostPtr(data));
            for (uint32_t y = 0; y < t.gh; y++) std::memcpy(guest + size_t(y) * pitch, &px[size_t(y) * t.gw * 4], t.gw * 4);
            t.read = std::move(px);
            t.drawn = false;
            t.sig = memSig(t.data, t.bytes);
        }

        // A NOOVERWRITE lock: the console reads whatever the GPU has finished, so a surface locked every frame gets the newest
        // finished copy (a frame or two old) and the CPU never waits on the GPU; one locked now and then still waits in Sync
        void D3D12Backend::SyncLate(uint32_t data)
        {
            if (!DeliverLate(data))
                Sync(data, 0);
            RecordLate(data);
        }

        bool D3D12Backend::DeliverLate(uint32_t data)
        {
            std::lock_guard lock(m_LateLock);
            auto it = m_Late.find(data);
            if (it == m_Late.end())
                return false;
            Late& l = it->second;
            uint64_t done = m_Fence->GetCompletedValue();
            uint64_t now = m_PresentsSeen.load();
            int best = -1;
            for (int i = 0; i < s_Frames; i++)
            {
                bool finished = l.Fence[i] && l.Fence[i] <= done;
                bool recent = now - l.Frame[i] <= uint64_t(s_Frames) + 1;
                bool newest = best < 0 || l.Fence[i] > l.Fence[best];
                if (finished && recent && newest)
                    best = i;
            }
            if (best < 0)
            {
                if (diag::Perf())
                {
                    LOG_FIRST(16, "perf: late %08X nothing finished: done %llu now %llu, slots %llu/%llu %llu/%llu %llu/%llu", data, (unsigned long long)done, (unsigned long long)now, (unsigned long long)l.Fence[0], (unsigned long long)l.Frame[0], (unsigned long long)l.Fence[1], (unsigned long long)l.Frame[1], (unsigned long long)l.Fence[2], (unsigned long long)l.Frame[2]);
                }
                return false;
            }
            if (l.Fence[best] > l.Delivered)
            {
                uint8_t* p = nullptr;
                // the last row is not padded to the pitch: a range to the end of the pitch fails to map
                D3D12_RANGE rr{ 0, size_t(l.RowPitch) * (l.Gh - 1) + l.Gw * 4 };
                if (FAILED(l.Rb[best]->Map(0, &rr, reinterpret_cast<void**>(&p))))
                    return false;
                uint32_t pitch = guestPitch(l.Gw);
                uint8_t* dst = static_cast<uint8_t*>(kernel::HostPtr(data));
                for (uint32_t y = 0; y < l.Gh; y++) std::memcpy(dst + size_t(y) * pitch, p + size_t(y) * l.RowPitch, l.Gw * 4);
                D3D12_RANGE none{ 0, 0 };
                l.Rb[best]->Unmap(0, &none);
                l.Delivered = l.Fence[best];
            }
            return true;
        }

        // a slot set for another size: its buffers go with the frame
        void D3D12Backend::resetLate(Late& l, const Target& t)
        {
            auto& garbage = currentFrame().Garbage;
            for (auto& r : l.Rb)
            {
                if (r)
                    garbage.push_back(r);
            }
            if (l.Down)
                garbage.push_back(l.Down);
            l = Late{};
            l.Gw = t.gw;
            l.Gh = t.gh;
        }

        // the target as a guest sized BGRA copy source, shrunk into l.down when it is not one already
        ID3D12Resource* D3D12Backend::prepareLateSource(Target& t, Late& l)
        {
            ShrinkOptions reuse{ .Into = l.Down.Get(), .IntoState = l.DownState };
            CopySource src = prepareCopySource(t, reuse);
            if (src.Down)
            {
                l.Down = src.Down;
                l.DownState = D3D12_RESOURCE_STATE_COPY_SOURCE;
            }
            return src.Res;
        }

        // src into the readback buffer of the slot, made on first use
        void D3D12Backend::recordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src)
        {
            D3D12_RESOURCE_DESC rd = src->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
            UINT rows;
            UINT64 row_size;
            UINT64 bytes;
            m_Dev->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_size, &bytes);
            if (!l.Rb[slot])
            {
                D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_READBACK };
                D3D12_RESOURCE_DESC bd = bufferDesc(bytes);
                if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&l.Rb[slot]))))
                {
                    return;
                }
            }
            D3D12_TEXTURE_COPY_LOCATION dl{ l.Rb[slot].Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
            dl.PlacedFootprint = fp;
            D3D12_TEXTURE_COPY_LOCATION sl{ src, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
            m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
            l.RowPitch = fp.Footprint.RowPitch;
            l.Fence[slot] = m_FenceValue + 1; // the next submit carries it
            l.Frame[slot] = m_Presents;
            l.Next = (slot + 1) % s_Frames;
        }

        void D3D12Backend::RecordLate(uint32_t data)
        {
            auto it = m_Targets.find(targetMapKey(data, false));
            if (it == m_Targets.end())
                return;
            Target& t = it->second;
            PerfScope perf_sync{ s_Perf.Sync };
            s_Perf.Lates++;
            // what DeliverLate or Sync left in guest memory is no CPU write to upload back
            t.sig = memSig(t.data, t.bytes);
            t.read.clear();
            std::lock_guard lock(m_LateLock);
            Late& l = m_Late[data];
            if (l.Gw != t.gw || l.Gh != t.gh)
            {
                if (diag::Perf())
                    LOG_FIRST(16, "perf: late %08X ring reset, %ux%u -> %ux%u", data, l.Gw, l.Gh, t.gw, t.gh);
                resetLate(l, t);
            }
            // a copy for a later lock, unless the GPU is a whole ring behind
            uint32_t slot = l.Next;
            if (l.Fence[slot] > m_Fence->GetCompletedValue())
                return;
            ID3D12Resource* src = prepareLateSource(t, l);
            if (!src)
                return;
            recordLateCopy(l, slot, src);
        }

        // filters src into a new w x h target, left as a copy source
        ComPtr<ID3D12Resource> D3D12Backend::shrink(ID3D12Resource* src, D3D12_RESOURCE_STATES& st, DXGI_FORMAT fmt, uint32_t w, uint32_t h, const ShrinkOptions& o)
        {
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
            D3D12_RESOURCE_DESC td = texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, w, h);
            td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE cv{};
            cv.Format = td.Format;
            ComPtr<ID3D12Resource> down = o.Into;
            D3D12_RESOURCE_STATES down_state = o.Into ? o.IntoState : D3D12_RESOURCE_STATE_RENDER_TARGET;
            s_Perf.Shrinks++;
            if (m_FreeRTV.empty())
                return nullptr;
            if (down)
            {
                Transition(down.Get(), down_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            }
            else if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, IID_PPV_ARGS(&down))))
            {
                return nullptr;
            }
            // borrows the next free view without taking it, only for this recording
            D3D12_CPU_DESCRIPTOR_HANDLE rh = cpu(m_RTVHeap.Get(), m_FreeRTV.back(), m_RTVInc);
            m_Dev->CreateRenderTargetView(down.Get(), nullptr, rh);
            Transition(src, st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            setBlitTarget(rh, w, h);
            float uv[4] = { 0, 0, 1, 1 };
            blit(src, fmt, uv, { .Alpha = true, .Taps = o.Taps, .Mul = o.Mul });
            Transition(down.Get(), down_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            return down;
        }

        // a BGRA copy source to the CPU, rows packed; waits for the GPU
        bool D3D12Backend::readBack(ID3D12Resource* res, uint32_t w, uint32_t h, std::vector<uint8_t>& out)
        {
            D3D12_RESOURCE_DESC rd = res->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
            UINT rows;
            UINT64 row_size;
            UINT64 bytes;
            m_Dev->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_size, &bytes);
            ComPtr<ID3D12Resource> rb;
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_READBACK };
            D3D12_RESOURCE_DESC bd = bufferDesc(bytes);
            if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb))))
            {
                return false;
            }
            D3D12_TEXTURE_COPY_LOCATION dl{ rb.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
            dl.PlacedFootprint = fp;
            D3D12_TEXTURE_COPY_LOCATION sl{ res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
            m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
            Flush();
            uint8_t* p = nullptr;
            rb->Map(0, nullptr, reinterpret_cast<void**>(&p));
            out.resize(size_t(w) * h * 4);
            for (uint32_t y = 0; y < h; y++) std::memcpy(&out[size_t(y) * w * 4], p + size_t(y) * fp.Footprint.RowPitch, w * 4);
            rb->Unmap(0, nullptr);
            return true;
        }

        // BMP file and info header: byte offsets of the fields capSave writes
        constexpr int s_BmpHeaderBytes = 54;
        constexpr int s_BmpFileSize = 2;
        constexpr int s_BmpPixelOffset = 10;
        constexpr int s_BmpInfoSize = 14;
        constexpr int s_BmpWidth = 18;
        constexpr int s_BmpHeight = 22; // negative: rows top down
        constexpr int s_BmpPlanes = 26;
        constexpr int s_BmpBitCount = 28;
        constexpr int s_BmpImageSize = 34;
        constexpr uint32_t s_BmpInfoBytes = 40;

        void D3D12Backend::capSave(const CapImage& img, const char* name)
        {
            ComPtr<ID3D12Resource> down = shrink(img.Res, *img.State, img.Fmt, img.W, img.H, { .Mul = img.Mul });
            std::vector<uint8_t> px;
            if (!down || !readBack(down.Get(), img.W, img.H, px))
                return;
            FILE* f = _wfopen((m_CapDir / (std::string(name) + ".bmp")).c_str(), L"wb");
            if (!f)
                return;
            uint8_t hd[s_BmpHeaderBytes] = { 'B', 'M' }; // BITMAPFILEHEADER and BITMAPINFOHEADER, top down 32 bit
            auto put = [&](int o, uint32_t v)
            {
                std::memcpy(hd + o, &v, 4);
            };
            put(s_BmpFileSize, s_BmpHeaderBytes + uint32_t(px.size()));
            put(s_BmpPixelOffset, s_BmpHeaderBytes);
            put(s_BmpInfoSize, s_BmpInfoBytes);
            put(s_BmpWidth, img.W);
            put(s_BmpHeight, uint32_t(-int32_t(img.H)));
            hd[s_BmpPlanes] = 1;
            hd[s_BmpBitCount] = 32;
            put(s_BmpImageSize, uint32_t(px.size()));
            fwrite(hd, 1, s_BmpHeaderBytes, f);
            fwrite(px.data(), 1, px.size(), f);
            fclose(f);
        }

        void D3D12Backend::capSave(Target& t, const char* name, float mul)
        {
            D3D12_RESOURCE_STATES* st;
            ID3D12Resource* r = flat(t, st);
            if (!r)
                return;
            DXGI_FORMAT fmt = t.depth ? sceneDepthSRVFormat() : t.fmt;
            capSave({ .Res = r, .State = st, .Fmt = fmt, .W = t.gw, .H = t.gh, .Mul = mul }, name);
        }

        // the frame moves to another target: save the one it leaves
        void D3D12Backend::capStep(const Surface& rt)
        {
            uint32_t d = rt.header ? mem::VirtualFromPhysical(rt.data) : 0;
            if (d == m_CapRt)
                return;
            auto it = m_Targets.find(targetMapKey(m_CapRt, false));
            if (m_CapRt && it != m_Targets.end())
            {
                char name[32];
                snprintf(name, sizeof(name), "%04u_%08X", m_CapI, m_CapRt);
                capSave(it->second, name, it->second.range);
            }
            auto z = m_Targets.find(targetMapKey(m_CapRt, true));
            if (m_CapRt && z != m_Targets.end())
            {
                char name[32];
                snprintf(name, sizeof(name), "%04u_%08X_z", m_CapI, m_CapRt);
                capSave(z->second, name, 1);
            }
            m_CapRt = d;
        }

        void D3D12Backend::Capture(Target& t, const char* tag, float mul)
        {
            if (!m_Cap)
                return;
            char name[32];
            snprintf(name, sizeof(name), "%04u_%s_%08X", m_CapI, tag, t.data);
            capSave(t, name, mul);
        }

        void D3D12Backend::SetGamma(const uint8_t* ramp)
        {
            std::memcpy(m_Ramp, ramp, sizeof(m_Ramp));
            m_RampDirty = true;
        }

        // the slot is not reused before the caller's wait: the title runs at most one present ahead
        void D3D12Backend::WaitGpuFrame(uint64_t n)
        {
            uint64_t fence = m_PresentFence[n % (s_Frames + 1)].load();
            if (fence > m_Fence->GetCompletedValue())
                m_Fence->SetEventOnCompletion(fence, nullptr);
        }

        D3D12Backend* s_D3D12 = nullptr;

    } // namespace

    std::unique_ptr<Backend> CreateBackend()
    {
        auto backend = std::make_unique<D3D12Backend>();
        s_D3D12 = backend.get();
        return backend;
    }

    void waitGPUFrame(uint64_t n)
    {
        if (s_D3D12)
            s_D3D12->WaitGpuFrame(n);
    }

} // namespace gpu
