#include <blackout/VideoTexture.hpp>
#include <span>
#include <blackout/RasterShaders.hpp>
// The title's Direct3D 8 calls drawn with Direct3D 12
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef BLACK_ENABLE_FSR
#include "d3d/FSRUpscaler.hpp"
#include "d3d/temporal_camera.h"
#include "d3d/temporal_inputs.h"
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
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

#include <imgui.h>
#include <backends/imgui_impl_dx12.h>
#include <backends/imgui_impl_win32.h>

#include "mods/lifecycle/ModManager.hpp"
#include "app/app.h"
#include "common/aspect.h"
#include "common/options.h"
#include "common/prompt_art.h"
#include "core/diag.h"
#include "core/log.h"
#include "d3d/occlusion.h"
#include "d3d/particle_lights.h"
#include "d3d/shadow_map.h"
#include "d3d/map_textures.h"
#include "d3d/map_light.h"
#include "d3d/shader_compat.h"
#include "d3d/HDTextureMap.hpp"
#include "d3d/texture_pack_alpha.h"
#ifdef BLACK_ENABLE_DXR
#include "d3d/providers/RayProvider.hpp"
#include "d3d/map_light.h"
#include "d3d/map_additive.h"
#endif
#include "d3d/smaa_shader.h"
#include "d3d/smaa_textures.h"
#include "gpu/backend.h"
#include "gpu/ext.h"
#include "gpu/shaders.h"
#include "gpu/texture.h"
#include "gpu/texturedumper.h"
#include "gpu/vertex.h"
#include "kernel/kernel.h"

using Microsoft::WRL::ComPtr;

namespace gpu {

namespace {

// Startup-only A/B option: retain the original projection and stencil semantics.
bool FloatSceneDepth() {
    static const bool enabled=[] {
        const char* value=std::getenv("BLACK_DEPTH32");
        const bool on=value && std::strcmp(value,"0")!=0;
        LOGR("Scene depth: %s",on?"D32_FLOAT_S8X24 (BLACK_DEPTH32)":"D24_UNORM_S8");
        return on;
    }();
    return enabled;
}
DXGI_FORMAT SceneDepthResourceFormat() { return FloatSceneDepth()?DXGI_FORMAT_R32G8X24_TYPELESS:DXGI_FORMAT_R24G8_TYPELESS; }
DXGI_FORMAT SceneDepthDsvFormat() { return FloatSceneDepth()?DXGI_FORMAT_D32_FLOAT_S8X24_UINT:DXGI_FORMAT_D24_UNORM_S8_UINT; }
DXGI_FORMAT SceneDepthSrvFormat() { return FloatSceneDepth()?DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:DXGI_FORMAT_R24_UNORM_X8_TYPELESS; }
DXGI_FORMAT SceneStencilSrvFormat() { return FloatSceneDepth()?DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:DXGI_FORMAT_X24_TYPELESS_G8_UINT; }

constexpr int kFrames = 3;
constexpr uint64_t kUploadSize = 64ull << 20;
constexpr uint32_t kSrvCount = 3 * 32768;
constexpr uint32_t kSamplerCount = 2048;
constexpr uint32_t kRtvCount = 1024;
constexpr uint32_t kDsvCount = 256;
constexpr DXGI_FORMAT kBgra = DXGI_FORMAT_B8G8R8A8_UNORM;
// HDR10 output: back buffers in PQ over BT.2020; SDR white and peak in nits when Windows can't tell
constexpr DXGI_FORMAT kHdr10Format = DXGI_FORMAT_R10G10B10A2_UNORM;
constexpr DXGI_FORMAT kOutFrameFormat = DXGI_FORMAT_R16G16B16A16_UNORM;  // the frame before PQ
constexpr int kOutFrame = 0;
constexpr int kOutPanel = 1;
constexpr int kOutTargets = 2;
constexpr float kDefaultPaperNits = 200.0f;
constexpr float kDefaultPeakNits = 1000.0f;
constexpr float kMaxPeakNits = 4000.0f;  // brighter is a display without calibration reporting PQ's 10000
constexpr float kSdrWhiteUnit = 0.08f;  // Windows' SDR white level: 1000 is 80 nits

// perf diagnostic: where a frame's time goes, logged once a second with diag::Perf
using PerfClock = std::chrono::steady_clock;
double PerfMs(PerfClock::time_point t) {
    return std::chrono::duration<double, std::milli>(PerfClock::now() - t).count();
}
struct Perf {
    // milliseconds
    double draw = 0;
    double assemble = 0;
    double bind = 0;
    double sig = 0;
    double texup = 0;
    double compile = 0;
    double clear = 0;
    double copy = 0;
    double present = 0;
    double wait = 0;
    double swap = 0;
    double sync = 0;
    // counts and bytes
    uint64_t draws = 0;
    uint64_t verts = 0;
    uint64_t upload = 0;
    uint64_t overflow = 0;
    uint64_t sigs = 0;
    uint64_t sig_bytes = 0;
    uint64_t texups = 0;
    uint64_t texup_bytes = 0;
    uint64_t newtex = 0;
    uint64_t targets = 0;
    uint64_t rtups = 0;
    uint64_t shrinks = 0;
    uint64_t syncs = 0;
    uint64_t psos = 0;
    uint64_t shaders = 0;
    uint64_t raw = 0;
    uint64_t lates = 0;
};
Perf g_perf;
struct PerfScope {
    double& acc;
    PerfClock::time_point t = PerfClock::now();
    ~PerfScope() { acc += PerfMs(t); }
};

// F3 captures only with diag::CaptureDir set
bool CaptureOn() {
    if (diag::CaptureDir().empty()) LOG_FIRST(1, "capture: set XBE_CAPTURE_DIR");
    return !diag::CaptureDir().empty();
}

const char* kBlitHlsl = R"(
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
const char* kHdrHlsl = R"(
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

const char* kSmaaConfig = R"(
cbuffer P : register(b1) { float4 metrics; };
#define SMAA_RT_METRICS metrics
#define SMAA_CUSTOM_SL
#define SMAA_THRESHOLD 0.05
#define SMAA_MAX_SEARCH_STEPS 16
#define SMAA_MAX_SEARCH_STEPS_DIAG 8
#define SMAA_CORNER_ROUNDING 25
SamplerState LinearSampler : register(s0);
SamplerState PointSampler : register(s1);
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(LinearSampler, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(PointSampler, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(LinearSampler, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(LinearSampler, coord)
#define SMAASamplePoint(tex, coord) tex.Sample(PointSampler, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(LinearSampler, coord, offset)
#define SMAAGather(tex, coord) tex.Gather(LinearSampler, coord, 0)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
)";

// after kSmaaHlsl: edges from the frame's luma, blend weights from edges, area and search, then the frame blended
const char* kSmaaPasses = R"(
Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2);
struct SmaaEdgeV { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 o[3] : TEXCOORD1; };
struct SmaaWeightV { float4 p : SV_Position; float2 uv : TEXCOORD0; float2 pix : TEXCOORD1; float4 o[3] : TEXCOORD2; };
struct SmaaBlendV { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 o : TEXCOORD1; };
float4 corner(uint id, out float2 uv) {
    uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
SmaaEdgeV vs_edges(uint id : SV_VertexID) {
    SmaaEdgeV o;
    o.p = corner(id, o.uv);
    SMAAEdgeDetectionVS(o.uv, o.o);
    return o;
}
SmaaWeightV vs_weights(uint id : SV_VertexID) {
    SmaaWeightV o;
    o.p = corner(id, o.uv);
    SMAABlendingWeightCalculationVS(o.uv, o.pix, o.o);
    return o;
}
SmaaBlendV vs_blend(uint id : SV_VertexID) {
    SmaaBlendV o;
    o.p = corner(id, o.uv);
    SMAANeighborhoodBlendingVS(o.uv, o.o);
    return o;
}
float4 smaa_edges(SmaaEdgeV i) : SV_Target { return float4(SMAALumaEdgeDetectionPS(i.uv, i.o, tex0), 0, 0); }
float4 smaa_weights(SmaaWeightV i) : SV_Target { return SMAABlendingWeightCalculationPS(i.uv, i.pix, i.o, tex0, tex1, tex2, 0); }
float4 smaa_blend(SmaaBlendV i) : SV_Target { return SMAANeighborhoodBlendingPS(i.uv, i.o, tex0, tex1); }
)";
constexpr int kSmaaTargets = 3;

// the output showing monitor mon, false when no adapter has it
bool FindOutput(IDXGIFactory4* factory, HMONITOR mon, DXGI_OUTPUT_DESC1& desc) {
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++) {
            ComPtr<IDXGIOutput6> output6;
            if (FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc))) continue;
            if (desc.Monitor == mon) return true;
        }
    }
    return false;
}

// Windows' SDR content brightness on monitor mon, in nits
float SdrWhiteNits(HMONITOR mon) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    if (!GetMonitorInfoW(mon, &info)) return kDefaultPaperNits;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) {
        return kDefaultPaperNits;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    LONG queried = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(),
                                      nullptr);
    if (queried != ERROR_SUCCESS) return kDefaultPaperNits;
    for (UINT32 i = 0; i < path_count; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
        if (std::wcscmp(source.viewGdiDeviceName, info.szDevice) != 0) continue;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        white.header.size = sizeof(white);
        white.header.adapterId = paths[i].targetInfo.adapterId;
        white.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS) break;
        return float(white.SDRWhiteLevel) * kSdrWhiteUnit;
    }
    return kDefaultPaperNits;
}

const char* kDepthHlsl = R"(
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

// from the scene's depth: occlusion pass, then a blur across and one down that multiplies it into the colour.
// The sky is far: a pixel's samples there span less than one pixel and it stays lit
const char* kAoHlsl = R"(
cbuffer A : register(b1) { float4 proj; float4 zp; float4 vp; float4 opt; float4 fog; float4 fogcolor; float4 fxlight; float4 fxcolor; float4 fxsettings; float4 fxstrength; float4 shadowrows[6]; float4 shadowconfig; float4 shadowtuning; float4 effectquality; float4 bouncedirections[16]; float4 local_settings; float4 local_position[8]; float4 local_color[8]; float4 local_direction[8]; float4 local_shape[8]; float4 volume_size; };
// stencil bit 7: a blended or alpha tested surface wrote the depth last, it counts as the far plane like the sky
#ifdef MS
Texture2DMS<float> depth : register(t0);
Texture2DMS<uint2> stencil : register(t2);
float Raw(int2 p) { return stencil.Load(p, 0).g & 0x80 ? 1 : depth.Load(p, 0); }
#else
Texture2D<float> depth : register(t0);
Texture2D<uint2> stencil : register(t2);
float Raw(int2 p) { return stencil.Load(int3(p, 0)).g & 0x80 ? 1 : depth.Load(int3(p, 0)); }
#endif
Texture2D<float2> ao : register(t1);
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}
// view space position of a pixel. proj: 1 / scale xy, centre xy; zp: z = x / (depth - y); vp: viewport in pixels
float3 View(float2 px) {
    int2 p = clamp(int2(px), int2(vp.xy), int2(vp.xy + vp.zw) - 1);
    float z = zp.x / (Raw(p) - zp.y);
    float2 ndc = (p + 0.5 - vp.xy - zp.zw) / vp.zw * float2(2, -2) + float2(-1, 1);
    return float3((ndc - proj.zw) * proj.xy * z, z);
}
// normal from the nearer neighbour each way: no bend over depth edges
float3 Normal(float2 pos, float3 c) {
    float3 l = View(pos - float2(1, 0));
    float3 r = View(pos + float2(1, 0));
    float3 u = View(pos - float2(0, 1));
    float3 d = View(pos + float2(0, 1));
    float3 dx = abs(r.z - c.z) < abs(c.z - l.z) ? r - c : c - l;
    float3 dy = abs(d.z - c.z) < abs(c.z - u.z) ? d - c : c - u;
    return normalize(cross(dx, dy));
}
static const float kDither[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
// opt: world radius, most pixels it may span; out: occlusion, view z
float2 occlusion(float4 pos : SV_Position) : SV_Target {
    float3 c = View(pos.xy);
    float2 rad = opt.x * 0.5 * vp.zw / (proj.xy * c.z);
    float span = max(rad.x, rad.y);
    if (span < 1) return float2(1, c.z);
    float3 n = Normal(pos.xy, c);
    float k = min(1, opt.y / span);
    float R = opt.x * k;
    int2 cell = int2(pos.xy) & 3;
    float turn = kDither[cell.y * 4 + cell.x] * (6.2831853 / 16);
    float a = 0;
    for (int i = 0; i < 16; i++) {
        float f = (i + 0.5) / 16;
        float t = i * 2.3999632 + turn;
        float3 v = (View(pos.xy + float2(cos(t), sin(t)) * rad * (k * f)) - c) / R;
        float vv = dot(v, v);
        float w = max(1 - vv, 0);
        a += w * w * w * max((dot(v, n) - 0.05) / (vv + 0.01), 0);
    }
    return float2(max(1 - a * 0.25, 0), c.z);
}
static const float kHalfPi = 1.5707963;
// GTAO (Jimenez 2016) at XeGTAO's high preset: 3 slices, 3 steps a side, squared step spread, falloff over the outer
// 61.5% of the radius, power 2.2. Per slice the highest horizon each side, the visible arc between integrated against
// the normal projected into the slice
float2 gtao(float4 pos : SV_Position) : SV_Target {
    float3 c = View(pos.xy);
    float2 rad = opt.x * 0.5 * vp.zw / (proj.xy * c.z);
    float span = max(rad.x, rad.y);
    if (span < 1) return float2(1, c.z);
    float3 n = Normal(pos.xy, c);
    float3 v = normalize(-c);
    float k = min(1, opt.y / span);
    float R = opt.x * k;
    int2 cell = int2(pos.xy) & 3;
    float slice_noise = kDither[cell.y * 4 + cell.x] / 16;
    float step_noise = kDither[cell.x * 4 + cell.y] / 16;
    float vis = 0;
    for (int s = 0; s < 3; s++) {
        float phi = (s + slice_noise) * (kHalfPi * 2 / 3);
        float3 dir = float3(cos(phi), sin(phi), 0);
        // in pixels; screen y runs down, view y up
        float2 omega = float2(dir.x, -dir.y) * rad * k;
        float3 ortho = dir - dot(dir, v) * v;
        float3 axis = normalize(cross(ortho, v));
        float3 pn = n - axis * dot(n, axis);
        float pn_len = max(length(pn), 1e-4);
        float cos_n = saturate(dot(pn, v) / pn_len);
        float an = sign(dot(ortho, pn)) * acos(cos_n);
        // x: the +omega side, y: the -omega side; lowest is flat along the slice's tangent
        float2 low = float2(cos(an + kHalfPi), cos(an - kHalfPi));
        float2 hc = low;
        for (int j = 0; j < 3; j++) {
            float f = (j + step_noise) / 3;
            // at least 1.3 pixels out, off the centre pixel
            float2 off = omega * (f * f + 1.3 / length(omega));
            float3 d0 = View(pos.xy + off) - c;
            float3 d1 = View(pos.xy - off) - c;
            float2 len = max(float2(length(d0), length(d1)), 1e-4);
            float2 w = saturate((R - len) / (R * 0.615));
            float2 sc = float2(dot(d0, v), dot(d1, v)) / len;
            hc = max(hc, lerp(low, sc, w));
        }
        float h0 = an + clamp(-acos(hc.y) - an, -kHalfPi, kHalfPi);
        float h1 = an + clamp(acos(hc.x) - an, -kHalfPi, kHalfPi);
        float sin_n = sin(an);
        float arc0 = (cos_n + 2 * h0 * sin_n - cos(2 * h0 - an)) / 4;
        float arc1 = (cos_n + 2 * h1 * sin_n - cos(2 * h1 - an)) / 4;
        vis += pn_len * (arc0 + arc1);
    }
    return float2(pow(saturate(vis / 3), 2.2), c.z);
}
// opt.zw: step; 5 taps average the 4 pixel dither, depth edges left out
float Smooth(float2 pos, out float z) {
    int2 p = int2(pos);
    int2 lo = int2(vp.xy);
    int2 hi = int2(vp.xy + vp.zw) - 1;
    z = ao.Load(int3(p, 0)).y;
    float sum = 0;
    float n = 0;
    for (int i = -2; i <= 2; i++) {
        float2 s = ao.Load(int3(clamp(p + i * int2(opt.zw), lo, hi), 0));
        float w = (abs(i) == 2 ? 0.5 : 1) * saturate(2 - abs(s.y - z) / (z * 0.02));
        sum += s.x * w;
        n += w;
    }
    return sum / n;
}
float2 occlusion_blur(float4 pos : SV_Position) : SV_Target {
    float z;
    float a = Smooth(pos.xy, z);
    return float2(a, z);
}
// the fog is already drawn: only the scene share under it is occluded, blended as colour * a + rgb
float4 occlusion_apply(float4 pos : SV_Position) : SV_Target {
    float z;
    float a = Smooth(pos.xy, z);
    a = saturate(1-(1-a)*fxsettings.y);
    float fogged = min(saturate(fog.x * z + fog.y), fog.z);
    return float4(fogcolor.rgb * fogged * (1 - a), a);
}
)";
constexpr int kAoTargets = 2;
constexpr int kAoConstants = 276;  // kAoHlsl's b1
constexpr DXGI_FORMAT kAoFormat = DXGI_FORMAT_R16G16_FLOAT;
constexpr float kAoRadius = 0.8f;    // world units, the engine's are metres
constexpr float kAoMaxSpan = 0.15f;  // of the view's height, the most one pixel's samples may cover

// the viewport in target pixels
D3D12_RECT ViewRect(const Viewport& v, const Target& t) {
    float sc = float(t.w) / t.gw;
    D3D12_RECT r;
    r.left = std::clamp<LONG>(LONG(v.x * sc), 0, t.w);
    r.top = std::clamp<LONG>(LONG(v.y * sc), 0, t.h);
    r.right = std::clamp<LONG>(LONG((v.x + v.w) * sc), 0, t.w);
    r.bottom = std::clamp<LONG>(LONG((v.y + v.h) * sc), 0, t.h);
    return r;
}

// b1 of kAoHlsl: proj, zp with the viewport's depth range, vp, opt (its step written per pass), fog, fog colour
void OcclusionConstants(const Viewport& v, const D3D12_RECT& r, const float p[4 * kOcclusionRects],
                        float c[kAoConstants]) {
    float zr = v.max_z - v.min_z;
    float w = float(r.right - r.left);
    float h = float(r.bottom - r.top);
    const float out[kAoConstants] = {p[0], p[1], p[2], p[3], p[4] * zr, v.min_z + p[5] * zr, 0, 0,
                                     float(r.left), float(r.top), w, h, kAoRadius, kAoMaxSpan * h, 0, 0,
                                     p[8], p[9], p[10], 0, p[12], p[13], p[14], 0};
    std::memcpy(c, out, sizeof(out));
    c[12] *= std::clamp(game::Opt().ao_radius, 25u, 300u) / 100.f;
    c[33] = std::min(game::Opt().ao_strength, 200u) / 100.f;
}

// dst = dst * src.a + src; the alpha the game's blends read stays
void OcclusionBlend(D3D12_RENDER_TARGET_BLEND_DESC& b) {
    b.BlendEnable = TRUE;
    b.SrcBlend = D3D12_BLEND_ONE;
    b.SrcBlendAlpha = D3D12_BLEND_ZERO;
    b.DestBlend = D3D12_BLEND_SRC_ALPHA;
    b.DestBlendAlpha = D3D12_BLEND_ONE;
    b.BlendOp = D3D12_BLEND_OP_ADD;
    b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
}

float Bits(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

void Color(uint32_t argb, float* o) {
    o[0] = ((argb >> 16) & 255) / 255.0f;
    o[1] = ((argb >> 8) & 255) / 255.0f;
    o[2] = (argb & 255) / 255.0f;
    o[3] = (argb >> 24) / 255.0f;
}

D3D12_BLEND Blend(uint32_t v, bool alpha) {
    switch (v) {
        case 0: return D3D12_BLEND_ZERO;
        case 1: return D3D12_BLEND_ONE;
        case 0x300: return alpha ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_SRC_COLOR;
        case 0x301: return alpha ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_INV_SRC_COLOR;
        case 0x302: return D3D12_BLEND_SRC_ALPHA;
        case 0x303: return D3D12_BLEND_INV_SRC_ALPHA;
        case 0x304: return D3D12_BLEND_DEST_ALPHA;
        case 0x305: return D3D12_BLEND_INV_DEST_ALPHA;
        case 0x306: return alpha ? D3D12_BLEND_DEST_ALPHA : D3D12_BLEND_DEST_COLOR;
        case 0x307: return alpha ? D3D12_BLEND_INV_DEST_ALPHA : D3D12_BLEND_INV_DEST_COLOR;
        case 0x308: return D3D12_BLEND_SRC_ALPHA_SAT;
        case 0x8001: case 0x8003: return D3D12_BLEND_BLEND_FACTOR;
        case 0x8002: case 0x8004: return D3D12_BLEND_INV_BLEND_FACTOR;
        default: return D3D12_BLEND_ONE;
    }
}

D3D12_BLEND_OP BlendOp(uint32_t v) {
    switch (v) {
        case 0x800A: return D3D12_BLEND_OP_SUBTRACT;
        case 0x800B: return D3D12_BLEND_OP_REV_SUBTRACT;
        case 0x8007: return D3D12_BLEND_OP_MIN;
        case 0x8008: return D3D12_BLEND_OP_MAX;
        default: return D3D12_BLEND_OP_ADD;
    }
}

D3D12_COMPARISON_FUNC Cmp(uint32_t v) {
    uint32_t n = v >= 0x200 && v <= 0x207 ? v - 0x200 : 7;
    return D3D12_COMPARISON_FUNC(n + 1);
}

D3D12_STENCIL_OP StencilOp(uint32_t v) {
    switch (v) {
        case 0: return D3D12_STENCIL_OP_ZERO;
        case 0x1E01: return D3D12_STENCIL_OP_REPLACE;
        case 0x1E02: return D3D12_STENCIL_OP_INCR_SAT;
        case 0x1E03: return D3D12_STENCIL_OP_DECR_SAT;
        case 0x150A: return D3D12_STENCIL_OP_INVERT;
        case 0x8507: return D3D12_STENCIL_OP_INCR;
        case 0x8508: return D3D12_STENCIL_OP_DECR;
        default: return D3D12_STENCIL_OP_KEEP;
    }
}

// The game's 2D layer (menus, text, HUD) leaves oPos.w at 0: screen space. Clamped to 2^-64 its clip space
// coordinates are near 1e-20 and AMD drops parts of those draws; w = 1 draws the same, as XYZRHW does
std::string VertexProgram(const VertexShader& vs, uint16_t regs, uint64_t decode) {
    const std::string clamp = "    p.w = magclamp(p.w);\n";
    const std::string screen_space = "    p.w = p.w == 0 ? 1 : magclamp(p.w);\n";
    std::string src = VertexProgramHlsl(vs.program, regs, decode);
    size_t at = src.find(clamp);
    if (at != std::string::npos) src.replace(at, clamp.size(), screen_space);
    return src;
}

// A small draw whose every float2 input lies in 0..1: sprites, HUD pieces, text. Upscaled, the far edge's last half
// texel is drawn too and wrap blends in the opposite edge (thin lines on HUD sprites); clamp takes the edge texel.
bool UnitTexcoords(const Assembled& a) {
    constexpr float kLo = -1e-4f;
    constexpr float kHi = 1.0001f;
    constexpr uint32_t kSmallDrawVertices = 4096;
    if (!a.vertices.empty() || !a.vertex_count || a.vertex_count > kSmallDrawVertices) return false;
    bool any = false;
    for (int r = 0; r < 16; r++) {
        const VertexElement& e = a.elements[size_t(r)];
        if (!(a.regs >> r & 1) || e.format != DXGI_FORMAT_R32G32_FLOAT) continue;
        const VertexBuffer& vb = a.buffers[e.buffer];
        if (!vb.src || !vb.stride || uint64_t(a.vertex_count) * vb.stride > vb.bytes) return false;
        for (uint32_t v = 0; v < a.vertex_count; v++) {
            float uv[2];
            std::memcpy(uv, vb.src + size_t(v) * vb.stride + e.offset, sizeof(uv));
            if (!(uv[0] >= kLo && uv[0] <= kHi && uv[1] >= kLo && uv[1] <= kHi)) return false;
        }
        any = true;
    }
    return any;
}

// Match the two water passes by position/index data, not by strip length.
// Unknown vertex formats keep the native pass rather than suppressing a mesh.
uint64_t WaterMeshKey(const Assembled& a, uint32_t target) {
    if (!(a.regs & 1) || !a.vertex_count) return 0;
    uint64_t key = 14695981039346656037ull;
    auto append = [&](const void* data, size_t bytes) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i=0;i<bytes;++i) { key ^= p[i]; key *= 1099511628211ull; }
    };
    append(&target,sizeof(target));
    append(&a.vertex_count,sizeof(a.vertex_count));
    append(&a.draw_count,sizeof(a.draw_count));
    append(&a.strip,sizeof(a.strip));
    append(&a.base_vertex,sizeof(a.base_vertex));
    const auto& element=a.elements[0];
    const auto& buffer=a.buffers[element.buffer];
    if (!a.vertices.empty()) {
        unsigned registers=std::popcount(a.regs);
        if (a.vertices.size()<size_t(a.vertex_count)*registers*4) return 0;
        for(uint32_t i=0;i<a.vertex_count;++i)
            append(a.vertices.data()+size_t(i)*registers*4,3*sizeof(float));
    } else {
        if (element.format!=DXGI_FORMAT_R32G32B32_FLOAT && element.format!=DXGI_FORMAT_R32G32B32A32_FLOAT) return 0;
        if (!buffer.src || !buffer.stride ||
            uint64_t(a.vertex_count-1)*buffer.stride+element.offset+3*sizeof(float)>buffer.bytes) return 0;
        for(uint32_t i=0;i<a.vertex_count;++i)
            append(buffer.src+size_t(i)*buffer.stride+element.offset,3*sizeof(float));
    }
    append(&a.index_count,sizeof(a.index_count));
    if(a.index_count) {
        if(!a.index_src) return 0;
        // Normalize index size: equivalent assembled paths can use 16 or 32 bits.
        for(uint32_t i=0;i<a.index_count;++i) {
            uint32_t index=0;
            if(a.index16) { uint16_t narrow_index; std::memcpy(&narrow_index,static_cast<const uint8_t*>(a.index_src)+i*2,2);index=narrow_index; }
            else std::memcpy(&index,static_cast<const uint8_t*>(a.index_src)+i*4,4);
            append(&index,sizeof(index));
        }
    }
    return key;
}

constexpr uint32_t kTaddressWrap = 1;
constexpr uint32_t kTaddressClamp = 3;

// UnitTexcoords only changes stages that wrap
bool AnyStageWraps(const State& s) {
    for (const auto& t : s.tss) {
        if (t[kTssAddressU] == kTaddressWrap || t[kTssAddressV] == kTaddressWrap) return true;
    }
    return false;
}

D3D12_TEXTURE_ADDRESS_MODE Address(uint32_t v) {
    switch (v) {
        case 2: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
        case 3: case 5: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        case 4: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        default: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    }
}

DXGI_FORMAT HostFormat(Host h) {
    switch (h) {
        case Host::BC1: return DXGI_FORMAT_BC1_UNORM;
        case Host::BC2: return DXGI_FORMAT_BC2_UNORM;
        case Host::BC3: return DXGI_FORMAT_BC3_UNORM;
        case Host::R32F: return DXGI_FORMAT_R32_FLOAT;
        default: return DXGI_FORMAT_B8G8R8A8_UNORM;
    }
}

constexpr uint32_t kFmtD16 = 0x2C;     // D3DFMT_D16
constexpr uint32_t kFmtLinD16 = 0x30;  // D3DFMT_LIN_D16

// TexInfo::shadow of a depth texture
uint8_t ShadowDepthKind(uint32_t format) { return format == kFmtD16 || format == kFmtLinD16 ? 2 : 1; }

// bytes per row of a 32 bit surface in guest memory, rounded to 64
uint32_t GuestPitch(uint32_t width) { return (width * 4 + 63) & ~63u; }

// rows of a texture upload start D3D12_TEXTURE_DATA_PITCH_ALIGNMENT apart
uint32_t UploadPitch(uint32_t row_bytes) { return (row_bytes + 255) & ~255u; }

D3D12_RESOURCE_DESC BufferDesc(uint64_t bytes) {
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
D3D12_RESOURCE_DESC Texture2DDesc(DXGI_FORMAT fmt, uint64_t w, uint32_t h) {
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
constexpr uint32_t kSigWholeMax = 65536;
constexpr uint32_t kSigSamples = 64;
constexpr uint32_t kSigSampleBytes = 64;

uint64_t MemSig(uint32_t data, uint32_t total) {
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(data));
    uint64_t sig = Hash(&total, sizeof(total));
    g_perf.sigs++;
    g_perf.sig_bytes += total <= kSigWholeMax ? total : kSigSamples * kSigSampleBytes;
    if (total <= kSigWholeMax) return Hash(p, total, sig);
    for (uint32_t i = 0; i < kSigSamples; i++) {
        const uint8_t* sample = p + uint64_t(total - kSigSampleBytes) * i / (kSigSamples - 1);
        sig = Hash(sample, kSigSampleBytes, sig);
    }
    return sig;
}

// MemSig samples a big surface and misses small writes (XFONT text): after a Sync every byte is compared
bool Changed(const Target& t) {
    if (t.drawn || t.read.empty()) return false;
    uint32_t row = t.gw * 4;
    uint32_t pitch = GuestPitch(t.gw);
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
    for (uint32_t y = 0; y < t.gh; y++) {
        if (std::memcmp(p + size_t(y) * pitch, &t.read[size_t(y) * row], row)) return true;
    }
    return false;
}

// a lock alone proves nothing, reads lock too: only changed bytes mean the CPU wrote it
bool LatchCpuWrite(Target& t) {
    uint64_t e = DirtyEpoch(t.data);
    if (e <= t.epoch) return false;
    t.epoch = e;
    uint64_t sig = MemSig(t.data, t.bytes);
    if (sig == t.sig && !Changed(t)) return false;
    t.sig = sig;
    return true;
}

uint32_t Ms(const Target& t) { return t.res->GetDesc().SampleDesc.Count; }

struct Tex {
    ComPtr<ID3D12Resource> res;
    TextureDesc d;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    uint32_t levels = 1;
    uint64_t sig = 0;
    uint64_t frame = 0;
    uint64_t palette = 0;  // hash of the colours a P8 texture was decoded with
    uint8_t flags = 0;  // Extension::Decoded's
    const Tex* swap = nullptr;  // the texture pack's image drawn in its place
    bool pack_hd = false;
    uint64_t pack_fallback = 0;  // optional HD Reimagined mapping, after native replacement
    uint64_t pack_key = 0;      // its pack image is still loading
    uint32_t pack_gen = 0;      // texturedumper::Generation the key was taken at, 0 after new bytes
};

struct PsoKey {
    uint64_t vs;
    uint64_t ps;
    uint32_t regs;
    uint32_t topo;
    uint32_t has_rt;
    uint32_t has_ds;
    uint32_t elements[16];  // per register: DXGI format, buffer << 8, offset << 16
    uint32_t blend;
    uint32_t src;
    uint32_t dst;
    uint32_t op;
    uint32_t wmask;
    uint32_t zen;
    uint32_t zwrite;
    uint32_t zfunc;
    uint32_t sten;
    uint32_t sfunc;
    uint32_t smask;
    uint32_t swmask;
    uint32_t sfail;
    uint32_t szfail;
    uint32_t spass;
    uint32_t cull;
    uint32_t ccw;
    uint32_t fill;
    uint32_t unclipped;  // no clipping at the near and far planes: NearDepthHlsl draws
    int32_t zbias;
    float zslope;
    uint32_t rtfmt;
    uint32_t msaa;     // samples of a multisampled target, 0 without
    uint32_t ao_mark;  // the stencil holds ambient occlusion's mark, not the game's state
    uint32_t capture_rays;  // stream transformed triangles to the DXR scene
};

// Blit's settings past the source and its rectangle
struct BlitOptions {
    bool gamma = false;       // through the gamma lookup
    bool alpha = false;       // the source's alpha, else 1
    uint32_t taps = 1;        // n x n box filter per pixel
    float mul = 1;            // colour scale
    DXGI_FORMAT rtv = kBgra;  // the target's format
    bool over = false;        // premultiplied over the target, which keeps its alpha
    uint32_t samples = 1;     // the target's
    const float* colour = nullptr;  // 3x3 colour matrix by rows, nullptr leaves colours alone
};

// Shrink's settings past the source and the size
struct ShrinkOptions {
    uint32_t taps = 1;
    // into: a copy from an earlier call to draw over again, in state into_state
    ID3D12Resource* into = nullptr;
    D3D12_RESOURCE_STATES into_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
    float mul = 1;
};

// a draw's four texture stages: BindStageTexturesAndTargets fills them, the constants, views and samplers read them
struct DrawTextures {
    TexInfo info[4];
    D3D12_SHADER_RESOURCE_VIEW_DESC sv[4];
    ID3D12Resource* res[4];
    bool hd_replacement[4] = {}; // mapped HD pack image is currently bound
    bool rt[4] = {};            // stage samples a render target
    float k[4] = {1, 1, 1, 1};  // Extension::Sample's k
    float wide[4] = {};         // host texels per console texel of a target read into a smaller one, 0 otherwise
    bool blur[4] = {};          // wide for a blur between small targets
};

// a draw's shaders: what they are made from, their cache keys, the hashes Compile returned and the compiled blobs
struct DrawShaders {
    bool prog = false;  // a vertex program, else the fixed function pipeline
    bool fixed_transform = false;  // fixed function on untransformed vertices: the shader reads matrices and lights
    FixedKey fk;
    uint64_t vkey = 0;
    uint64_t vh = 0;
    uint64_t pkey = 0;
    uint64_t ph = 0;
    bool menu_glyph = false;
    bool soft_particle = false;
    bool window_ssr = false;
    bool water_surface = false;
    bool near_depth = false;  // the pixel shader writes the depth: NearDepthHlsl
    ID3DBlob* vs_code = nullptr;
    ID3DBlob* ps_code = nullptr;
};

// the render target's console size in pixels, or the depth buffer's without one
struct GuestExtent {
    uint32_t w;
    uint32_t h;
};

class D3D12Backend final : public Backend, public Context {
public:
    bool Init(uint32_t width, uint32_t height) override;
    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
               uint32_t stencil) override;
    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override;
    void DrawInternal(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices);
    void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override;
    void Present(const Surface& front) override;
    void Sync(uint32_t data, uint32_t size) override;
    void SyncLate(uint32_t data) override;
    bool DeliverLate(uint32_t data) override;
    void RecordLate(uint32_t data) override;
    void Flush() override;
    void SetGamma(const uint8_t* ramp) override;
    void WaitGpuFrame(uint64_t n);

    ID3D12Device* Device() override { return dev_.Get(); }
    ID3D12GraphicsCommandList* List() override { return cl_.Get(); }
    void Release(ComPtr<ID3D12Resource> r) override { CurrentFrame().garbage.push_back(std::move(r)); }
    D3D12_CPU_DESCRIPTOR_HANDLE View(const Target& t) override { return Cpu(rtv_heap_.Get(), t.view, rtv_inc_); }
    void Unbind() override { bound_rt_ = bound_ds_ = nullptr; }
    void Capture(Target& t, const char* tag, float mul) override;
    void GuestSize(uint32_t& w, uint32_t& h) const override {
        w = guest_w_;
        h = guest_h_;
    }
    uint64_t Presents() const override { return presents_; }

private:
#ifdef BLACK_ENABLE_FSR
    void TestFsrScene(Target& target);
    std::shared_ptr<const FSRProvider> m_FsrProvider;
    std::unique_ptr<UpscalePass> m_Upscaler;
    void updateFsrProvider();
    bool fsr_present_requested_ = false, fsr_hud_open_ = false, fsr_drawing_hud_ = false;
    uint64_t fsr_present_frame_ = UINT64_MAX;
    uint32_t fsr_present_rt_ = 0;
    Target fsr_present_target_;
    bool fsr_present_view_ = false;
    bool fsr_test_enabled_ = false;
    uint64_t fsr_dispatch_frame_ = UINT64_MAX;
    FSRJitter fsr_jitter_{};
    std::array<float, 2> fsr_frame_jitter_{};
    uint32_t fsr_scene_rt_ = 0, fsr_scene_ds_ = 0;
    bool fsr_after_hud_ = false;
    std::array<float, 2> FSRSceneJitter(const State& s, const Target* target) const;
    uint64_t fsr_test_provider_ = 0;
    uint32_t fsr_test_width_ = 0, fsr_test_height_ = 0;
    uint32_t fsr_output_width_ = 0, fsr_output_height_ = 0;
    uint32_t fsr_quality_ = 0, fsr_render_percent_ = 0;
    bool fsr_selection_initialized_ = false;
    std::string fsr_requested_provider_;
    float SceneRenderScale() const;
    void UpdateFsrQuality();
    void CaptureFsrAlpha(const State& state, bool after);
    void FSRTimestamp(uint32_t stage, bool end);
    uint64_t fsr_timestamp_frequency_ = 0;
    ComPtr<ID3D12Resource> fsr_test_output_;
    D3D12_RESOURCE_STATES fsr_test_output_state_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    std::chrono::steady_clock::time_point fsr_test_time_{};
    TemporalInputPass fsr_inputs_;
    std::array<float,4> fsr_viewport_{};
    TemporalInputs fsr_input_textures_{};
    d3d::TemporalCamera fsr_camera_;
    d3d::TemporalMatrix fsr_reprojection_{};
    bool fsr_history_valid_ = false;
#endif
    void RasterTimestamp(uint32_t stage, bool end);
    uint64_t raster_timestamp_frequency_ = 0;
    struct Frame {
        ComPtr<ID3D12QueryHeap> raster_timestamps;
        ComPtr<ID3D12Resource> raster_timings;
        uint32_t raster_started = 0, raster_finished = 0;
        uint64_t raster_profile_frame = 0;
        std::filesystem::path raster_capture_dir;
#ifdef BLACK_ENABLE_FSR
        ComPtr<ID3D12Resource> fsr_readback;
        ComPtr<ID3D12QueryHeap> fsr_timestamps;
        ComPtr<ID3D12Resource> fsr_timings;
        uint32_t fsr_started = 0, fsr_finished = 0;
        uint64_t fsr_profile_frame = 0;
        uint32_t fsr_profile_width = 0, fsr_profile_height = 0;
        ComPtr<ID3D12Resource> fsr_opaque, fsr_reactive, fsr_ray_reactive;
        D3D12_RESOURCE_STATES fsr_ray_reactive_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        uint64_t fsr_ray_reactive_frame = UINT64_MAX;
        D3D12_RESOURCE_STATES fsr_opaque_state = D3D12_RESOURCE_STATE_COPY_DEST;
        D3D12_RESOURCE_STATES fsr_reactive_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        uint64_t fsr_alpha_begin = UINT64_MAX, fsr_alpha_end = UINT64_MAX;
        uint32_t fsr_alpha_rt = 0;
        bool fsr_readback_pending = false;
        uint64_t fsr_readback_frame = 0;
#endif
        ComPtr<ID3D12CommandAllocator> alloc;
        ComPtr<ID3D12Resource> upload;
        uint8_t* map = nullptr;
        uint64_t used = 0;
        uint64_t fence = 0;
        std::vector<ComPtr<ID3D12Resource>> garbage;
        uint32_t srv = 0;
        ComPtr<ID3D12Resource> ray_vertices, ray_count, ray_readback;
        std::vector<ComPtr<ID3D12Resource>> ray_alpha_resources;
        std::vector<D3D12_SHADER_RESOURCE_VIEW_DESC> ray_alpha_views;
        std::vector<DXRGeometryRange> ray_ranges;
        std::vector<std::array<uint32_t, 26>> ray_lights;
        D3D12_RESOURCE_STATES ray_vertices_state = D3D12_RESOURCE_STATE_STREAM_OUT;
        D3D12_RESOURCE_STATES ray_count_state = D3D12_RESOURCE_STATE_COPY_DEST;
        uint64_t ray_generation = ~uint64_t(0);
        uint32_t ray_vertex_count = 0;
        uint32_t ray_capture_stride = 32;
        uint64_t ray_buffer_bytes = 0;
        bool ray_consumed = false;
        bool ray_readback_pending = false;
    };
    struct Alloc {
        ID3D12Resource* res;
        uint64_t off;
        uint8_t* cpu;
        D3D12_GPU_VIRTUAL_ADDRESS gpu;
    };

    Alloc Upload(uint64_t size, uint64_t align = 256);
    Frame& CurrentFrame() { return frames_[frame_ % kFrames]; }
    gpu::ShadowMap shadow_map_;
    bool shader_scene_pending_ = false;
    State shader_scene_state_{};
    std::array<float,4*kOcclusionRects> shader_scene_projection_{};
    void FinishShaderScene(const State& next, bool force = false);

    ComPtr<ID3D12Resource> particle_depth_;
    D3D12_RESOURCE_STATES particle_depth_state_ = D3D12_RESOURCE_STATE_COPY_DEST;
    ID3D12Resource* particle_depth_source_ = nullptr;
    uint64_t particle_depth_frame_ = UINT64_MAX;
    float particle_projection_[2] = {};
    uint64_t particle_projection_frame_ = UINT64_MAX;
    bool PrepareParticleDepth(const State& s, DrawTextures& stages);
    bool PrepareWindowReflection(const State& s, DrawTextures& stages, bool water = false);
    float reflection_projection_[4] = {};
    float reflection_view_[16] = {};
    float water_light_[4] = {}, water_light_color_[4] = {};
    struct ParticleLight { std::array<float,3> position,color; float radius=0,strength=0,weight=0; };
    std::vector<ParticleLight> particle_lights_;
    struct StableParticleLight { ParticleLight light; unsigned observations=1; float missing=0; bool matched=false; };
    std::vector<StableParticleLight> stable_particle_lights_;
    uint64_t particle_filter_frame_=UINT64_MAX;
    std::chrono::steady_clock::time_point particle_filter_time_{};
    void FilterParticleLights();
    uint64_t particle_lights_frame_=UINT64_MAX;
    std::unordered_map<uint64_t,std::array<float,4>> particle_radiance_;
    int particle_light_mission_=-1;
    void CollectParticleLights(const State&,const Assembled&,uint32_t,uint64_t);
    uint64_t bulb_frame_ = UINT64_MAX;
    // Static lamp geometry remains a source when the guest culls it off camera.
    std::vector<std::array<float,4>> bulb_positions_;
    std::vector<uint64_t> bulb_seen_;
    int bulb_mission_=-1;
    std::vector<std::array<uint32_t,26>> raster_native_lights_;
    void CollectBulb(const State&, const Assembled&, uint64_t vertex_key);
    uint64_t water_surface_frame_ = UINT64_MAX;
    std::unordered_set<uint64_t> water_surface_meshes_;
    ComPtr<ID3D12Resource> reflection_source_;
    D3D12_RESOURCE_STATES reflection_source_state_ = D3D12_RESOURCE_STATE_COPY_DEST;
    uint64_t reflection_source_frame_ = UINT64_MAX;
    ID3D12Resource* reflection_source_target_ = nullptr;
    bool reflection_source_water_ = false;
    std::unordered_map<uint64_t, std::string> map_texture_names_;


    bool PrepareRayCapture(const State& s, const Assembled& a, const PsoKey& k, const DrawTextures& stages, uint64_t pixel_key);
    float ray_material_ = -1;
    float ray_lightmap_ = -1, ray_shading_ = 0;
    bool ray_glass_ = false;
    static constexpr uint32_t kRayVertexLimit = 1572864;
#ifdef BLACK_ENABLE_DXR
    // Retain the main-scene packet through late blended draws. The next target
    // transition starts the reduced-resolution effects and closes capture.
    bool ray_pending_ = false, ray_late_ready_ = false;
    State ray_scene_state_{};
    std::array<float, 4 * kOcclusionRects> ray_scene_projection_{};
    void FinishRayScene(const State& next);
    bool RayEffects(const State& s, Target& rt, Target& ds, const float* projection);
    std::shared_ptr<const RayProvider> m_RayProvider;
    std::unique_ptr<RayPass> m_RayPass;
    void updateRayProvider();
    std::unordered_map<int, std::vector<d3d::MapCelestial>> map_lights_;
    std::unordered_map<int, std::vector<d3d::MapAdditive>> map_additives_;
    int ray_mission_ = -1;
 #endif
    bool reflective_metal_ = false;
    uint32_t AllocSrvSlots(uint32_t n);
    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(ID3D12DescriptorHeap* h, uint32_t i, uint32_t inc) {
        auto c = h->GetCPUDescriptorHandleForHeapStart();
        c.ptr += size_t(i) * inc;
        return c;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE Gpu(ID3D12DescriptorHeap* h, uint32_t i, uint32_t inc) {
        auto g = h->GetGPUDescriptorHandleForHeapStart();
        g.ptr += uint64_t(i) * inc;
        return g;
    }
    void Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want) override;
    void Begin();
    void Submit(bool wait);
    void WaitFence(uint64_t value);
    void SetFullViewport(uint32_t w, uint32_t h);
    void SetBlitTarget(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h);
    // a surface's place in targets_: its key, console size and entry, end when it has none
    struct TargetSlot {
        uint32_t data;
        uint64_t key;
        uint32_t gw;
        uint32_t gh;
        std::unordered_map<uint64_t, Target>::iterator it;
        bool sized;  // the entry is there at the surface's size
    };
    Target* FindTarget(const Surface& s, bool depth);
    Target* EnsureTarget(const Surface& s, bool depth);
    // EnsureTarget's steps, in call order
    TargetSlot FindTargetSlot(const Surface& s, bool depth, uint64_t alt);
    void ReleaseTarget(std::unordered_map<uint64_t, Target>::iterator it);
    bool CreateTargetResource(Target& t, const Surface& s);
    bool CreateTargetView(Target& t);
    // UploadTarget, then its step
    void UploadTarget(Target& t, const Surface& s);
    ComPtr<ID3D12Resource> CreatePixelTexture(const std::vector<uint8_t>& px, uint32_t pitch, uint32_t w, uint32_t h);
    void Blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], bool gamma, bool alpha, uint32_t taps = 1,
              float mul = 1, DXGI_FORMAT rtv = kBgra) override {
        Blit(src, fmt, uvrect, BlitOptions{.gamma = gamma, .alpha = alpha, .taps = taps, .mul = mul, .rtv = rtv});
    }
    void Blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], const BlitOptions& o);
    uint32_t EnsureBlitSamplers();
    void DrawFullScreen(ID3D12PipelineState* pso, D3D12_GPU_VIRTUAL_ADDRESS cb, uint32_t srv_slot,
                        std::optional<uint32_t> sampler_slot = {});
    ID3D12Resource* Feedback(Target& t) override;
    ID3D12Resource* Flat(Target& t, D3D12_RESOURCE_STATES*& st);
    uint32_t Samples(uint32_t want);
    void Resolve(Target& t) {
        if (t.range != 1 && ext_) ext_->Resolve(*this, t);
    }
    void Pass(const char* hlsl, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w,
              uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8],
              float blend) override {
        Pass(hlsl, "vs", entry, rtv, rh, w, h, src, fmt, p, blend);
    }
    // Pass, then its step
    bool Pass(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv,
              D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3],
              const DXGI_FORMAT fmt[3], const float p[8], float blend);
    ID3D12PipelineState* EnsurePassPipeline(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv,
                                            float blend);
    bool BindTargets(const State& s);
    bool DepthCopy(const State& s);
    bool DepthPass(ID3D12Resource* src, uint32_t src_samples, D3D12_CPU_DESCRIPTOR_HANDLE dh, uint32_t w, uint32_t h,
                   uint32_t samples);
    ID3D12PipelineState* EnsureDepthCopyPipeline(bool ms, uint32_t samples);
    // one full screen pass of kAoHlsl
    struct AoPass {
        const char* entry;
        DXGI_FORMAT out = kAoFormat;
        uint32_t samples = 1;   // of the target written
        bool blend = false;  // onto that target, OcclusionBlend
        D3D12_CPU_DESCRIPTOR_HANDLE rtv;
        ID3D12Resource* depth = nullptr;  // the scene's depth and stencil, read by the first pass
        bool ms_depth = false;
        ID3D12Resource* src = nullptr;  // the pass before
        ID3D12Resource* shadow = nullptr;
        ID3D12Resource* color = nullptr;
        DXGI_FORMAT color_format = kBgra;
        float step_x = 0;
        float step_y = 0;
    };
    ComPtr<ID3D12Resource> volume_targets_[2];
    D3D12_RESOURCE_STATES volume_states_[2] = {D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET};
    uint32_t volume_width_=0,volume_height_=0;
    bool RenderRasterVolume(Target&,Target&,ID3D12Resource*,float*,const D3D12_RECT&);
    ComPtr<ID3D12Resource> screen_source_;
    D3D12_RESOURCE_STATES screen_source_state_ = D3D12_RESOURCE_STATE_COPY_DEST;
    void ScreenEffects(const State& s, Target& rt, Target& ds, const float* projection);
    void Occlusion(const State& s, const float p[4 * kOcclusionRects]);
    bool OcclusionFits(const Target* rt, const Target* ds) const;
    bool EnsureOcclusionTargets(uint32_t w, uint32_t h);
    D3D12_CPU_DESCRIPTOR_HANDLE OcclusionView(int i) { return Cpu(rtv_heap_.Get(), kRtvCount + kFrames + i, rtv_inc_); }
    ID3D12PipelineState* EnsureOcclusionPipeline(const AoPass& a);
    void OcclusionViews(uint32_t slot, const AoPass& a);
    bool OcclusionPass(const AoPass& a, float c[kAoConstants], const D3D12_RECT& rect, uint32_t w, uint32_t h);
    Target* draw_rt_ = nullptr;  // the draw's targets, the bound ones go when a texture's copy is drawn
    Target* draw_ds_ = nullptr;
    // Draw, in call order, each callee right after its caller
    bool AssembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices,
                      Assembled& a);
    void EnsureVertexShader(const State& s, const Assembled& a, DrawShaders& sh);
    bool BindStageTexturesAndTargets(const State& s, DrawTextures& stages);
    ID3D12Resource* BindTexture(const State& s, int stage, DrawTextures& stages);
    ID3D12Resource* BindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, bool box,
                                      DrawTextures& stages);
    ID3D12Resource* BindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi,
                                     DrawTextures& stages);
    bool CreateTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, uint64_t key);
    void UploadTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint8_t* p, const uint32_t* colours,
                       bool same);
    ID3D12Resource* bindVideoTexture(const TextureDesc& descriptor);
    void UploadTextureLevel(Tex& tx, uint32_t f, uint32_t l, std::span<const uint8_t> px, uint32_t pitch);
    void LatchPackKey(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint32_t* colours);
    void LatchPackImage(Tex& tx);
    void CreatePackTexture(Tex& r, const texturedumper::Image& img);
    void ReleasePackTextures();
    void EnsurePixelShader(const PixelKey& pk, DrawShaders& sh);
    void BuildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, PsoKey& k);
    void KeyDepthStencil(const State& s, const Assembled& a, PsoKey& k);
    bool MarksOcclusion(const PsoKey& k) const;
    ID3D12PipelineState* EnsurePipeline(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps);
    void FillPipelineDesc(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps, D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) const;
    float TargetScale() const;  // host pixels per console pixel of the bound target
    float RenderTargetShift(const State& s, const DrawShaders& sh) const;
    void UploadConstants(const State& s, const DrawShaders& sh, const PsoKey& k, const DrawTextures& stages,
                         GuestExtent size, DrawConstants& c);
    void FillTextureConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages, DrawConstants& c);
    void FillTexelConstants(int i, const TextureDesc& d, const DrawTextures& stages, DrawConstants& c);
    void CaptureDraw(const State& s, uint32_t prim, uint32_t count, const PsoKey& k, const DrawConstants& c,
                     const DrawTextures& stages);
    void CaptureTextures(const State& s, const DrawTextures& stages);
    void EndDrawCapture(const State& s, const Assembled& a, uint32_t count, const DrawConstants& c);
    void CaptureInputs(const State& s, const Assembled& a, const DrawConstants& c);
    void CaptureShaders(const State& s, const Assembled& a, const DrawShaders& sh, const PixelKey& pk);
    void CaptureShader(const char* kind, uint64_t key, const std::string& src);
    void SetTextureViewsAndSamplers(const State& s, const Assembled& a, DrawTextures& stages);
    uint32_t EnsureStageSamplers(const State& s, const DrawTextures& stages, bool clamp);
    void SetViewportScissor(const State& s, uint32_t gw);
    void SetBlendFactorStencilRef(const State& s, const PsoKey& k);
    void DrawGeometry(const Assembled& a);
    void UploadVertexBuffers(const Assembled& a);
    // shaders by source hash: Compile returns the bytecode and sets hash
    ID3DBlob* Compile(const std::string& src, const char* entry, const char* profile, uint64_t& hash);
    // Blit's pipeline
    ID3D12PipelineState* EnsureBlitPipeline(DXGI_FORMAT rtv, bool over, uint32_t samples);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC FullScreenPipelineDesc(ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT rtv) const;
    // Init, in order, each callee right after its caller
    bool CreateDevice();
    bool CreateSwapChain(HWND hwnd);
    void CreateHeaps();
    uint32_t CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE t, uint32_t n, bool visible, ComPtr<ID3D12DescriptorHeap>& out);
    void CreateBackBufferViews();
    bool CreateRootSignature();
    void CreateFrames();
    void CreateGammaLut();
    void LoadSettings();
    // Present, in call order, each callee right after its caller
    void FinishCapture(const Surface& front);
    void StartCapture();
    void UpdateHdrDisplay();
    void ResizeSwap();
    bool ResizeBackBuffers(uint32_t w, uint32_t h, DXGI_FORMAT fmt, DXGI_COLOR_SPACE_TYPE space);
    void UploadGammaRamp();
    void DrawFrame(Target* t, uint32_t bi);
    ID3D12Resource* PrepareShownFrame(Target* t);
    ID3D12Resource* Smaa(ID3D12Resource* src, DXGI_FORMAT fmt, uint32_t w, uint32_t h);
    struct SmaaLookup {
        DXGI_FORMAT fmt;
        uint32_t w;
        uint32_t h;
        uint32_t bpp;  // bytes per texel
        const uint8_t* data;
    };
    bool EnsureSmaaLookups();
    bool CreateLookupTexture(ComPtr<ID3D12Resource>& r, const SmaaLookup& l);
    bool EnsureSmaaTargets(DXGI_FORMAT fmt, uint32_t w, uint32_t h);
    bool CreateSmaaTarget(int i, DXGI_FORMAT fmt, uint32_t w, uint32_t h);
    bool DrawSmaaPasses(ID3D12Resource* src, DXGI_FORMAT fmt, uint32_t w, uint32_t h, const char* hlsl);
    D3D12_CPU_DESCRIPTOR_HANDLE SmaaView(int i) {
        return Cpu(rtv_heap_.Get(), kRtvCount + kFrames + kAoTargets + kOutTargets + i, rtv_inc_);
    }
    void DrawSdrFrame(Target* t, ID3D12Resource* r, D3D12_CPU_DESCRIPTOR_HANDLE bb);
    bool EnsureOutTargets();
    bool CreateOutTarget(int i, DXGI_FORMAT fmt);
    void DrawHdrFrame(Target* t, ID3D12Resource* r, D3D12_CPU_DESCRIPTOR_HANDLE bb);
    void BlitFrame(Target& t, ID3D12Resource* r, DXGI_FORMAT rtv);
    void RenderUi();
    D3D12_CPU_DESCRIPTOR_HANDLE OutView(int i) {
        return Cpu(rtv_heap_.Get(), kRtvCount + kFrames + kAoTargets + i, rtv_inc_);
    }
    void ReleaseOldTextures();
    void ResetFrame();
    void CountFps();
    void ApplySettings();
    float Scale() const override { return scale_; }
    ComPtr<ID3D12Resource> Shrink(ID3D12Resource* src, D3D12_RESOURCE_STATES& st, DXGI_FORMAT fmt, uint32_t w,
                                  uint32_t h, const ShrinkOptions& o = {});
    bool ReadBack(ID3D12Resource* res, uint32_t w, uint32_t h, std::vector<uint8_t>& out);
    // a resource CapSave shrinks to w x h and writes, in state *state, colour times mul
    struct CapImage {
        ID3D12Resource* res;
        D3D12_RESOURCE_STATES* state;
        DXGI_FORMAT fmt;
        uint32_t w;
        uint32_t h;
        float mul = 1;
    };
    void CapSave(const CapImage& img, const char* name);
    void CapSave(Target& t, const char* name, float mul);
    void CapStep(const Surface& rt);
    // Clear's arguments past the state
    struct ClearArgs {
        uint32_t count;
        const uint8_t* rects;
        uint32_t flags;
        uint32_t color;
        float z;
        uint32_t stencil;
    };
    void ClearTarget(Target& t, const State& s, const ClearArgs& c, std::vector<D3D12_RECT>& rs);
    // Copy's guest lists: count src_rects, dst_points 0 or one per rect
    struct CopyList {
        uint32_t count;
        uint32_t src_rects;
        uint32_t dst_points;
    };
    void CopyByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t,
                    const CopyList& l);
    void CopyByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t,
                      const CopyList& l);
    // the target as a guest sized BGRA copy source, and the shrunk copy that holds it when it is not one already
    struct CopySource {
        ID3D12Resource* res;
        ComPtr<ID3D12Resource> down;
    };
    CopySource PrepareCopySource(Target& t, const ShrinkOptions& o);
    // RecordLate's steps, under late_lock_
    struct Late;
    void ResetLate(Late& l, const Target& t);
    ID3D12Resource* PrepareLateSource(Target& t, Late& l);
    void RecordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src);

    ComPtr<IDXGIFactory4> factory_;
    ComPtr<ID3D12Device> dev_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<IDXGISwapChain3> swap_;
    ComPtr<ID3D12Resource> bb_[kFrames];
    ComPtr<ID3D12Fence> fence_;
    HANDLE event_ = nullptr;
    uint64_t fence_value_ = 0;
    Frame frames_[kFrames];
    uint64_t frame_ = 0;
    ComPtr<ID3D12GraphicsCommandList> cl_;
    ComPtr<ID3D12DescriptorHeap> srv_heap_;
    ComPtr<ID3D12DescriptorHeap> smp_heap_;
    ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    ComPtr<ID3D12DescriptorHeap> dsv_heap_;
    ComPtr<ID3D12DescriptorHeap> ui_heap_;
    uint32_t srv_inc_ = 0;
    uint32_t smp_inc_ = 0;
    uint32_t rtv_inc_ = 0;
    uint32_t dsv_inc_ = 0;
    std::vector<uint32_t> free_rtv_;
    std::vector<uint32_t> free_dsv_;
    ComPtr<ID3D12RootSignature> root_;
    std::unordered_map<uint64_t, ComPtr<ID3DBlob>> blobs_;
    std::unordered_map<uint64_t, uint64_t> shader_src_;  // vertex and pixel program keys to source hash
    std::unordered_map<uint64_t, ComPtr<ID3D12PipelineState>> psos_;
    std::unordered_map<uint64_t, uint32_t> samplers_;
    uint32_t smp_used_ = 0;
    std::unordered_map<uint64_t, Target> targets_;
    std::unordered_map<uint64_t, Tex> textures_;  // by data address, a P8 texture's with its palette's above
    std::shared_ptr<const mods::TextureProvider> m_TextureProvider;
    std::shared_ptr<const blackout::VideoTexture> m_VideoProvider;
    Tex m_VideoTexture;
    uint64_t m_VideoSerial{}, m_LastVideoPresent{};
    std::unordered_map<uint64_t, Tex> pack_textures_;  // texture pack images by key, kept for the run
    std::unordered_map<uint64_t, ComPtr<ID3D12PipelineState>> blit_psos_;
    Extension* ext_ = nullptr;
    // one frame capture: every draw in a text file, each target as the frame leaves it, the textures it read
    std::array<uint32_t, 2> menu_font_textures_{};
    bool pause_requested_ = false, pause_flash_ = false, pause_active_ = false;
    uint64_t pause_canvas_frame_ = UINT64_MAX;
    ComPtr<ID3D12Resource> pause_background_;
    D3D12_RESOURCE_STATES pause_background_state_ = D3D12_RESOURCE_STATE_COPY_DEST;
    Target pause_output_;
    bool pause_view_ = false;
    void ReleasePausedScene();
    void PauseOverlay(const State& s, bool enabled);
    FILE* cap_ = nullptr;
    std::filesystem::path cap_dir_;
    uint32_t cap_i_ = 0;
    uint32_t cap_rt_ = 0;
    std::unordered_set<uint32_t> cap_seen_;
    std::vector<std::array<uint32_t, 26>> cap_lights_;
    std::unordered_set<uint64_t> cap_sh_;
    struct CapTex {
        ComPtr<ID3D12Resource> res;
        DXGI_FORMAT fmt;
        uint32_t data;
        uint32_t w;
        uint32_t h;
    };
    std::vector<CapTex> cap_tex_;
    ComPtr<ID3D12Resource> lut_;
    D3D12_RESOURCE_STATES lut_state_ = D3D12_RESOURCE_STATE_COPY_DEST;
    uint8_t ramp_[768] = {};
    bool ramp_dirty_ = false;
    bool gamma_ = false;
    Target* bound_rt_ = nullptr;
    Target* bound_ds_ = nullptr;
    uint32_t guest_w_ = 640;
    uint32_t guest_h_ = 480;
    uint32_t bb_w_ = 0;
    uint32_t bb_h_ = 0;
    float scale_ = 1.0f;
    uint32_t msaa_ = 1;      // samples in use
    uint32_t msaa_set_ = 0;  // the setting they came from
    // ambient occlusion: the raw pass and its first blur, each with view z beside it
    ComPtr<ID3D12Resource> ao_[kAoTargets];
    D3D12_RESOURCE_STATES ao_state_[kAoTargets] = {};
    uint32_t ao_w_ = 0;
    uint32_t ao_h_ = 0;
    uint32_t draw_list_ = UINT32_MAX;
    uint64_t volumetric_frame_ = UINT64_MAX;
    bool first_person_ = false;  // ordered gun draw-list marker
    uint64_t ao_frame_ = 0;  // presents_ plus one when the pass last ran, 0 before it ever did
    // surfaces locked without a wait: copies in flight, the newest finished one goes to guest memory
    struct Late {
        ComPtr<ID3D12Resource> rb[kFrames];
        ComPtr<ID3D12Resource> down;
        D3D12_RESOURCE_STATES down_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
        uint64_t fence[kFrames] = {};
        uint64_t frame[kFrames] = {};
        uint64_t delivered = 0;
        uint32_t gw = 0;
        uint32_t gh = 0;
        uint32_t row_pitch = 0;
        uint32_t next = 0;
    };
    std::unordered_map<uint32_t, Late> late_;
    std::mutex late_lock_;                      // DeliverLate runs on the title's thread
    std::atomic<uint64_t> presents_seen_{0};    // presents_ for DeliverLate
    std::atomic<uint64_t> present_fence_[kFrames + 1] = {};  // by presents_, for WaitGpuFrame
    Assembled asm_;  // kept between draws for its buffers
    bool tearing_ = false;
    // HDR10 output: the window's display, the output asked and in use, the frame and panel targets it draws first
    HMONITOR hdr_mon_ = nullptr;
    bool hdr_display_ = false;
    bool hdr_want_ = false;
    bool hdr_out_ = false;
    float paper_nits_ = kDefaultPaperNits;
    float peak_nits_ = kDefaultPeakNits;
    ComPtr<ID3D12Resource> out_[kOutTargets];
    D3D12_RESOURCE_STATES out_state_[kOutTargets] = {};
    uint32_t out_w_ = 0;
    uint32_t out_h_ = 0;
    // SMAA: edges, blend weights and the blended frame, at the frame's size; its area and search lookups
    ComPtr<ID3D12Resource> smaa_[kSmaaTargets];
    ComPtr<ID3D12Resource> smaa_lut_[2];
    D3D12_RESOURCE_STATES smaa_state_[kSmaaTargets] = {};
    uint32_t smaa_w_ = 0;
    uint32_t smaa_h_ = 0;
    DXGI_FORMAT smaa_fmt_ = DXGI_FORMAT_UNKNOWN;
    uint64_t presents_ = 0;
    double fps_ = 0;
    std::chrono::steady_clock::time_point fps_t_ = std::chrono::steady_clock::now();
    uint64_t fps_n_ = 0;
};

bool D3D12Backend::Init(uint32_t width, uint32_t height) {
    guest_w_ = width;
    guest_h_ = height;
    HWND hwnd = static_cast<HWND>(app::Window());
    if (!CreateDevice()) return false;
    if (!CreateSwapChain(hwnd)) return false;
    CreateHeaps();
    CreateBackBufferViews();
    if (!CreateRootSignature()) return false;
    CreateFrames();
#ifdef BLACK_ENABLE_DXR
    updateRayProvider();
#endif
#ifdef BLACK_ENABLE_FSR
    updateFsrProvider();
#endif
    CreateGammaLut();
    prompts::PrepareUiAtlas();
    ImGui_ImplDX12_Init(dev_.Get(), kFrames, DXGI_FORMAT_B8G8R8A8_UNORM, ui_heap_.Get(),
                        ui_heap_->GetCPUDescriptorHandleForHeapStart(), ui_heap_->GetGPUDescriptorHandleForHeapStart());
    LoadSettings();
    Begin();
    LOGI("d3d12: %ux%u guest, %ux%u window, render scale %.3f", width, height, bb_w_, bb_h_, scale_);
    return true;
}

bool D3D12Backend::CreateDevice() {
    if (GetEnvironmentVariableW(L"XBE_D3D12_DEBUG", nullptr, 0)) {
        ComPtr<ID3D12Debug> dbg;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) dbg->EnableDebugLayer();
    }
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_)))) return false;
    // dedicated GPU first on hybrid laptops
    ComPtr<IDXGIFactory6> f6;
    ComPtr<IDXGIAdapter1> adapter;
    if (SUCCEEDED(factory_.As(&f6))) {
        f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
    }
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev_))) &&
        FAILED(D3D12CreateDevice((adapter = nullptr).Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev_)))) {
        LOGE("d3d12: no device");
        return false;
    }
    DXGI_ADAPTER_DESC1 ad{};
    if (adapter) adapter->GetDesc1(&ad);
    LOGI("d3d12: adapter %ls", adapter ? ad.Description : L"default");
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    dev_->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue_));
    ComPtr<IDXGIFactory5> f5;
    BOOL tear = FALSE;
    if (SUCCEEDED(factory_.As(&f5))) f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof(tear));
    tearing_ = tear;
    return true;
}

bool D3D12Backend::CreateSwapChain(HWND hwnd) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    bb_w_ = std::max<LONG>(rc.right - rc.left, 1);
    bb_h_ = std::max<LONG>(rc.bottom - rc.top, 1);
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = bb_w_;
    sd.Height = bb_h_;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = kFrames;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Flags = tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    ComPtr<IDXGISwapChain1> sc1;
    if (FAILED(factory_->CreateSwapChainForHwnd(queue_.Get(), hwnd, &sd, nullptr, nullptr, &sc1))) {
        LOGE("d3d12: no swap chain");
        return false;
    }
    factory_->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    sc1.As(&swap_);
    return true;
}

uint32_t D3D12Backend::CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE t, uint32_t n, bool visible,
                                  ComPtr<ID3D12DescriptorHeap>& out) {
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = t;
    hd.NumDescriptors = n;
    hd.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    dev_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&out));
    return dev_->GetDescriptorHandleIncrementSize(t);
}

// RTVs: the targets' pool, then the back buffers, the occlusion, output and SMAA targets
void D3D12Backend::CreateHeaps() {
    constexpr uint32_t kRtvTotal = kRtvCount + kFrames + kAoTargets + kOutTargets + kSmaaTargets + 2;
    srv_inc_ = CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSrvCount, true, srv_heap_);
    smp_inc_ = CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, kSamplerCount, true, smp_heap_);
    rtv_inc_ = CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kRtvTotal, false, rtv_heap_);
    dsv_inc_ = CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, kDsvCount, false, dsv_heap_);
    CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, true, ui_heap_);
    for (uint32_t i = kRtvCount; i-- > 0;) free_rtv_.push_back(i);
    for (uint32_t i = kDsvCount; i-- > 0;) free_dsv_.push_back(i);
}

void D3D12Backend::CreateBackBufferViews() {
    for (int i = 0; i < kFrames; i++) {
        swap_->GetBuffer(i, IID_PPV_ARGS(&bb_[i]));
        dev_->CreateRenderTargetView(bb_[i].Get(), nullptr, Cpu(rtv_heap_.Get(), kRtvCount + i, rtv_inc_));
    }
}

bool D3D12Backend::CreateRootSignature() {
    D3D12_DESCRIPTOR_RANGE ranges[2] = {};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = 4;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    ranges[1].NumDescriptors = 4;
    D3D12_ROOT_PARAMETER params[4] = {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor.ShaderRegister = 0;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[1].Descriptor.ShaderRegister = 1;
    for (int i = 0; i < 2; i++) {
        params[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2 + i].DescriptorTable.NumDescriptorRanges = 1;
        params[2 + i].DescriptorTable.pDescriptorRanges = &ranges[i];
        params[2 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 4;
    rsd.pParameters = params;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT;
    ComPtr<ID3DBlob> rs;
    ComPtr<ID3DBlob> err;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rs, &err))) return false;
    dev_->CreateRootSignature(0, rs->GetBufferPointer(), rs->GetBufferSize(), IID_PPV_ARGS(&root_));
    return true;
}

void D3D12Backend::CreateFrames() {
    for (auto& f : frames_) {
        dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.alloc));
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_UPLOAD};
        D3D12_RESOURCE_DESC bd = BufferDesc(kUploadSize);
        dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                      IID_PPV_ARGS(&f.upload));
        f.upload->Map(0, nullptr, reinterpret_cast<void**>(&f.map));
    }
    dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frames_[0].alloc.Get(), nullptr, IID_PPV_ARGS(&cl_));
}

// gamma ramp as a 256 x 1 lookup
void D3D12Backend::CreateGammaLut() {
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, 256, 1);
    dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                  IID_PPV_ARGS(&lut_));
}

void D3D12Backend::LoadSettings() {
    scale_ = app::RenderScale(guest_h_);
#ifdef BLACK_ENABLE_FSR
    UpdateFsrQuality();
    scale_ = SceneRenderScale();
#endif
    texturedumper::Update();
    msaa_set_ = game::Opt().msaa;
    msaa_ = Samples(msaa_set_);
    ext_ = g_extension.get();
    if (ext_) {
        ext_->Settings();
        ext_->Reset(*this);
    }
}

void D3D12Backend::Begin() {
    ID3D12DescriptorHeap* heaps[] = {srv_heap_.Get(), smp_heap_.Get()};
    cl_->SetDescriptorHeaps(2, heaps);
    cl_->SetGraphicsRootSignature(root_.Get());
    bound_rt_ = bound_ds_ = nullptr;
}

void D3D12Backend::Submit(bool wait) {
    cl_->Close();
    ID3D12CommandList* lists[] = {cl_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    queue_->Signal(fence_.Get(), ++fence_value_);
    Frame& f = CurrentFrame();
    f.fence = fence_value_;
    if (wait) {
        WaitFence(fence_value_);
        f.alloc->Reset();
        f.garbage.clear();
        f.used = 0;
        cl_->Reset(f.alloc.Get(), nullptr);
        Begin();
    }
}

void D3D12Backend::Flush() { Submit(true); }

void D3D12Backend::WaitFence(uint64_t value) {
    fence_->SetEventOnCompletion(value, event_);
    WaitForSingleObject(event_, INFINITE);
}

void D3D12Backend::SetFullViewport(uint32_t w, uint32_t h) {
    D3D12_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
    D3D12_RECT scissor{0, 0, LONG(w), LONG(h)};
    cl_->RSSetViewports(1, &vp);
    cl_->RSSetScissorRects(1, &scissor);
}

// one w x h colour target for a Blit, the draw's bound targets forgotten
void D3D12Backend::SetBlitTarget(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h) {
    cl_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    bound_rt_ = bound_ds_ = nullptr;
    SetFullViewport(w, h);
}

D3D12Backend::Alloc D3D12Backend::Upload(uint64_t size, uint64_t align) {
    Frame& f = CurrentFrame();
    g_perf.upload += size;
    uint64_t o = (f.used + align - 1) & ~(align - 1);
    if (o + size <= kUploadSize) {
        f.used = o + size;
        return {f.upload.Get(), o, f.map + o, f.upload->GetGPUVirtualAddress() + o};
    }
    // too big for the ring: a buffer of its own, released with the frame
    g_perf.overflow++;
    ComPtr<ID3D12Resource> r;
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_UPLOAD};
    constexpr uint64_t kOwnAlign = 0x10000;  // a committed buffer's size granularity
    D3D12_RESOURCE_DESC bd = BufferDesc((size + kOwnAlign - 1) & ~(kOwnAlign - 1));
    dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                  IID_PPV_ARGS(&r));
    uint8_t* p = nullptr;
    r->Map(0, nullptr, reinterpret_cast<void**>(&p));
    f.garbage.push_back(r);
    return {r.Get(), 0, p, r->GetGPUVirtualAddress()};
}

uint32_t D3D12Backend::AllocSrvSlots(uint32_t n) {
    Frame& f = CurrentFrame();
    const uint32_t per = kSrvCount / kFrames;
    if (f.srv + n > per) {
        LOG_FIRST(4, "d3d12: descriptor ring wrapped within a frame");
        f.srv = 0;
    }
    uint32_t i = uint32_t(frame_ % kFrames) * per + f.srv;
    f.srv += n;
    return i;
}

void D3D12Backend::Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want) {
    if (cur == want) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = cur;
    b.Transition.StateAfter = want;
    cl_->ResourceBarrier(1, &b);
    cur = want;
}

// targets_ key of a surface's colour or depth target
uint64_t TargetMapKey(uint32_t data, bool depth) { return uint64_t(data) << 1 | (depth ? 1 : 0); }

// a resized target gives back its view and its resources
void D3D12Backend::ReleaseTarget(std::unordered_map<uint64_t, Target>::iterator it) {
    if (bound_rt_ == &it->second || bound_ds_ == &it->second) bound_rt_ = bound_ds_ = nullptr;
    (it->second.depth ? free_dsv_ : free_rtv_).push_back(it->second.view);
    CurrentFrame().garbage.push_back(it->second.res);
    if (it->second.fb) CurrentFrame().garbage.push_back(it->second.fb);
    targets_.erase(it);
}

// the host texture of a new target, at render scale or the extension's; the scene and its depth multisampled
bool D3D12Backend::CreateTargetResource(Target& t, const Surface& s) {
    float sc = scale_;
    if (ext_) ext_->MakeTarget(s, t.depth, t.gw, t.gh, sc, t.fmt);
    t.w = std::max(1u, uint32_t(std::lround(t.gw * sc)));
    t.h = std::max(1u, uint32_t(std::lround(t.gh * sc)));
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(DXGI_FORMAT_UNKNOWN, t.w, t.h);
    // the game's small maps and blur chain stay as they are
    td.SampleDesc.Count = t.gw == guest_w_ && t.gh == guest_h_ ? msaa_ : 1;
    D3D12_CLEAR_VALUE cv{};
    if (t.depth) {
        td.Format = SceneDepthResourceFormat();
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        cv.Format = SceneDepthDsvFormat();
        cv.DepthStencil.Depth = 1;
        t.state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    } else {
        td.Format = t.fmt;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        cv.Format = td.Format;
        t.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }
    if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, t.state, &cv, IID_PPV_ARGS(&t.res)))) {
        LOGE("d3d12: no %ux%u target with %u samples", t.w, t.h, td.SampleDesc.Count);
        return false;
    }
    return true;
}

// a view from the free pool, cleared; false when the pool is empty
bool D3D12Backend::CreateTargetView(Target& t) {
    auto& pool = t.depth ? free_dsv_ : free_rtv_;
    if (pool.empty()) return false;
    t.view = pool.back();
    pool.pop_back();
    if (t.depth) {
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = SceneDepthDsvFormat();
        bool ms = Ms(t) > 1;
        dv.ViewDimension = ms ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
        dev_->CreateDepthStencilView(t.res.Get(), &dv, Cpu(dsv_heap_.Get(), t.view, dsv_inc_));
        float one = 1;
        cl_->ClearDepthStencilView(Cpu(dsv_heap_.Get(), t.view, dsv_inc_),
                                   D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, one, 0, 0, nullptr);
    } else {
        dev_->CreateRenderTargetView(t.res.Get(), nullptr, Cpu(rtv_heap_.Get(), t.view, rtv_inc_));
        float black[4] = {0, 0, 0, 0};
        cl_->ClearRenderTargetView(Cpu(rtv_heap_.Get(), t.view, rtv_inc_), black, 0, nullptr);
    }
    return true;
}

// alt: the extension's bits of the key
D3D12Backend::TargetSlot D3D12Backend::FindTargetSlot(const Surface& s, bool depth, uint64_t alt) {
    TargetSlot slot;
    slot.data = mem::VirtualFromPhysical(s.data);
    slot.key = TargetMapKey(slot.data, depth) | alt;
    SurfaceSize(s, slot.gw, slot.gh);
    slot.it = targets_.find(slot.key);
    slot.sized = slot.it != targets_.end() && slot.it->second.gw == slot.gw && slot.it->second.gh == slot.gh;
    return slot;
}

// the surface's target at its size, null when there is none
Target* D3D12Backend::FindTarget(const Surface& s, bool depth) {
    if (!s.header) return nullptr;
    uint64_t alt = 0;
    if (ext_ && !ext_->TargetKey(s, depth, alt)) return nullptr;
    TargetSlot slot = FindTargetSlot(s, depth, alt);
    if (!slot.sized) return nullptr;
    return &slot.it->second;
}

// the surface's target, made again at its size when that changed
Target* D3D12Backend::EnsureTarget(const Surface& s, bool depth) {
    if (!s.header) return nullptr;
    uint64_t alt = 0;
    if (ext_ && !ext_->TargetKey(s, depth, alt)) return nullptr;
    TargetSlot slot = FindTargetSlot(s, depth, alt);
    if (slot.sized) return &slot.it->second;
    if (slot.it != targets_.end()) ReleaseTarget(slot.it);
    Target t;
    t.depth = depth;
    t.gw = slot.gw;
    t.gh = slot.gh;
    if (!CreateTargetResource(t, s)) return nullptr;
    g_perf.targets++;
    // an empty pool drops the new resource with t
    if (!CreateTargetView(t)) return nullptr;
    t.data = slot.data;
    t.bytes = GuestPitch(slot.gw) * slot.gh;
    if (depth) t.bytes = slot.gw * slot.gh * 4;
    t.epoch = DirtyEpoch(slot.data);
    t.sig = MemSig(slot.data, t.bytes);
    Target& ref = targets_[slot.key];
    ref = std::move(t);
    return &ref;
}

// the sample count the adapter has for the scene's formats, the one asked for or the next under it
uint32_t D3D12Backend::Samples(uint32_t want) {
    uint32_t n = std::clamp(want, 1u, 8u);
    auto has = [&](DXGI_FORMAT f) {
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{f, n};
        HRESULT hr = dev_->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof(q));
        return SUCCEEDED(hr) && q.NumQualityLevels;
    };
    while (n > 1 && !(has(kBgra) && has(SceneDepthDsvFormat()))) n--;
    LOGI("d3d12: MSAA %ux (asked %u)", n, want);
    return n;
}

bool D3D12Backend::BindTargets(const State& s) {
    if (pause_active_ && pause_flash_) {
        Transition(pause_output_.res.Get(), pause_output_.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        auto handle = Cpu(rtv_heap_.Get(), pause_output_.view, rtv_inc_);
        cl_->OMSetRenderTargets(1, &handle, FALSE, nullptr);
        bound_rt_ = &pause_output_; bound_ds_ = nullptr;
        return true;
    }
    Target* rt = EnsureTarget(s.rt, false);
    Target* ds = s.rs[kRsZEnable] || s.rs[kRsStencilEnable] ? EnsureTarget(s.zs, true) : nullptr;
#ifdef BLACK_ENABLE_FSR
    if (fsr_drawing_hud_) { rt = &fsr_present_target_; ds = nullptr; }
#endif
    if (rt && ds && (rt->w != ds->w || rt->h != ds->h || Ms(*rt) != Ms(*ds))) ds = nullptr;
    if (!rt && !ds) return false;
    if (rt) {
#ifdef BLACK_ENABLE_FSR
        if (!fsr_drawing_hud_)
#endif
        if (LatchCpuWrite(*rt)) UploadTarget(*rt, s.rt);
        Transition(rt->res.Get(), rt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        rt->drawn = true;
    }
    if (ds) {
        Transition(ds->res.Get(), ds->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        ds->drawn = true;
    }
    if (rt != bound_rt_ || ds != bound_ds_) {
        D3D12_CPU_DESCRIPTOR_HANDLE rh = rt ? Cpu(rtv_heap_.Get(), rt->view, rtv_inc_) : D3D12_CPU_DESCRIPTOR_HANDLE{};
        D3D12_CPU_DESCRIPTOR_HANDLE dh = ds ? Cpu(dsv_heap_.Get(), ds->view, dsv_inc_) : D3D12_CPU_DESCRIPTOR_HANDLE{};
        cl_->OMSetRenderTargets(rt ? 1 : 0, rt ? &rh : nullptr, FALSE, ds ? &dh : nullptr);
        bound_rt_ = rt;
        bound_ds_ = ds;
    }
    return true;
}

// a depth buffer drawn as colour into another depth buffer's memory: copied as depth
bool D3D12Backend::DepthCopy(const State& s) {
    TextureDesc d;
    if (!s.rt.header || !s.textures[0] || !Describe(s.textures[0], d) || Format(d.format).depth || d.cube ||
        d.depth != 1) {
        return false;
    }
    auto di = targets_.find(TargetMapKey(mem::VirtualFromPhysical(s.rt.data), true));
    auto si = targets_.find(TargetMapKey(d.data, true));
    if (di == targets_.end() || si == targets_.end() || di == si) return false;
    Target& dst = di->second;
    Target& src = si->second;
    D3D12_RESOURCE_STATES* st;
    ID3D12Resource* from = Flat(src, st);
    if (!from) return false;
    if (cap_) fprintf(cap_, "%04u depth copy %08X to %08X\n", cap_i_++, src.data, dst.data);
    Transition(from, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(dst.res.Get(), dst.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    if (!DepthPass(from, 1, Cpu(dsv_heap_.Get(), dst.view, dsv_inc_), dst.w, dst.h, Ms(dst))) return false;
    dst.drawn = true;
    return true;
}

// DepthPass's pipeline, kept in blit_psos_: writes depth only, always passing; null when it can't be made
ID3D12PipelineState* D3D12Backend::EnsureDepthCopyPipeline(bool ms, uint32_t samples) {
    auto& pso = blit_psos_[~(uint64_t(ms) | uint64_t(samples) << 1)];
    if (pso) return pso.Get();
    std::string hlsl = std::string(ms ? "#define MS\n" : "") + kDepthHlsl;
    uint64_t hash;
    ID3DBlob* vs = Compile(hlsl, "vs", "vs_5_0", hash);
    ID3DBlob* ps = Compile(hlsl, "psmain", "ps_5_0", hash);
    if (!vs || !ps) return nullptr;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = root_.Get();
    p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    p.SampleMask = UINT_MAX;
    p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    p.RasterizerState.DepthClipEnable = TRUE;
    p.DepthStencilState.DepthEnable = TRUE;
    p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.DSVFormat = SceneDepthDsvFormat();
    p.SampleDesc.Count = samples;
    if (FAILED(dev_->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&pso)))) return nullptr;
    return pso.Get();
}

// src's depth over the w x h depth target at dh, a multisampled src's first sample
bool D3D12Backend::DepthPass(ID3D12Resource* src, uint32_t src_samples, D3D12_CPU_DESCRIPTOR_HANDLE dh, uint32_t w,
                             uint32_t h, uint32_t samples) {
    bool ms = src_samples > 1;
    ID3D12PipelineState* pso = EnsureDepthCopyPipeline(ms, samples);
    if (!pso) return false;
    cl_->OMSetRenderTargets(0, nullptr, FALSE, &dh);
    SetFullViewport(w, h);
    uint32_t slot = AllocSrvSlots(1);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = SceneDepthSrvFormat();
    sv.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (!ms) sv.Texture2D.MipLevels = 1;
    dev_->CreateShaderResourceView(src, &sv, Cpu(srv_heap_.Get(), slot, srv_inc_));
    Alloc cb = Upload(256, 256);
    DrawFullScreen(pso, cb.gpu, slot);
    bound_rt_ = bound_ds_ = nullptr;
    return true;
}

#ifdef BLACK_ENABLE_FSR
float D3D12Backend::SceneRenderScale() const {
    if (!fsr_quality_ || !fsr_test_enabled_) return app::RenderScale(guest_h_);
    constexpr float ratios[] = {1.f, 1.5f, 1.7f, 2.f};
    const float fraction = fsr_render_percent_ ? float(fsr_render_percent_) / 100.f : 1.f / ratios[fsr_quality_];
    return std::max(float(bb_h_) / guest_h_ * fraction, .1f);
}

void D3D12Backend::updateFsrProvider() {
    auto next = mods::Service<FSRProvider>("graphics.upscaling.1");
    if (next == m_FsrProvider) return;
    if (m_Upscaler) {
        Flush();
        game::g_fsr_available = false;
        UpdateFsrQuality();
        m_Upscaler.reset();
    }
    m_FsrProvider = std::move(next);
    game::PublishFsrProviders({});
    if (!m_FsrProvider) return;
    m_Upscaler.reset(m_FsrProvider->create());
    game::g_fsr_available = false;
    game::g_fsr_active = false;
    game::PublishFsrProviders({});
    auto bundled_fsr = app::ExeDir() / "amd_fidelityfx_upscaler_dx12.dll";
    const wchar_t* dll = _wgetenv(L"BLACK_FSR_DLL");
    if (!dll && std::filesystem::exists(bundled_fsr)) dll = bundled_fsr.c_str();
    if (dll) {
        if (m_Upscaler->load(dev_.Get(), dll)) {
            const bool inputs_ready = fsr_inputs_.Initialize(dev_.Get());
            if (!inputs_ready) LOGR("FSR camera input shader unavailable");
            std::vector<std::string> names;
            for (const auto& version : m_Upscaler->versions()) {
                LOGR("FSR provider: %016llx %s", (unsigned long long)version.ID, version.Name.c_str());
                names.push_back(version.Name);
            }
            game::PublishFsrProviders(std::move(names));
            game::g_fsr_available = inputs_ready && !m_Upscaler->versions().empty();
        } else LOGR("FSR unavailable: %s", m_Upscaler->error().c_str());
    }
}

void D3D12Backend::UpdateFsrQuality() {
    if (!m_Upscaler) return;
    const char* override_name = std::getenv("BLACK_FSR_PROVIDER");
    const std::string requested = override_name ? override_name : game::Opt().fsr_provider;
    uint64_t provider = 0;
    if (game::g_fsr_available) {
        for (const auto& version : m_Upscaler->versions()) {
            if ((requested.empty() && !provider) || version.Name == requested) provider = version.ID;
        }
    }
    uint32_t quality = provider ? std::min(game::Opt().fsr_quality, 3u) : 0;
    uint32_t percent = game::Opt().fsr_render_percent ? std::clamp(game::Opt().fsr_render_percent, 25u, 100u) : 0;
    if (fsr_selection_initialized_ && percent == fsr_render_percent_ && quality == fsr_quality_ && provider == fsr_test_provider_ &&
        requested == fsr_requested_provider_) return;
    fsr_selection_initialized_ = true;
    fsr_requested_provider_ = requested;
    if (fsr_test_output_) Submit(true);
    m_Upscaler->resetContext();
    fsr_test_output_.Reset();
    fsr_present_target_.res.Reset();
    fsr_test_width_ = fsr_test_height_ = fsr_output_width_ = fsr_output_height_ = 0;
    fsr_dispatch_frame_ = fsr_present_frame_ = UINT64_MAX;
    fsr_camera_ = {}; fsr_history_valid_ = false; fsr_input_textures_ = {};
    fsr_jitter_ = {}; fsr_frame_jitter_ = {};
    fsr_quality_ = quality;
    fsr_render_percent_ = percent;
    fsr_test_provider_ = provider;
    fsr_present_requested_ = quality || std::getenv("BLACK_FSR_PRESENT");
    fsr_test_enabled_ = provider && (fsr_present_requested_ || std::getenv("BLACK_FSR_TEST"));
    game::g_fsr_active = quality && fsr_test_enabled_;
    LOGR("FSR selection: %s, quality %u, render-percent=%u (0=preset), available=%u", requested.empty() ? "auto" : requested.c_str(), quality, percent, unsigned(provider != 0));
}

std::array<float, 2> D3D12Backend::FSRSceneJitter(const State& s, const Target* target) const {
    // The guest ping-pongs scene color targets while sharing the camera depth.
    // Matching last frame's color address leaves the next world's draws unjittered
    // and starts jittering only after its temporal checkpoint updates that address.
    if (pause_active_ || !fsr_test_enabled_ || fsr_after_hud_ || !target || s.zs.data != fsr_scene_ds_ ||
        target->w != fsr_camera_.width || target->h != fsr_camera_.height) return {};
    return {fsr_jitter_.X, fsr_jitter_.Y};
}

void D3D12Backend::FSRTimestamp(uint32_t stage, bool end) {
    static const bool enabled = std::getenv("BLACK_FSR_PROFILE") || std::getenv("BLACK_DXR_PROFILE");
    if (!enabled || presents_ % 120 || stage >= 4) return;
    auto& slot = CurrentFrame();
    const uint32_t bit = 1u << stage;
    if ((end && (!(slot.fsr_started & bit) || (slot.fsr_finished & bit))) ||
        (!end && (slot.fsr_started & bit))) return;
    if (!fsr_timestamp_frequency_ && FAILED(queue_->GetTimestampFrequency(&fsr_timestamp_frequency_))) return;
    if (!slot.fsr_timestamps) {
        D3D12_QUERY_HEAP_DESC desc{}; desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; desc.Count = 8;
        if (FAILED(dev_->CreateQueryHeap(&desc, IID_PPV_ARGS(&slot.fsr_timestamps)))) return;
    }
    if (!slot.fsr_timings) {
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
        auto desc = BufferDesc(8 * sizeof(uint64_t));
        if (FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr,IID_PPV_ARGS(&slot.fsr_timings)))) return;
    }
    cl_->EndQuery(slot.fsr_timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, stage * 2 + unsigned(end));
    if (end) {
        cl_->ResolveQueryData(slot.fsr_timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, stage * 2, 2,
                              slot.fsr_timings.Get(), stage * 2 * sizeof(uint64_t));
        slot.fsr_finished |= bit;
    } else { slot.fsr_started |= bit; slot.fsr_profile_frame = presents_; }
}

void D3D12Backend::CaptureFsrAlpha(const State& s, bool after) {
    if (!fsr_test_enabled_) return;
    auto* target = FindTarget(s.rt, false);
    if (!target || target->gw != guest_w_ || target->gh != guest_h_) return;
    auto& slot = CurrentFrame();
    if (after && (slot.fsr_alpha_begin != presents_ || slot.fsr_alpha_rt != target->data)) return;
    D3D12_RESOURCE_STATES* source_state = nullptr;
    ID3D12Resource* source = Flat(*target, source_state);
    if (!source) return;
    if (after) {
        if (!slot.fsr_opaque || slot.fsr_opaque->GetDesc().Width != target->w ||
            slot.fsr_opaque->GetDesc().Height != target->h) return;
        if (!slot.fsr_reactive || slot.fsr_reactive->GetDesc().Width != target->w || slot.fsr_reactive->GetDesc().Height != target->h) {
            if (slot.fsr_reactive) slot.garbage.push_back(std::move(slot.fsr_reactive));
            auto desc = Texture2DDesc(DXGI_FORMAT_R8_UNORM, target->w, target->h);
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
            if (FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                    nullptr,IID_PPV_ARGS(&slot.fsr_reactive)))) return;
            slot.fsr_reactive_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
        auto old_state = *source_state;
        cl_->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        Transition(source, *source_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Transition(slot.fsr_reactive.Get(), slot.fsr_reactive_state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        FSRTimestamp(1, false);
        if (m_Upscaler->generateReactive(cl_.Get(), slot.fsr_opaque.Get(), source, slot.fsr_reactive.Get(),
                                  target->w, target->h, uint32_t(frame_ % kFrames))) {
            Transition(slot.fsr_reactive.Get(), slot.fsr_reactive_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            slot.fsr_alpha_end = presents_;
        } else LOG_FIRST(3, "FSR reactive mask: %s", m_Upscaler->error().c_str());
        FSRTimestamp(1, true);
        Transition(source, *source_state, old_state);
        Begin();
        bound_rt_ = bound_ds_ = nullptr;
        return;
    }
    auto& snapshot = slot.fsr_opaque;
    auto& snapshot_state = slot.fsr_opaque_state;
    auto desc = source->GetDesc();
    if (desc.SampleDesc.Count != 1 || desc.MipLevels != 1 || desc.DepthOrArraySize != 1) return;
    if (!snapshot || snapshot->GetDesc().Width != desc.Width || snapshot->GetDesc().Height != desc.Height ||
        snapshot->GetDesc().Format != desc.Format) {
        if (snapshot) slot.garbage.push_back(std::move(snapshot));
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        if (FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr,IID_PPV_ARGS(&snapshot)))) return;
        snapshot_state = D3D12_RESOURCE_STATE_COPY_DEST;
    }
    auto old_state = *source_state;
    cl_->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    Transition(source, *source_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(snapshot.Get(), snapshot_state, D3D12_RESOURCE_STATE_COPY_DEST);
    FSRTimestamp(0, false);
    cl_->CopyResource(snapshot.Get(), source);
    FSRTimestamp(0, true);
    Transition(snapshot.Get(), snapshot_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Transition(source, *source_state, old_state);
    bound_rt_ = bound_ds_ = nullptr;
    slot.fsr_alpha_begin = presents_; slot.fsr_alpha_end = UINT64_MAX; slot.fsr_alpha_rt = target->data;
    slot.fsr_ray_reactive_frame = UINT64_MAX;
}

void D3D12Backend::TestFsrScene(Target& target) {
    // Camera-only vectors remain experimental for animated objects.
    if (fsr_present_target_.res == fsr_test_output_)
        fsr_test_output_state_ = fsr_present_target_.state;
    if (target.w < 16 || target.h < 16 || fsr_camera_.mission < 0) return;
    const float output_scale = float(bb_h_) / guest_h_;
    const uint32_t width = fsr_quality_ ? std::max(16u, uint32_t(std::lround(target.gw * output_scale))) : target.w * 4 / 3;
    const uint32_t height = fsr_quality_ ? std::max(16u, uint32_t(std::lround(target.gh * output_scale))) : target.h * 4 / 3;
    if (fsr_test_width_ != target.w || fsr_test_height_ != target.h || fsr_output_width_ != width || fsr_output_height_ != height) {
        if (fsr_test_output_) Submit(true); // Context resources cannot be replaced in flight.
        m_Upscaler->resetContext();
        fsr_test_output_.Reset();
        fsr_test_width_ = fsr_test_height_ = 0;
        if (!m_Upscaler->configure(fsr_test_provider_, target.w, target.h, width, height)) {
            LOGR("FSR test: %s", m_Upscaler->error().c_str()); fsr_test_enabled_ = false; game::g_fsr_active = false; return;
        }
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        auto desc = Texture2DDesc(DXGI_FORMAT_R16G16B16A16_FLOAT, width, height);
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        auto hr = dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&fsr_test_output_));
        if (FAILED(hr)) { LOGR("FSR test: output allocation failed %08lx", hr); fsr_test_enabled_ = false; game::g_fsr_active = false; return; }
        fsr_test_output_state_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        fsr_test_width_ = target.w; fsr_test_height_ = target.h;
        fsr_output_width_ = width; fsr_output_height_ = height;
        fsr_history_valid_ = false;
        LOGR("FSR scene: provider %016llx, %ux%u -> %ux%u", (unsigned long long)fsr_test_provider_, target.w, target.h, width, height);
    }
    D3D12_RESOURCE_STATES* color_state = nullptr;
    ID3D12Resource* color = Flat(target, color_state);
    if (!color) return;
    auto old_color_state = *color_state;
    Transition(color, *color_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Transition(fsr_test_output_.Get(), fsr_test_output_state_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    FSRFrame frame;
    frame.Sharpness = float(std::min(game::Opt().fsr_sharpness, 100u)) / 100.f;
    frame.Color = color; frame.Depth = fsr_input_textures_.depth; frame.Motion = fsr_input_textures_.motion;
    frame.Output = fsr_test_output_.Get();
    frame.Composition = fsr_input_textures_.composition;
    auto& alpha = CurrentFrame();
    if (alpha.fsr_alpha_end == presents_ && alpha.fsr_alpha_rt == target.data && alpha.fsr_reactive &&
        alpha.fsr_reactive->GetDesc().Width == target.w && alpha.fsr_reactive->GetDesc().Height == target.h)
        frame.Reactive = alpha.fsr_ray_reactive_frame == presents_ && alpha.fsr_ray_reactive ?
            alpha.fsr_ray_reactive.Get() : alpha.fsr_reactive.Get();
    frame.JitterX = fsr_frame_jitter_[0]; frame.JitterY = fsr_frame_jitter_[1];
    frame.Width = target.w; frame.Height = target.h; frame.OutputWidth = width; frame.OutputHeight = height;
    auto now = std::chrono::steady_clock::now();
    float elapsed = fsr_test_time_.time_since_epoch().count() ? std::chrono::duration<float,std::milli>(now-fsr_test_time_).count() : 1000.f/15;
    fsr_test_time_ = now;
    frame.Milliseconds = std::clamp(elapsed, 1.f, 1000.f);
    const bool dispatch_gap = fsr_dispatch_frame_ == UINT64_MAX || fsr_dispatch_frame_ + 1 != presents_;
    frame.Reset = !fsr_history_valid_ || dispatch_gap || elapsed > 1000;
    if (frame.Reset)
        LOGR("FSR history reset: camera=%u dispatch-gap=%u elapsed=%.1f ms", unsigned(fsr_history_valid_), unsigned(dispatch_gap), elapsed);
    const auto& p = fsr_camera_.projection;
    frame.NearPlane = -p[4]/p[5]; frame.FarPlane = -p[4]/(p[5]-1);
    frame.VerticalFOV = 2*std::atan(std::abs(p[1]));
    alpha.fsr_profile_width = target.w; alpha.fsr_profile_height = target.h;
    FSRTimestamp(3, false);
    bool dispatched = m_Upscaler->dispatch(cl_.Get(), frame);
    FSRTimestamp(3, true);
    if (!dispatched) {
        LOGR("FSR scene dispatch failed: %s", m_Upscaler->error().c_str()); fsr_test_enabled_ = false; game::g_fsr_active = false;
    } else if (presents_ % 120 == 0) {
        Frame& slot = CurrentFrame();
        if (!slot.fsr_readback) {
            D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
            D3D12_RESOURCE_DESC buffer{}; buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = 16*256; buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = buffer.SampleDesc.Count = 1;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            dev_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&slot.fsr_readback));
        }
        if (slot.fsr_readback) {
            Transition(fsr_test_output_.Get(), fsr_test_output_state_, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION source{fsr_test_output_.Get(),D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            D3D12_TEXTURE_COPY_LOCATION dest{slot.fsr_readback.Get(),D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
            dest.PlacedFootprint.Footprint = {DXGI_FORMAT_R16G16B16A16_FLOAT,16,16,1,256};
            D3D12_BOX box{width/2-8,height/2-8,0,width/2+8,height/2+8,1};
            cl_->CopyTextureRegion(&dest,0,0,0,&source,&box);
            slot.fsr_readback_pending = true; slot.fsr_readback_frame = presents_;
        }
    }
    Transition(color, *color_state, old_color_state);
}
#endif

// Applies scene effects using the ordered camera packet from d3d::Occlusion.
void D3D12Backend::RasterTimestamp(uint32_t stage, bool end) {
    if (!cap_ || stage >= 4) return;
    auto& slot = CurrentFrame();
    const uint32_t bit = 1u << stage;
    if ((end && (!(slot.raster_started & bit) || (slot.raster_finished & bit))) ||
        (!end && (slot.raster_started & bit))) return;
    if (!raster_timestamp_frequency_ && FAILED(queue_->GetTimestampFrequency(&raster_timestamp_frequency_))) return;
    if (!slot.raster_timestamps) {
        D3D12_QUERY_HEAP_DESC desc{}; desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; desc.Count = 8;
        if (FAILED(dev_->CreateQueryHeap(&desc, IID_PPV_ARGS(&slot.raster_timestamps)))) return;
    }
    if (!slot.raster_timings) {
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
        auto desc = BufferDesc(8 * sizeof(uint64_t));
        if (FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr,IID_PPV_ARGS(&slot.raster_timings)))) return;
    }
    cl_->EndQuery(slot.raster_timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, stage * 2 + unsigned(end));
    if (end) {
        cl_->ResolveQueryData(slot.raster_timestamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, stage * 2, 2,
                              slot.raster_timings.Get(), stage * 2 * sizeof(uint64_t));
        slot.raster_finished |= bit;
    } else { slot.raster_started |= bit; slot.raster_profile_frame = presents_; slot.raster_capture_dir = cap_dir_; }
}

bool D3D12Backend::RenderRasterVolume(Target& rt,Target& ds,ID3D12Resource* shadow,float* c,const D3D12_RECT& rect) {
    const uint32_t width=(rt.w+1)/2,height=(rt.h+1)/2;
    constexpr uint32_t first=kRtvCount+kFrames+kAoTargets+kOutTargets+kSmaaTargets;
    if(!volume_targets_[0]||!volume_targets_[1]||volume_width_!=width||volume_height_!=height) {
        for(unsigned i=0;i<2;++i) {
            ComPtr<ID3D12Resource> resource;
            auto desc=Texture2DDesc(DXGI_FORMAT_R16G16B16A16_FLOAT,width,height);
            desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
            if(FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&resource))))return false;
            if(volume_targets_[i])CurrentFrame().garbage.push_back(volume_targets_[i]);
            volume_targets_[i]=std::move(resource);volume_states_[i]=D3D12_RESOURCE_STATE_RENDER_TARGET;
            dev_->CreateRenderTargetView(volume_targets_[i].Get(),nullptr,Cpu(rtv_heap_.Get(),first+i,rtv_inc_));
        }
        volume_width_=width;volume_height_=height;
    }
    c[272]=float(width);c[273]=float(height);c[274]=float(rt.w)/width;c[275]=float(rt.h)/height;
    D3D12_RECT volume_rect{0,0,LONG(width),LONG(height)};
    Transition(volume_targets_[0].Get(),volume_states_[0],D3D12_RESOURCE_STATE_RENDER_TARGET);
    AoPass integrate{.entry="volume_integrate",.out=DXGI_FORMAT_R16G16B16A16_FLOAT,
        .rtv=Cpu(rtv_heap_.Get(),first,rtv_inc_),.depth=ds.res.Get(),.ms_depth=Ms(ds)>1,.shadow=shadow};
    if(!OcclusionPass(integrate,c,volume_rect,width,height))return false;
    for(unsigned axis=0;axis<2;++axis) {
        unsigned source=axis,destination=1-axis;
        Transition(volume_targets_[source].Get(),volume_states_[source],D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Transition(volume_targets_[destination].Get(),volume_states_[destination],D3D12_RESOURCE_STATE_RENDER_TARGET);
        AoPass filter{.entry="volume_filter",.out=DXGI_FORMAT_R16G16B16A16_FLOAT,
            .rtv=Cpu(rtv_heap_.Get(),first+destination,rtv_inc_),.color=volume_targets_[source].Get(),
            .color_format=DXGI_FORMAT_R16G16B16A16_FLOAT,.step_x=axis?0.f:1.f,.step_y=axis?1.f:0.f};
        if(!OcclusionPass(filter,c,volume_rect,width,height))return false;
    }
    Transition(volume_targets_[0].Get(),volume_states_[0],D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(rt.res.Get(),rt.state,D3D12_RESOURCE_STATE_RENDER_TARGET);
    AoPass composite{.entry="volume_composite",.out=rt.fmt,.samples=Ms(rt),.blend=true,
        .rtv=Cpu(rtv_heap_.Get(),rt.view,rtv_inc_),.depth=ds.res.Get(),.ms_depth=Ms(ds)>1,
        .color=volume_targets_[0].Get(),.color_format=DXGI_FORMAT_R16G16B16A16_FLOAT};
    return OcclusionPass(composite,c,rect,rt.w,rt.h);
}

void LightToView(const std::array<uint32_t, 26>&, const float*, float (&)[7][4]);

void D3D12Backend::ScreenEffects(const State& s, Target& rt, Target& ds, const float* p) {
    D3D12_RECT rect = ViewRect(s.viewport, rt);
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;
    if(cap_) Capture(rt,"before_raster_effects",rt.range);
    D3D12_RESOURCE_STATES* source_state = nullptr;
    cl_->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    ID3D12Resource* source = Flat(rt, source_state);
    if (!source) return;
    auto desc = source->GetDesc();
    if (!screen_source_ || screen_source_->GetDesc().Width != desc.Width ||
        screen_source_->GetDesc().Height != desc.Height || screen_source_->GetDesc().Format != desc.Format) {
        ComPtr<ID3D12Resource> replacement;
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&replacement)))) return;
        if (screen_source_) CurrentFrame().garbage.push_back(screen_source_);
        screen_source_ = std::move(replacement);
        screen_source_state_ = D3D12_RESOURCE_STATE_COPY_DEST;
    }
    Transition(source, *source_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(screen_source_.Get(), screen_source_state_, D3D12_RESOURCE_STATE_COPY_DEST);
    RasterTimestamp(0, false);
    cl_->CopyResource(screen_source_.Get(), source);
    RasterTimestamp(0, true);
    Transition(screen_source_.Get(), screen_source_state_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(ds.res.Get(), ds.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(rt.res.Get(), rt.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    float c[kAoConstants];
    OcclusionConstants(s.viewport, rect, p, c);
#ifdef BLACK_ENABLE_FSR
    auto jitter = FSRSceneJitter(s, &rt);
    c[6] = jitter[0]; c[7] = jitter[1];
#endif
    std::copy_n(p+16, 3, c+24);
    c[27] = p[19];
    // Reuse the parsed map placement rather than guessing a sun position from
    // screen brightness. This path is also available on non-DXR devices.
    static std::unordered_map<int, std::vector<d3d::MapCelestial>> lights;
    int mission = int(p[36]);
    auto [entry, inserted] = lights.try_emplace(mission);
    if (inserted && mission >= 0 && mission <= 8 && mission != 2) {
        for (int unit = 1; unit <= 99; ++unit) {
            char path[80];
            std::snprintf(path, sizeof(path), "D:\\levels\\level_%02d\\Unit_%02d.bin", mission, unit);
            std::vector<uint8_t> data;
            if (!kernel::ReadGameFile(path, data)) break;
            for(auto& [hash,name]:d3d::ReadMapTextureNames(data)) {
                auto [it,added]=map_texture_names_.try_emplace(hash,name);
                if(!added && it->second!=name) it->second="(multiple asset names)";
            }
            auto found = d3d::ReadMapCelestials(data);
            entry->second.insert(entry->second.end(), found.begin(), found.end());
        }
    }
    bool moon = false;
    if (c[27] != 0) d3d::MapLightDirection(entry->second, p+20, c+24, &moon);
    float length = std::sqrt(c[24]*c[24]+c[25]*c[25]+c[26]*c[26]);
    if (std::isfinite(length) && length > 1e-6f) for (int i=24;i<27;++i) c[i]/=length;
    else c[27] = 0;
    c[28] = moon ? .55f : 1.f; c[29] = moon ? .70f : .85f; c[30] = moon ? 1.f : .60f;
    c[31] = moon ? .12f : .4f;
    std::copy_n(c+24,4,water_light_);
    std::copy_n(c+28,4,water_light_color_);
    c[32] = std::min(game::Opt().shader_saturation, 200u) / 100.f;
    c[34] = s.viewport.max_z;
    const auto& effects = game::Opt();
    c[36] = std::min(effects.shader_shadows, 200u) / 100.f;
    c[37] = std::min(effects.shader_reflections, 200u) / 100.f;
    c[38] = std::min(effects.shader_bounce, 200u) / 100.f;
    c[39] = std::min(effects.shader_shafts, 200u) / 100.f;
    if(effects.shader_preset==2 && game::g_raytracing_available.load()) {
        if(effects.raytraced_shadows)c[36]=0;
        if(effects.raytraced_reflections)c[37]=0;
        if(effects.raytraced_gi)c[38]=0;
        if(effects.raytraced_volumetrics)c[39]=0;
    }
        c[68] = float(std::min(effects.shader_shadow_softness,4u));
    c[69] = float(std::clamp(effects.shader_volume_steps,8u,96u));
    c[70] = float(std::clamp(effects.shader_volume_distance,20u,200u));
    c[71] = effects.shader_volume_smoothing ? 1.f : 0.f;
    c[66] = (moon ? .008f : .012f) * std::min(effects.shader_volume_density,200u)/100.f;
    c[72] = float(std::clamp(effects.shader_reflection_steps,8u,96u));
    c[73] = float(std::clamp(effects.shader_reflection_distance,2u,40u));
    c[74] = float(std::clamp(effects.shader_bounce_samples,4u,32u));
    c[75] = float(std::clamp(effects.shader_bounce_radius,1u,10u));
    // Sample count is uniform. Build directions once on the CPU instead of
    // evaluating two transcendental functions per sample at every pixel.
    for(unsigned i=0;i<unsigned(c[74]);++i) {
        const float angle=float(i)*6.28318530718f/c[74];
        c[76+i*2]=std::cos(angle);
        c[77+i*2]=std::sin(angle);
    }
    struct LocalCandidate { std::array<float,4> position,color; float score; std::array<float,4> direction{0,0,0,-1},shape{}; };
    std::vector<LocalCandidate> candidates;
    if(bulb_mission_!=mission){bulb_positions_.clear();bulb_seen_.clear();bulb_mission_=mission;}
    if(game::Opt().shader_local_lights) {
        for(size_t lamp=0;lamp<bulb_positions_.size();++lamp) {
            const auto& bulb=bulb_positions_[lamp];
            float position[3]={};
            for(int axis=0;axis<3;++axis)position[axis]=bulb[0]*p[20+axis]+bulb[1]*p[24+axis]+bulb[2]*p[28+axis]+p[32+axis];
            float x=position[0],y=position[1],z=position[2];
            if(!std::isfinite(z)||z < -12||z>100) continue;
            candidates.push_back({{x,y,z,12},{1,.82f,.58f,1.f},x*x+y*y+z*z});
        }
        if(bulb_frame_==presents_) for(const auto& raw:raster_native_lights_) {
            if(raw[0]!=1 && raw[0]!=2) continue;
            float light[7][4]={};LightToView(raw,p+20,light);
            bool valid=true;for(auto& row:light)for(float v:row)valid&=std::isfinite(v);
            if(!valid||light[3][3]<=0||light[3][2]+light[3][3]<=0) continue;
            float distance=light[3][0]*light[3][0]+light[3][1]*light[3][1]+light[3][2]*light[3][2];
            LocalCandidate candidate{{light[3][0],light[3][1],light[3][2],std::min(light[3][3],30.f)},
                {std::max(0.f,light[0][0]),std::max(0.f,light[0][1]),std::max(0.f,light[0][2]),std::max(.01f,light[4][3])},distance};
            candidate.shape={std::max(0.f,light[5][0]),std::max(0.f,light[5][1]),std::max(0.f,light[5][2]),light[6][0]};
            if(raw[0]==2) {
                float length=std::sqrt(light[4][0]*light[4][0]+light[4][1]*light[4][1]+light[4][2]*light[4][2]);
                if(length<1e-6f||light[6][0]<light[6][1])continue;
                candidate.direction={light[4][0]/length,light[4][1]/length,light[4][2]/length,light[6][1]};
            }
            candidates.push_back(candidate);
        }
    }
    if(particle_light_mission_!=mission){particle_lights_.clear();stable_particle_lights_.clear();particle_radiance_.clear();particle_light_mission_=mission;}
    FilterParticleLights();
    if(game::Opt().shader_local_lights) {
        for(const auto& tracked:stable_particle_lights_) {
            const auto& emitter=tracked.light;
            std::array<float,4> position{};
            for(int axis=0;axis<3;++axis)position[axis]=emitter.position[0]*p[20+axis]+emitter.position[1]*p[24+axis]+emitter.position[2]*p[28+axis]+p[32+axis];
            position[3]=emitter.radius;
            if(position[2]+position[3]<=0)continue;
            float distance=position[0]*position[0]+position[1]*position[1]+position[2]*position[2];
            candidates.push_back({position,{emitter.color[0]*emitter.strength,emitter.color[1]*emitter.strength,emitter.color[2]*emitter.strength,1},distance/std::max(1.f,emitter.strength)});
        }
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){return a.score<b.score;});
    c[140]=float(std::min<size_t>(8,candidates.size()));
    c[141]=std::min(game::Opt().shader_local_lights,200u)/100.f;
    c[142]=std::min(game::Opt().shader_local_fog,200u)/100.f;
    c[143]=(rt.fmt==DXGI_FORMAT_B8G8R8A8_UNORM || rt.fmt==DXGI_FORMAT_R8G8B8A8_UNORM) ? 1.f/255.f : 0.f;
    for(unsigned i=0;i<unsigned(c[140]);++i) {
        std::copy_n(candidates[i].position.data(),4,c+144+i*4);
        std::copy_n(candidates[i].color.data(),4,c+176+i*4);
        std::copy_n(candidates[i].direction.data(),4,c+208+i*4);
        if(candidates[i].shape[0]+candidates[i].shape[1]+candidates[i].shape[2]<=0)
            candidates[i].shape={1,0,5/(candidates[i].position[3]*candidates[i].position[3]),1};
        std::copy_n(candidates[i].shape.data(),4,c+240+i*4);
    }
    if(cap_) fprintf(cap_,"Raster local lights: %zu candidates, %.0f selected, %zu bulb draws\n",candidates.size(),c[140],bulb_frame_==presents_?bulb_positions_.size():0);
    ID3D12Resource* shadow = nullptr;
    Frame& frame = CurrentFrame();
    if (c[27] != 0 && frame.ray_generation == presents_ && frame.ray_vertex_count &&
        (c[36]>0 || c[39]>0)) {
        frame.ray_consumed = true;
        cl_->SOSetTargets(0, 0, nullptr);
        cl_->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        Transition(frame.ray_vertices.Get(), frame.ray_vertices_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Transition(frame.ray_count.Get(), frame.ray_count_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        DXRFrame input;
        input.Slot = uint32_t(frame_ % kFrames);
        input.ClipVertices = frame.ray_vertices.Get(); input.CaptureCount = frame.ray_count.Get();
        input.VertexCount = frame.ray_vertex_count; input.CaptureStride = frame.ray_capture_stride;
        input.GeometryRanges = frame.ray_ranges;
        input.AlphaCount = uint32_t(frame.ray_alpha_resources.size());
        for (unsigned i = 0; i < input.AlphaCount; ++i)
            input.AlphaTextures[i] = {frame.ray_alpha_resources[i].Get(), frame.ray_alpha_views[i]};
        std::copy_n(p, 6, input.Projection); std::copy_n(c+24, 3, input.Settings.LightDirection);
        RasterTimestamp(1, false);
        shadow = shadow_map_.Render(dev_.Get(), cl_.Get(), input, p+20, c+40,
            effects.shader_shadow_resolution, float(effects.shader_shadow_distance), effects.shader_shadow_coverage);
        RasterTimestamp(1, true);
        Begin(); // Restore the main root signature and descriptor heaps.
        c[64] = shadow ? 1.f : 0.f;
        c[65] = float(std::clamp(effects.shader_shadow_resolution,512u,4096u));
        c[66] = (moon ? .008f : .012f) * std::min(effects.shader_volume_density,200u)/100.f;
        c[67] = moon ? .18f : .65f;
        if (cap_) fprintf(cap_, "Raster shadow map: %u triangles, %zu material ranges, two %u cascades, active=%u\n",
            frame.ray_vertex_count/3, frame.ray_ranges.size(), unsigned(c[65]), unsigned(shadow != nullptr));
    }
    AoPass pass{.entry = "screen_effects", .out = rt.fmt, .samples = Ms(rt),
        .rtv = Cpu(rtv_heap_.Get(), rt.view, rtv_inc_), .depth = ds.res.Get(), .ms_depth = Ms(ds)>1,
        .shadow = shadow, .color = screen_source_.Get(), .color_format = rt.fmt};
    if(cap_) {
        fprintf(cap_,"VL target format=%u range=%.9g depth-format=%u\n",unsigned(rt.fmt),rt.range,unsigned(SceneDepthSrvFormat()));
        for(unsigned row=0;row<18;++row)fprintf(cap_,"VL constants[%u] %.9g %.9g %.9g %.9g\n",row,c[row*4],c[row*4+1],c[row*4+2],c[row*4+3]);
    }
    float directional_strength=c[39];
    c[39]=0;
    RasterTimestamp(2, false);
    if (OcclusionPass(pass, c, rect, rt.w, rt.h)) rt.drawn = true;
    RasterTimestamp(2, true);
    c[39]=directional_strength;
    if(cap_)Capture(rt,"without_volumes",rt.range);
    Transition(rt.res.Get(),rt.state,D3D12_RESOURCE_STATE_RENDER_TARGET);
    if((c[39]>0&&c[27]>0)|| (c[140]>0&&c[142]>0)) {
        RasterTimestamp(3,false);
        RenderRasterVolume(rt,ds,shadow,c,rect);
        RasterTimestamp(3,true);
    }
    if(cap_)Capture(rt,"with_volumes",rt.range);
    Transition(ds.res.Get(), ds.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    bound_rt_ = bound_ds_ = nullptr;
}

void D3D12Backend::Occlusion(const State& s, const float p[4 * kOcclusionRects]) {
    Target* rt = FindTarget(s.rt, false);
    Target* ds = FindTarget(s.zs, true);
    if (!OcclusionFits(rt, ds)) return;
    if(std::isfinite(p[4]) && std::isfinite(p[5]) && p[4]!=0) {
        std::copy_n(p,4,reflection_projection_);
        std::copy_n(p+20,16,reflection_view_);
        particle_projection_[0]=p[4]*(s.viewport.max_z-s.viewport.min_z);
        particle_projection_[1]=s.viewport.min_z+p[5]*(s.viewport.max_z-s.viewport.min_z);
        particle_projection_frame_=presents_;
    }
    if (cap_) {
        // Record native light state before introducing local RT lighting.
        // Custom shader lights may bypass the fixed-function slots entirely.
        fprintf(cap_, "Scene light slots enabled=%08X checkpoint=%.0f\n", s.light_enable, p[37]);
        for (unsigned i = 0; i < s.lights.size(); ++i) {
            if (!(s.light_enable & (1u << i))) continue;
            float values[26];
            std::memcpy(values, s.lights[i].data(), sizeof(values));
            fprintf(cap_, "Scene light[%u] type=%u data", i, s.lights[i][0]);
            for (unsigned j = 1; j < 26; ++j) fprintf(cap_, " %.9g", values[j]);
            fprintf(cap_, "\n");
        }
    }
#ifdef BLACK_ENABLE_FSR
    if (p[37] != float(d3d::SceneCheckpoint::Ambient) && fsr_test_enabled_ &&
        (fsr_camera_.mission < 0 || fsr_camera_.frame != presents_)) {
        d3d::TemporalCamera camera;
        std::copy_n(p + 20, 16, camera.view.begin());
        std::copy_n(p, 6, camera.projection.begin());
        camera.width = rt->w; camera.height = rt->h;
        camera.frame = presents_; camera.mission = p[19] != 0 ? int(p[36]) : -1;
        D3D12_RECT rect = ViewRect(s.viewport, *rt);
        std::array<float,4> viewport = {float(rect.left), float(rect.top), float(rect.right-rect.left), float(rect.bottom-rect.top)};
        TemporalInputFrame temporal;
        temporal.depth_view=SceneDepthSrvFormat();
        temporal.stencil_view=SceneStencilSrvFormat();
        if (cap_) fprintf(cap_, "FSR checkpoint rt=%08X ds=%08X previous=%08X/%08X size=%ux%u previous-size=%ux%u after-hud=%u jitter=%.9g/%.9g\n",
            s.rt.data, s.zs.data, fsr_scene_rt_, fsr_scene_ds_, rt->w, rt->h,
            fsr_camera_.width, fsr_camera_.height, unsigned(fsr_after_hud_), fsr_jitter_.X, fsr_jitter_.Y);
        fsr_frame_jitter_ = FSRSceneJitter(s, rt);
        temporal.jitter_x = fsr_frame_jitter_[0]; temporal.jitter_y = fsr_frame_jitter_[1];
        fsr_scene_rt_ = s.rt.data; fsr_scene_ds_ = s.zs.data;
        fsr_history_valid_ = viewport == fsr_viewport_ &&
            d3d::CameraReprojection(camera, fsr_camera_, fsr_reprojection_) &&
            d3d::SkyReprojection(camera, fsr_camera_, temporal.sky_reprojection);
        temporal.slot = uint32_t(frame_ % kFrames); temporal.frame = presents_;
        temporal.depth = ds->res.Get();
        temporal.stencil = ds->res.Get(); temporal.first_person_mask = 0x20;
        temporal.width = rt->w; temporal.height = rt->h;
        temporal.viewport = viewport; temporal.reprojection = fsr_reprojection_;
        temporal.history_valid = fsr_history_valid_;
        temporal.min_depth = s.viewport.min_z; temporal.max_depth = s.viewport.max_z;
        fsr_camera_ = camera; fsr_viewport_ = viewport;
        cl_->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        auto previous_depth_state = ds->state;
        Transition(ds->res.Get(), ds->state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        FSRTimestamp(2, false);
        fsr_input_textures_ = fsr_inputs_.Render(cl_.Get(), temporal);
        FSRTimestamp(2, true);
        Transition(ds->res.Get(), ds->state, previous_depth_state);
        Begin();
        bound_rt_ = bound_ds_ = nullptr;
        if (presents_ % 120 == 0)
            LOGR("FSR camera input: %ux%u mission %d history=%u GPU textures=%u",
                 camera.width, camera.height, camera.mission, unsigned(fsr_history_valid_), unsigned(fsr_input_textures_.motion != nullptr));
    }
#endif
    // The separate temporal checkpoint must not apply AO a second time.
    if (p[37] == float(d3d::SceneCheckpoint::TemporalOnly)) return;
#ifdef BLACK_ENABLE_DXR
    bool traced = RayEffects(s, *rt, *ds, p);
    if (traced && game::Opt().raytracing_debug != 0) return;
    if (traced && game::Opt().raytraced_ao && !game::Opt().EnhancedShaders()) return;
#endif
    if (game::Opt().EnhancedShaders() && p[37] == float(d3d::SceneCheckpoint::RayEffects)) {
        ScreenEffects(s, *rt, *ds, p);
        return;
    }
    if (game::Opt().nativeShaders() || !game::Opt().ambient_occlusion) return;
    const Viewport& v = s.viewport;
    D3D12_RECT rect = ViewRect(v, *rt);
    if (rect.right <= rect.left || rect.bottom <= rect.top || v.max_z <= v.min_z) return;
    if (!EnsureOcclusionTargets(rt->w, rt->h)) return;
    ao_frame_ = presents_ + 1;
    if (cap_) {
        CapStep(s.rt);
        fprintf(cap_, "%04u occlusion rt %08X ds %08X\n", cap_i_++, s.rt.data, s.zs.data);
    }
    uint32_t samples = Ms(*ds);
    LOG_FIRST(1, "d3d12: ambient occlusion %s %ux%u, %u samples, projection %.4f %.4f, view z %.6f / (depth - %.8f)",
              p[6] ? "GTAO" : "SSAO", rt->w, rt->h, samples, 1 / p[0], 1 / p[1], p[4], p[5]);
    float c[kAoConstants];
    OcclusionConstants(v, rect, p, c);
#ifdef BLACK_ENABLE_FSR
    auto jitter = FSRSceneJitter(s, rt);
    c[6] = jitter[0]; c[7] = jitter[1];
#endif
    const char* entry = p[6] ? "gtao" : "occlusion";
    AoPass raw{.entry = entry, .rtv = OcclusionView(0), .depth = ds->res.Get(), .ms_depth = samples > 1};
    AoPass across{.entry = "occlusion_blur", .rtv = OcclusionView(1), .src = ao_[0].Get(), .step_x = 1};
    D3D12_CPU_DESCRIPTOR_HANDLE scene = Cpu(rtv_heap_.Get(), rt->view, rtv_inc_);
    AoPass down{.entry = "occlusion_apply", .out = rt->fmt, .samples = Ms(*rt), .blend = true, .rtv = scene,
                .src = ao_[1].Get(), .step_y = 1};
    bound_rt_ = bound_ds_ = nullptr;
    Transition(ds->res.Get(), ds->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(ao_[0].Get(), ao_state_[0], D3D12_RESOURCE_STATE_RENDER_TARGET);
    bool ok = OcclusionPass(raw, c, rect, rt->w, rt->h);
    // a depth target left readable would pass for one whose single sample copy is current
    Transition(ds->res.Get(), ds->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    if (!ok) return;
    Transition(ao_[0].Get(), ao_state_[0], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(ao_[1].Get(), ao_state_[1], D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (!OcclusionPass(across, c, rect, rt->w, rt->h)) return;
    Transition(ao_[1].Get(), ao_state_[1], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(rt->res.Get(), rt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (OcclusionPass(down, c, rect, rt->w, rt->h)) rt->drawn = true;
}

// the frame's own scene only: views drawn to smaller targets are left
bool D3D12Backend::OcclusionFits(const Target* rt, const Target* ds) const {
    if (!rt || !ds || rt->gw != guest_w_ || rt->gh != guest_h_) return false;
    return ds->w == rt->w && ds->h == rt->h && Ms(*ds) == Ms(*rt);
}

bool D3D12Backend::EnsureOcclusionTargets(uint32_t w, uint32_t h) {
    if (ao_[kAoTargets - 1] && ao_w_ == w && ao_h_ == h) return true;
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(kAoFormat, w, h);
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    for (int i = 0; i < kAoTargets; i++) {
        if (ao_[i]) Release(std::move(ao_[i]));
        ao_state_[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
        HRESULT hr = dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, ao_state_[i], nullptr,
                                                   IID_PPV_ARGS(&ao_[i]));
        if (FAILED(hr)) {
            LOGE("d3d12: no %ux%u ambient occlusion target", w, h);
            return false;
        }
        dev_->CreateRenderTargetView(ao_[i].Get(), nullptr, OcclusionView(i));
    }
    ao_w_ = w;
    ao_h_ = h;
    return true;
}

ID3D12PipelineState* D3D12Backend::EnsureOcclusionPipeline(const AoPass& a) {
    uint64_t bits = uint64_t(a.out) | uint64_t(a.ms_depth) << 32 | uint64_t(a.samples) << 40;
    auto& pso = blit_psos_[Hash(a.entry, std::strlen(a.entry), bits)];
    if (pso) return pso.Get();
    std::string text = std::string(a.ms_depth ? "#define MS 1\n" : "") + kAoHlsl;
    const bool volume = std::strncmp(a.entry, "volume_", 7) == 0;
    if (volume || std::strcmp(a.entry, "screen_effects") == 0) {
        auto shaders = mods::Service<blackout::RasterShaders>(blackout::RasterShaderService);
        if (!shaders) return nullptr;
        text += shaders->ScreenEffects;
        if (volume) text += shaders->Volume;
    }
    uint64_t h;
    ID3DBlob* vs = Compile(text, "vs", "vs_5_0", h);
    ID3DBlob* ps = Compile(text, a.entry, "ps_5_0", h);
    if (!vs || !ps) return nullptr;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = FullScreenPipelineDesc(vs, ps, a.out);
    if (a.blend) OcclusionBlend(d.BlendState.RenderTarget[0]);
    d.SampleDesc.Count = a.samples;
    if (FAILED(dev_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso)))) return nullptr;
    return pso.Get();
}

// t0 the scene's depth, t1 the pass before, t2 the scene's stencil, t3 unused
void D3D12Backend::OcclusionViews(uint32_t slot, const AoPass& a) {
    ID3D12Resource* res[4] = {a.depth, a.shadow ? a.shadow : a.src, a.depth, a.color};
    const DXGI_FORMAT fmt[4] = {SceneDepthSrvFormat(), a.shadow ? DXGI_FORMAT_R32_FLOAT : kAoFormat, SceneStencilSrvFormat(),
                                a.color_format};
    for (int i = 0; i < 4; i++) {
        bool ms = res[i] && res[i] == a.depth && a.ms_depth;
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = res[i] ? fmt[i] : kBgra;
        sv.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (!ms) sv.Texture2D.MipLevels = 1;
        if (i == 1 && a.shadow) {
            sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            sv.Texture2DArray.MipLevels = 1; sv.Texture2DArray.ArraySize = 2;
        }
        if (!ms && res[i] && i == 2) sv.Texture2D.PlaneSlice = 1;  // the stencil plane
        dev_->CreateShaderResourceView(res[i], &sv, Cpu(srv_heap_.Get(), slot + i, srv_inc_));
    }
}

// kAoHlsl's opt.zw: the pass's blur step
constexpr int kAoStepX = 14;
constexpr int kAoStepY = 15;

bool D3D12Backend::OcclusionPass(const AoPass& a, float c[kAoConstants], const D3D12_RECT& rect, uint32_t w,
                                 uint32_t h) {
    ID3D12PipelineState* pso = EnsureOcclusionPipeline(a);
    if (!pso) return false;
    uint32_t slot = AllocSrvSlots(4);
    OcclusionViews(slot, a);
    c[kAoStepX] = a.step_x;
    c[kAoStepY] = a.step_y;
    Alloc cb = Upload((kAoConstants * sizeof(float) + 255) & ~size_t(255), 256);
    std::memcpy(cb.cpu, c, kAoConstants * sizeof(float));
    D3D12_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
    cl_->OMSetRenderTargets(1, &a.rtv, FALSE, nullptr);
    cl_->RSSetViewports(1, &vp);
    cl_->RSSetScissorRects(1, &rect);
    DrawFullScreen(pso, cb.gpu, slot);
    return true;
}

// the pixels the CPU changed since the last Sync, opaque, the rest 0; t.read takes them
std::vector<uint8_t> LatchCpuChanges(Target& t) {
    std::vector<uint8_t> px(t.read.size(), 0);
    uint32_t guest_pitch = GuestPitch(t.gw);
    const uint8_t* guest = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
    for (uint32_t y = 0; y < t.gh; y++) {
        for (uint32_t x = 0; x < t.gw; x++) {
            const uint8_t* c = guest + size_t(y) * guest_pitch + x * 4;
            size_t i = (size_t(y) * t.gw + x) * 4;
            if (!std::memcmp(c, &t.read[i], 4)) continue;
            std::memcpy(&t.read[i], c, 4);
            std::memcpy(&px[i], c, 3);
            px[i + 3] = 255;
        }
    }
    return px;
}

// BGRA pixels into a new w x h texture, left as a shader resource
ComPtr<ID3D12Resource> D3D12Backend::CreatePixelTexture(const std::vector<uint8_t>& px, uint32_t pitch, uint32_t w,
                                                        uint32_t h) {
    ComPtr<ID3D12Resource> tex;
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, w, h);
    dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                  IID_PPV_ARGS(&tex));
    uint32_t row = UploadPitch(w * 4);
    Alloc a = Upload(uint64_t(row) * h, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    for (uint32_t y = 0; y < h; y++) std::memcpy(a.cpu + size_t(y) * row, &px[size_t(y) * pitch], w * 4);
    D3D12_TEXTURE_COPY_LOCATION dst{tex.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION src{a.res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    src.PlacedFootprint.Offset = a.off;
    src.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, w, h, 1, row};
    cl_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
    Transition(tex.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return tex;
}

// CPU pixels of a color surface into its host target, scaled
void D3D12Backend::UploadTarget(Target& t, const Surface& s) {
    g_perf.rtups++;
    TextureDesc d;
    if (!Describe(s.header, d) || Format(d.format).depth) return;
    std::vector<uint8_t> px;
    uint32_t pitch;
    // after a Sync only the pixels the CPU changed go over the picture, which stays at render scale
    bool over = !t.drawn && d.width == t.gw && d.height == t.gh && t.read.size() == size_t(t.gw) * t.gh * 4;
    if (over) {
        LOG_FIRST(4, "d3d12: CPU pixels drawn over target %08X", t.data);
        pitch = t.gw * 4;
        px = LatchCpuChanges(t);
    } else {
        DecodeLevel(d, 0, 0, static_cast<const uint8_t*>(kernel::HostPtr(d.data)), nullptr, px, pitch);
    }
    ComPtr<ID3D12Resource> tex = CreatePixelTexture(px, pitch, d.width, d.height);
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    SetBlitTarget(Cpu(rtv_heap_.Get(), t.view, rtv_inc_), t.w, t.h);
    float uv[4] = {0, 0, 1, 1};
    float mul = 1 / t.range;
    Blit(tex.Get(), kBgra, uv, {.alpha = true, .mul = mul, .rtv = t.fmt, .over = over, .samples = Ms(t)});
    CurrentFrame().garbage.push_back(tex);
    t.epoch = DirtyEpoch(t.data);
    t.sig = MemSig(t.data, t.bytes);
}

// samplers_ key of the full screen passes' samplers, apart from the stage samplers' hashed keys
constexpr uint64_t kBlitSamplerKey = 0xB117;

// four clamp samplers: linear at slot 0, point at slots 1 to 3
uint32_t D3D12Backend::EnsureBlitSamplers() {
    uint64_t key = kBlitSamplerKey;
    auto it = samplers_.find(key);
    uint32_t si;
    if (it == samplers_.end()) {
        if (smp_used_ + 4 > kSamplerCount) {
            samplers_.clear();
            smp_used_ = 0;
        }
        si = smp_used_;
        smp_used_ += 4;
        for (int i = 0; i < 4; i++) {
            D3D12_SAMPLER_DESC sd{};
            sd.Filter = i == 0 ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            sd.MaxLOD = D3D12_FLOAT32_MAX;
            dev_->CreateSampler(&sd, Cpu(smp_heap_.Get(), si + i, smp_inc_));
        }
        samplers_[key] = si;
    } else {
        si = it->second;
    }
    return si;
}

// the full screen triangle: cb at b0 and b1, views at srv_slot; without a sampler slot EnsureBlitSamplers gives it
void D3D12Backend::DrawFullScreen(ID3D12PipelineState* pso, D3D12_GPU_VIRTUAL_ADDRESS cb, uint32_t srv_slot,
                                  std::optional<uint32_t> sampler_slot) {
    cl_->SetPipelineState(pso);
    cl_->SetGraphicsRootConstantBufferView(0, cb);
    cl_->SetGraphicsRootConstantBufferView(1, cb);
    cl_->SetGraphicsRootDescriptorTable(2, Gpu(srv_heap_.Get(), srv_slot, srv_inc_));
    // without a slot the passes take the blit samplers, looked up at this point as they always were
    uint32_t si = sampler_slot ? *sampler_slot : EnsureBlitSamplers();
    cl_->SetGraphicsRootDescriptorTable(3, Gpu(smp_heap_.Get(), si, smp_inc_));
    cl_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cl_->DrawInstanced(3, 1, 0, 0);
}

void D3D12Backend::Blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], const BlitOptions& o) {
    uint32_t slot = AllocSrvSlots(2);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = fmt;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    dev_->CreateShaderResourceView(src, &sv, Cpu(srv_heap_.Get(), slot, srv_inc_));
    sv.Format = kBgra;
    dev_->CreateShaderResourceView(lut_.Get(), &sv, Cpu(srv_heap_.Get(), slot + 1, srv_inc_));
    uint32_t si = EnsureBlitSamplers();
    Alloc cb = Upload(256, 256);
    float c[20] = {uvrect[0], uvrect[1], uvrect[2], uvrect[3],
                   o.gamma ? 1.0f : 0.0f, o.alpha ? 1.0f : 0.0f, float(o.taps), o.mul};
    if (o.colour) {
        for (int row = 0; row < 3; row++) std::memcpy(c + 8 + row * 4, o.colour + row * 3, 3 * sizeof(float));
        c[11] = 1.0f;
    }
    std::memcpy(cb.cpu, c, sizeof(c));
    DrawFullScreen(EnsureBlitPipeline(o.rtv, o.over, o.samples), cb.gpu, slot, si);
}

ID3DBlob* D3D12Backend::Compile(const std::string& source, const char* entry, const char* profile, uint64_t& hash) {
    const std::string src = PortableShaderHlsl(source);
    // one source can hold several entry points
    uint64_t profile_seed = Hash(profile, std::strlen(profile));
    uint64_t entry_seed = Hash(entry, std::strlen(entry), profile_seed);
    hash = Hash(src.data(), src.size(), entry_seed);
    auto it = blobs_.find(hash);
    if (it != blobs_.end()) return it->second.Get();
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> err;
    PerfScope perf_compile{g_perf.compile};
    g_perf.shaders++;
    HRESULT hr = D3DCompile(src.data(), src.size(), nullptr, nullptr, nullptr, entry, profile,
                            D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err);
    if (FAILED(hr)) {
        LOGE("d3d12: %s compile failed: %s", profile, err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
        LOGE("%s", src.c_str());
        blobs_[hash] = nullptr;
        return nullptr;
    }
    blobs_[hash] = code;
    return code.Get();
}

// a full screen pass's pipeline: solid, no culling, one target, writing all channels; callers set the blend
D3D12_GRAPHICS_PIPELINE_STATE_DESC D3D12Backend::FullScreenPipelineDesc(ID3DBlob* vs, ID3DBlob* ps,
                                                                        DXGI_FORMAT rtv) const {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = root_.Get();
    d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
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

ID3D12PipelineState* D3D12Backend::EnsureBlitPipeline(DXGI_FORMAT rtv, bool over, uint32_t samples) {
    auto& pso = blit_psos_[uint64_t(rtv) | uint64_t(over) << 32 | uint64_t(samples) << 40];
    if (pso) return pso.Get();
    uint64_t h;
    ID3DBlob* vs = Compile(kBlitHlsl, "vs", "vs_5_0", h);
    ID3DBlob* ps = Compile(kBlitHlsl, "psmain", "ps_5_0", h);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = FullScreenPipelineDesc(vs, ps, rtv);
    if (over) {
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
    dev_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso));
    return pso.Get();
}

// Pass's pipeline for the shader, kept in blit_psos_; null when it can't be made
ID3D12PipelineState* D3D12Backend::EnsurePassPipeline(const char* hlsl, const char* vs_entry, const char* entry,
                                                      DXGI_FORMAT rtv, float blend) {
    uint64_t seed = uint64_t(rtv) << 1 | (blend >= 0 ? 1 : 0);
    uint64_t source_seed = Hash(hlsl, std::strlen(hlsl), seed);
    uint64_t entry_seed = Hash(entry, std::strlen(entry), source_seed);
    auto& pso = blit_psos_[Hash(vs_entry, std::strlen(vs_entry), entry_seed)];
    if (pso) return pso.Get();
    uint64_t hv;
    uint64_t hp;
    ID3DBlob* vs = Compile(hlsl, vs_entry, "vs_5_0", hv);
    ID3DBlob* ps = Compile(hlsl, entry, "ps_5_0", hp);
    if (!vs || !ps) return nullptr;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = FullScreenPipelineDesc(vs, ps, rtv);
    if (blend >= 0) {
        auto& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE;
        b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_BLEND_FACTOR;
        b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_INV_BLEND_FACTOR;
        b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    }
    if (FAILED(dev_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso)))) return nullptr;
    return pso.Get();
}

bool D3D12Backend::Pass(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv,
                        D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3],
                        const DXGI_FORMAT fmt[3], const float p[8], float blend) {
    ID3D12PipelineState* pso = EnsurePassPipeline(hlsl, vs_entry, entry, rtv, blend);
    if (!pso) return false;
    uint32_t slot = AllocSrvSlots(4);
    for (int i = 0; i < 4; i++) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = i < 3 && src[i] ? fmt[i] : kBgra;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        dev_->CreateShaderResourceView(i < 3 ? src[i] : nullptr, &sv, Cpu(srv_heap_.Get(), slot + i, srv_inc_));
    }
    Alloc cb = Upload(256, 256);
    std::memcpy(cb.cpu, p, 8 * sizeof(float));
    cl_->OMSetRenderTargets(1, &rh, FALSE, nullptr);
    SetFullViewport(w, h);
    if (blend >= 0) {
        float f[4] = {blend, blend, blend, blend};
        cl_->OMSetBlendFactor(f);
    }
    DrawFullScreen(pso, cb.gpu, slot);
    bound_rt_ = bound_ds_ = nullptr;
    return true;
}

// a single sample copy of the target to read: while drawing to it, or of a multisampled one
ID3D12Resource* D3D12Backend::Feedback(Target& t) {
    uint32_t samples = Ms(t);
    // every write takes a multisampled target out of this state: the last copy still holds
    D3D12_RESOURCE_STATES read = t.depth ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
                                         : D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
    if (t.fb && samples > 1 && t.state == read) {
        Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return t.fb.Get();
    }
    if (!t.fb) {
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC td = t.res->GetDesc();
        td.SampleDesc.Count = 1;
        td.Alignment = 0;
        if (!t.depth) td.Flags = D3D12_RESOURCE_FLAG_NONE;
        t.fb_state = t.depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_COPY_DEST;
        if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, t.fb_state, nullptr,
                                                 IID_PPV_ARGS(&t.fb)))) {
            return nullptr;
        }
    }
    if (t.depth) {
        if (free_dsv_.empty()) return nullptr;
        Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = SceneDepthDsvFormat();
        dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        // borrows the next free view without taking it, only for this recording
        D3D12_CPU_DESCRIPTOR_HANDLE dh = Cpu(dsv_heap_.Get(), free_dsv_.back(), dsv_inc_);
        dev_->CreateDepthStencilView(t.fb.Get(), &dv, dh);
        if (!DepthPass(t.res.Get(), samples, dh, t.w, t.h, 1)) {
            Release(std::move(t.fb));
            return nullptr;
        }
        Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return t.fb.Get();
    }
    bool ms = samples > 1;
    Transition(t.res.Get(), t.state, ms ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(t.fb.Get(), t.fb_state, ms ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_COPY_DEST);
    if (ms) {
        cl_->ResolveSubresource(t.fb.Get(), 0, t.res.Get(), 0, t.fmt);
    } else {
        cl_->CopyResource(t.fb.Get(), t.res.Get());
    }
    Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return t.fb.Get();
}

// what a read of the target takes, in state st: the target itself, or a multisampled one's single sample copy
ID3D12Resource* D3D12Backend::Flat(Target& t, D3D12_RESOURCE_STATES*& st) {
    bool ms = Ms(t) > 1;
    st = ms ? &t.fb_state : &t.state;
    return ms ? Feedback(t) : t.res.Get();
}

// the key's vertex attributes, ATTR0 to ATTR15 in register order; returns how many
uint32_t FillInputLayout(const PsoKey& k, D3D12_INPUT_ELEMENT_DESC el[16]) {
    uint32_t n = 0;
    for (uint32_t r = 0; r < 16; r++) {
        if (!((k.regs >> r) & 1)) continue;
        uint32_t e = k.elements[r];
        el[n++] = {"ATTR", r, DXGI_FORMAT(e & 0xFF), (e >> 8) & 0xFF, e >> 16,
                   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    }
    return n;
}

D3D12_PRIMITIVE_TOPOLOGY_TYPE TopologyType(uint32_t topo) {
    switch (topo) {
        case 0: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
        case 1: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        default: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    }
}

constexpr uint32_t kFillWireframe = 0x1B01;  // D3DFILL_WIREFRAME
constexpr uint32_t kCullCw = 0x900;          // D3DCULL_CW

void FillDepthStencilDesc(const PsoKey& k, D3D12_DEPTH_STENCIL_DESC& ds) {
    ds.DepthEnable = k.zen;
    ds.DepthWriteMask = k.zwrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = Cmp(k.zfunc);
    ds.StencilEnable = k.sten;
    ds.StencilReadMask = UINT8(k.smask);
    ds.StencilWriteMask = UINT8(k.swmask);
    D3D12_DEPTH_STENCILOP_DESC so{StencilOp(k.sfail), StencilOp(k.szfail), StencilOp(k.spass), Cmp(k.sfunc)};
    ds.FrontFace = ds.BackFace = so;
}

// everything of the pipeline but its input layout
void D3D12Backend::FillPipelineDesc(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps,
                                    D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) const {
    d.pRootSignature = root_.Get();
    d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    auto& b = d.BlendState.RenderTarget[0];
    b.BlendEnable = k.blend;
    b.SrcBlend = Blend(k.src, false);
    b.DestBlend = Blend(k.dst, false);
    b.BlendOp = BlendOp(k.op);
    b.SrcBlendAlpha = Blend(k.src, true);
    b.DestBlendAlpha = Blend(k.dst, true);
    b.BlendOpAlpha = BlendOp(k.op);
    b.RenderTargetWriteMask = UINT8(k.wmask);
    d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = k.fill == kFillWireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = k.cull ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
    d.RasterizerState.FrontCounterClockwise = k.ccw;
    d.RasterizerState.DepthBias = k.zbias;
    d.RasterizerState.SlopeScaledDepthBias = k.zslope;
    d.RasterizerState.DepthClipEnable = !k.unclipped;
    d.RasterizerState.MultisampleEnable = k.msaa != 0;
    FillDepthStencilDesc(k, d.DepthStencilState);
    d.PrimitiveTopologyType = TopologyType(k.topo);
    d.NumRenderTargets = k.has_rt ? 1 : 0;
    d.RTVFormats[0] = k.has_rt ? DXGI_FORMAT(k.rtfmt) : DXGI_FORMAT_UNKNOWN;
    d.DSVFormat = k.has_ds ? SceneDepthDsvFormat() : DXGI_FORMAT_UNKNOWN;
    d.SampleDesc.Count = std::max(k.msaa, 1u);
    if (k.capture_rays) {
        static const D3D12_SO_DECLARATION_ENTRY output[] = {
            {0, "SV_POSITION", 0, 0, 4, 0}, {0, "TEXCOORD", 7, 0, 4, 0},
            {0, "TEXCOORD", 8, 0, 4, 0}, {0, "TEXCOORD", 9, 0, 4, 0}};
        static const UINT strides[] = {32, 64};
        d.StreamOutput = {output, k.capture_rays == 2 ? 4u : 2u, &strides[k.capture_rays == 2], 1, 0};
    }
}

ID3D12PipelineState* D3D12Backend::EnsurePipeline(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps) {
    uint64_t h = Hash(&k, sizeof(k));
    auto it = psos_.find(h);
    if (it != psos_.end()) return it->second.Get();
    D3D12_INPUT_ELEMENT_DESC el[16];
    uint32_t n = FillInputLayout(k, el);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.InputLayout = {el, n};
    FillPipelineDesc(k, vs, ps, d);
    ComPtr<ID3D12PipelineState> pso;
    g_perf.psos++;
    if (FAILED(dev_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso)))) LOGE("d3d12: pipeline creation failed");
    psos_[h] = pso;
    return pso.Get();
}

TexKind TextureKind(const TextureDesc& d) {
    if (d.cube) return kTexCube;
    if (d.depth > 1) return kTex3D;
    return kTex2D;
}

constexpr float kUpscaledMin = 1.01f;  // host texels per console texel past rounding: the target is upscaled

ID3D12Resource* D3D12Backend::BindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, bool box,
                                                DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.sv[stage];
    if (&t == draw_ds_) return nullptr;
    bool feedback = &t == draw_rt_;
    stages.rt[stage] = true;
    info.flags |= kTexTarget;
    if (!t.depth && LatchCpuWrite(t)) {
        Surface su;
        su.header = s.textures[size_t(stage)];
        UploadTarget(t, su);
    }
    info.kind = kTex2D;
    // a pass shrinking it averages each tap over a console texel, else upscaled taps skip texels and ghost
    Target* rt = FindTarget(s.rt, false);
    float k = float(t.w) / (t.gw * stages.k[stage]);
    // a blur between the small targets reads texel for texel, whatever their sizes
    bool blur = rt && t.gw < guest_w_ && rt->gw < guest_w_;
    if (!t.depth && box && k > kUpscaledMin && rt && rt != &t &&
        (blur || t.gw > rt->gw || t.gh > rt->gh)) {
        stages.wide[stage] = k;
        stages.blur[stage] = blur;
        info.flags |= kTexWide;
    }
    if (ext_) ext_->Sampled(d, &t, 0, info);
    sv.Format = t.depth ? SceneDepthSrvFormat() : t.fmt;
    // the console reads the pixels it is about to overwrite: give the draw a copy
    if (feedback) return Feedback(t);
    if (t.depth) info.shadow = ShadowDepthKind(d.format);
    info.kind = kTex2D;
    D3D12_RESOURCE_STATES* st;
    ID3D12Resource* r = Flat(t, st);
    if (r) Transition(r, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return r;
}

bool SameTexture(const Tex& tx, const TextureDesc& d) {
    return tx.res && tx.d.format == d.format && tx.d.width == d.width && tx.d.height == d.height &&
           tx.d.depth == d.depth && tx.d.levels == d.levels && tx.d.cube == d.cube && tx.d.pitch == d.pitch;
}

// false when the texture could not be made, its entry dropped
bool D3D12Backend::CreateTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, uint64_t key) {
    g_perf.newtex++;
    if (tx.res) CurrentFrame().garbage.push_back(tx.res);
    tx = Tex{};
    tx.d = d;
    tx.fmt = HostFormat(fi.host);
    bool bc = fi.compressed;
    uint32_t w = d.width;
    uint32_t h = d.height;
    tx.levels = d.levels;
    if (bc && ((w & 3) || (h & 3))) {
        w = (w + 3) & ~3u;
        h = (h + 3) & ~3u;
        tx.levels = 1;
    }
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td{};
    td.Dimension = d.depth > 1 ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = w;
    td.Height = h;
    td.DepthOrArraySize = UINT16(d.cube ? 6 : d.depth);
    td.MipLevels = UINT16(tx.levels);
    td.Format = tx.fmt;
    td.SampleDesc.Count = 1;
    if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&tx.res)))) {
        textures_.erase(key);
        return false;
    }
    return true;
}

void CopyLevelRows(uint8_t* out, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp, UINT rows, UINT64 row_size,
                   std::span<const uint8_t> px, uint32_t pitch) {
    uint32_t slices = fp.Footprint.Depth;
    size_t src_rows = pitch ? px.size() / pitch / std::max(slices, 1u) : 0;
    for (uint32_t z = 0; z < slices; z++) {
        for (uint32_t y = 0; y < rows; y++) {
            uint8_t* dst = out + (size_t(z) * rows + y) * fp.Footprint.RowPitch;
            if (y < src_rows) {
                std::memcpy(dst, &px[(size_t(z) * src_rows + y) * pitch], std::min<size_t>(pitch, row_size));
            } else {
                std::memset(dst, 0, size_t(row_size));
            }
        }
    }
}

void D3D12Backend::UploadTextureLevel(Tex& tx, uint32_t f, uint32_t l, std::span<const uint8_t> px,
                                      uint32_t pitch) {
    D3D12_RESOURCE_DESC rd = tx.res->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    UINT rows;
    UINT64 row_size;
    UINT64 bytes;
    uint32_t sub = f * tx.levels + l;
    dev_->GetCopyableFootprints(&rd, sub, 1, 0, &fp, &rows, &row_size, &bytes);
    Alloc a = Upload(bytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    CopyLevelRows(a.cpu, fp, rows, row_size, px, pitch);
    fp.Offset = a.off;
    D3D12_TEXTURE_COPY_LOCATION dl{tx.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    dl.SubresourceIndex = sub;
    D3D12_TEXTURE_COPY_LOCATION sl{a.res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    sl.PlacedFootprint = fp;
    cl_->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
}

void D3D12Backend::UploadTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint8_t* p,
                                 const uint32_t* colours, bool same) {
    D3D12_RESOURCE_STATES st = same ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST;
    Transition(tx.res.Get(), st, D3D12_RESOURCE_STATE_COPY_DEST);
    uint32_t faces = d.cube ? 6 : 1;
    std::vector<uint8_t> px;
    for (uint32_t f = 0; f < faces; f++) {
        for (uint32_t l = 0; l < tx.levels; l++) {
            uint32_t pitch;
            DecodeLevel(d, l, f, p, colours, px, pitch);
            if (ext_) ext_->Decoded(d, fi, f, l, px, pitch, tx.flags);
            UploadTextureLevel(tx, f, l, px, pitch);
        }
    }
    Transition(tx.res.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

void FillTextureView(const Tex& tx, const TextureDesc& d, D3D12_SHADER_RESOURCE_VIEW_DESC& sv) {
    sv.Format = tx.fmt;
    if (d.cube) {
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        sv.TextureCube.MipLevels = tx.levels;
    } else if (d.depth > 1) {
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sv.Texture3D.MipLevels = tx.levels;
    } else {
        sv.Texture2D.MipLevels = tx.levels;
    }
}

// a P8 texture's palette: its colours, their address (part of the texture's key) and their hash, all 0 without one
struct StagePalette {
    uint32_t colours[256] = {};
    uint32_t va = 0;
    uint64_t hash = 0;
};

// a P8 texture is decoded with the stage's palette: 256 colours, fewer by the size code in the top two bits
void ReadStagePalette(const State& s, int stage, const TextureDesc& d, StagePalette& palette) {
    constexpr uint32_t kFmtP8 = 0x0B;          // D3DFMT_P8
    constexpr uint32_t kPaletteCommon = 0;     // D3DPalette: Common, its top two bits the size code
    constexpr uint32_t kPaletteData = 4;       // D3DPalette: Data, physical address of the colours
    constexpr uint32_t kPaletteSizeShift = 30;
    if (d.format != kFmtP8 || !s.palettes[size_t(stage)]) return;
    uint32_t header = s.palettes[size_t(stage)];
    palette.va = mem::VirtualFromPhysical(kernel::R32(header + kPaletteData));
    uint32_t size_code = kernel::R32(header + kPaletteCommon) >> kPaletteSizeShift;
    size_t bytes = (std::size(palette.colours) >> size_code) * sizeof(uint32_t);
    std::memcpy(palette.colours, kernel::HostPtr(palette.va), bytes);
    palette.hash = Hash(palette.colours, sizeof(palette.colours));
}

// a texture in guest memory: made again when its layout changed, uploaded again when its bytes did
ID3D12Resource* D3D12Backend::BindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi,
                                               DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    StagePalette palette;
    ReadStagePalette(s, stage, d, palette);
    const uint64_t key = uint64_t(palette.va) << 32 | d.data;
    const uint32_t* colours = palette.va ? palette.colours : nullptr;
    Tex& tx = textures_[key];
    uint32_t total = TotalSize(d);
    bool same = SameTexture(tx, d);
    if (!same && !CreateTexture(tx, d, fi, key)) return nullptr;
    // cheap change check once per frame: lock epochs plus a sample of the bytes
    if (tx.frame != presents_ + 1 || !same || tx.palette != palette.hash) {
        tx.frame = presents_ + 1;
        tx.palette = palette.hash;
        const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(d.data));
        auto perf_t = PerfClock::now();
        uint64_t sig = MemSig(d.data, total) ^ DirtyEpoch(d.data) ^ palette.hash;
        g_perf.sig += PerfMs(perf_t);
        if (sig != tx.sig || !same) {
            PerfScope perf_up{g_perf.texup};
            g_perf.texups++;
            g_perf.texup_bytes += total;
            tx.sig = sig;
            UploadTexture(tx, d, fi, p, colours, same);
            tx.pack_gen = 0;
        }
    }
    if (tx.pack_gen != texturedumper::Generation()) LatchPackKey(tx, d, fi, colours);
    if (tx.pack_key) LatchPackImage(tx);
    stages.hd_replacement[stage] = tx.swap && tx.pack_hd;
    const Tex& drawn = tx.swap ? *tx.swap : tx;
    FillTextureView(drawn, d, stages.sv[stage]);
    if (fi.depth) info.shadow = ShadowDepthKind(d.format);
    if (ext_) ext_->Sampled(d, nullptr, tx.flags, info);
    return drawn.res.Get();
}

// after new bytes or a texture setting change: the name the pack and the dumps know the bytes by, a P8 texture's
// with the stage's colours
void D3D12Backend::LatchPackKey(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint32_t* colours) {
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(d.data));
    tx.pack_gen = texturedumper::Generation();
    tx.swap = nullptr;
    uint64_t key = texturedumper::Key(d, fi, p, colours);
    texturedumper::Dump(key, d, p, colours);
    // dumping alone keys the bytes too: the pack image is not drawn then
    tx.pack_key = texturedumper::Replacing() ? key : 0;
    tx.pack_fallback = 0;
    tx.pack_hd = false;
    if (tx.pack_key && !d.cube && !d.linear && d.depth == 1) {
        if (m_TextureProvider)
            tx.pack_fallback = m_TextureProvider->lookup(p, LevelSize(d, 0), d.width, d.height, d.format);
    }
}

// the pack image for tx's bytes once it has loaded; textures with the same bytes share its GPU copy
void D3D12Backend::LatchPackImage(Tex& tx) {
    auto it = pack_textures_.find(tx.pack_key);
    if (it == pack_textures_.end()) {
        texturedumper::Image img;
        texturedumper::Lookup got = texturedumper::Take(tx.pack_key, img);
        if (got == texturedumper::Lookup::Loading) return;
        if (got == texturedumper::Lookup::None) {
            if (tx.pack_fallback) {
                tx.pack_hd = true;
                tx.pack_key = tx.pack_fallback;
                tx.pack_fallback = 0;
                LatchPackImage(tx);
                return;
            }
            tx.pack_key = 0;
            return;
        }
        it = pack_textures_.emplace(tx.pack_key, Tex{}).first;
        if (tx.pack_hd && !img.levels.empty()) {
            bool bc3 = img.format == DXGI_FORMAT_BC3_UNORM || img.format == DXGI_FORMAT_BC3_UNORM_SRGB;
            bool rgba = img.format == DXGI_FORMAT_B8G8R8A8_UNORM || img.format == DXGI_FORMAT_R8G8B8A8_UNORM;
            unsigned mip = 0;
            while (mip + 1 < img.levels.size() && (img.width >> (mip + 1)) >= 64 && (img.height >> (mip + 1)) >= 64) ++mip;
            const auto& top = img.levels[mip].px;
            unsigned width = std::max(1u, img.width >> mip), height = std::max(1u, img.height >> mip);
            bool half_alpha = (bc3 && HdHalfAlphaBc3(top.data(), top.size(), width, height)) ||
                              (rgba && HdHalfAlphaRgba(top.data(), top.size(), width, height));
            if (half_alpha) {
                for (auto& level : img.levels) {
                    if (bc3) HdDoubleAlphaBc3(level.px.data(), level.px.size());
                    else HdDoubleAlphaRgba(level.px.data(), level.px.size());
                }
                static unsigned reported_alpha = 0;
                if (reported_alpha++ < 8) LOGR("HD texture: corrected PS2 alpha for %016llx", (unsigned long long)tx.pack_key);
            }
        }
        CreatePackTexture(it->second, img);
        static unsigned reported_images = 0;
        if (it->second.res && reported_images++ < 8)
            LOGR("texture pack: loaded %016llx (%ux%u)", (unsigned long long)tx.pack_key, img.width, img.height);
    }
    if (it->second.res) tx.swap = &it->second;
    tx.pack_fallback = 0;
    tx.pack_key = 0;
}

void D3D12Backend::CreatePackTexture(Tex& r, const texturedumper::Image& img) {
    r.fmt = img.format;
    r.levels = uint32_t(img.levels.size());
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(r.fmt, img.width, img.height);
    td.MipLevels = UINT16(r.levels);
    if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&r.res)))) {
        LOGE("texture pack: a %ux%u image could not be made", img.width, img.height);
        return;
    }
    for (uint32_t l = 0; l < r.levels; l++) UploadTextureLevel(r, 0, l, img.levels[l].px, img.levels[l].pitch);
    D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
    Transition(r.res.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

// the pack's files changed: each image is made again when next drawn; Generation moved on, so every texture lets
// go of its old copy before it draws
void D3D12Backend::ReleasePackTextures() {
    for (auto& entry : pack_textures_) CurrentFrame().garbage.push_back(entry.second.res);
    pack_textures_.clear();
}

ID3D12Resource* D3D12Backend::bindVideoTexture(const TextureDesc& descriptor) {
    if (!m_VideoProvider || descriptor.format != 0x12 || !descriptor.linear) return nullptr;
    blackout::VideoTextureFrame frame{};
    if (!m_VideoProvider->acquire(mem::PhysicalFromVirtual(descriptor.data), frame)) return nullptr;
    struct FrameLease {
        const blackout::VideoTexture& Provider;
        ~FrameLease() { Provider.release(); }
    } lease{*m_VideoProvider};
    m_LastVideoPresent = presents_;
    auto& texture = m_VideoTexture;
    if (texture.res && frame.Serial == m_VideoSerial) return texture.res.Get();
    if (!frame.Pixels || !frame.Width || !frame.Height || frame.Width > 8192 || frame.Height > 8192 ||
        frame.Pitch < frame.Width * 4 || frame.Pitch > 8192 * 4) return nullptr;
    if (texture.res && (texture.d.width != frame.Width || texture.d.height != frame.Height))
        Release(std::move(texture.res));
    auto state = D3D12_RESOURCE_STATE_COPY_DEST;
    if (!texture.res) {
        texture.fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
        texture.d.width = frame.Width;
        texture.d.height = frame.Height;
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        auto desc = Texture2DDesc(texture.fmt, frame.Width, frame.Height);
        if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                                 IID_PPV_ARGS(&texture.res)))) return nullptr;
    } else {
        state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        Transition(texture.res.Get(), state, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    UploadTextureLevel(texture, 0, 0, {frame.Pixels, std::size_t(frame.Pitch) * frame.Height}, frame.Pitch);
    Transition(texture.res.Get(), state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    m_VideoSerial = frame.Serial;
    return texture.res.Get();
}

ID3D12Resource* D3D12Backend::BindTexture(const State& s, int stage, DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.sv[stage];
    info = {};
    sv = {};
    stages.rt[stage] = false;
    stages.k[stage] = 1;
    stages.wide[stage] = 0;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sv.Texture2D.MipLevels = 1;
    TextureDesc d;
    if (!s.textures[size_t(stage)] || !Describe(s.textures[size_t(stage)], d)) return nullptr;
    const FormatInfo& fi = Format(d.format);
    info.kind = TextureKind(d);
    info.rect = d.linear;
    if (auto* video = bindVideoTexture(d)) return video;

    // rendered by the GPU: sample the target itself; DXT data loaded over a target's memory is not it
    uint64_t alt = 0;
    bool box = true;
    if (ext_) ext_->Sample(d.data, fi.depth, stage, alt, stages.k[stage], box);
    auto tit = targets_.find(TargetMapKey(d.data, fi.depth) | alt);
    if (tit != targets_.end() && !d.cube && d.depth == 1 && !fi.compressed) {
        return BindTargetTexture(s, stage, d, tit->second, box, stages);
    }
    return BindGuestTexture(s, stage, d, fi, stages);
}

// D3DTEXF: 1 point, 2 linear, 3 anisotropic
constexpr uint32_t kTexfLinear = 2;
constexpr uint32_t kTexfAnisotropic = 3;

D3D12_SAMPLER_DESC StageSampler(const State& s, int i, const DrawTextures& stages, bool clamp, uint32_t aniso) {
    D3D12_SAMPLER_DESC sd = {};
    const auto& t = s.tss[size_t(i)];
    uint32_t mag = t[kTssMagFilter];
    uint32_t min = t[kTssMinFilter];
    uint32_t mip = t[kTssMipFilter];
    auto lin = [](uint32_t f) { return f >= kTexfLinear; };
    D3D12_FILTER_TYPE fmin = lin(min) ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
    D3D12_FILTER_TYPE fmag = lin(mag) ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
    D3D12_FILTER_TYPE fmip = mip == kTexfLinear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
    sd.Filter = D3D12_FILTER(fmin << 4 | fmag << 2 | fmip);
    bool anisotropic = min == kTexfAnisotropic || mag == kTexfAnisotropic;
    uint32_t an = anisotropic ? std::max<uint32_t>(t[kTssMaxAnisotropy], 1) : 1;
    // forced only where the title filters across mip levels and the texture has them
    bool mipped = mip && stages.sv[i].Texture2D.MipLevels > 1;
    if (aniso && lin(min) && mipped && !stages.info[i].shadow) an = aniso;
    if (an > 1) {
        sd.Filter = D3D12_FILTER_ANISOTROPIC;
        sd.MaxAnisotropy = std::min<uint32_t>(an, 16);
    }
    // clamp: the draw's coordinates all lie in 0..1 (UnitTexcoords), so wrap is read as clamp
    uint32_t u = t[kTssAddressU];
    uint32_t v = t[kTssAddressV];
    sd.AddressU = Address(clamp && u == kTaddressWrap ? kTaddressClamp : u);
    sd.AddressV = Address(clamp && v == kTaddressWrap ? kTaddressClamp : v);
    sd.AddressW = Address(t[kTssAddressW]);
    sd.MipLODBias = Bits(t[kTssMipLodBias]);
    // The title sharpens its low-resolution textures with large negative biases.
    // HD replacements already provide detail; those biases undersample them.
    if (stages.hd_replacement[i] && lin(min) && mipped)
        sd.MipLODBias = std::max(sd.MipLODBias, 0.f);
    sd.MinLOD = float(t[kTssMaxMipLevel]);
    sd.MaxLOD = mip ? D3D12_FLOAT32_MAX : sd.MinLOD;
    Color(t[kTssBorderColor], sd.BorderColor);
    if (stages.info[i].shadow) {
        // the console tests texel OP r, D3D12 tests r OP texel
        static const uint8_t swap[8] = {0, 4, 2, 6, 1, 5, 3, 7};
        sd.Filter = lin(min) || lin(mag) ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT
                                         : D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
        sd.ComparisonFunc = D3D12_COMPARISON_FUNC(swap[Cmp(s.rs[kRsShadowFunc]) - 1] + 1);
        sd.MaxAnisotropy = 0;
    }
    return sd;
}

uint32_t D3D12Backend::EnsureStageSamplers(const State& s, const DrawTextures& stages, bool clamp) {
    D3D12_SAMPLER_DESC sd[4];
    uint32_t aniso = app::Get().aniso;
    for (int i = 0; i < 4; i++) sd[i] = StageSampler(s, i, stages, clamp, aniso);
    uint64_t key = Hash(sd, sizeof(sd));
    auto it = samplers_.find(key);
    if (it != samplers_.end()) return it->second;
    if (smp_used_ + 4 > kSamplerCount) {
        samplers_.clear();
        smp_used_ = 0;
    }
    uint32_t base = smp_used_;
    smp_used_ += 4;
    for (int i = 0; i < 4; i++) dev_->CreateSampler(&sd[i], Cpu(smp_heap_.Get(), base + i, smp_inc_));
    samplers_[key] = base;
    return base;
}

uint32_t SimpleState(const State& s, uint32_t method) {
    return s.simple[method >> 2];
}

constexpr uint32_t kQuadVertices = 6;  // a quad drawn as two triangles

DrawShaders ClassifyShaders(const State& s, const Assembled& a) {
    DrawShaders sh;
    // a shader made from a declaration alone (no program) is the fixed function pipeline on those inputs
    sh.prog = (s.vs_handle & 1) && s.vs && !s.vs->program.empty();
    sh.fixed_transform = !sh.prog && !a.pretransformed;
    if (!sh.prog) sh.fk = MakeFixedKey(s);
    return sh;
}

// the program's hash is cached in the guest shader object
void EnsureProgramHash(const State& s) {
    if (!s.vs->hash) s.vs->hash = Hash(s.vs->program.data(), s.vs->program.size() * 4) | 1;
}

// vertex shader cache key salts
constexpr uint64_t kDeclarationSalt = 0x10000;    // fixed function seed, above the 16 bit register mask
constexpr uint64_t kPretransformedSalt = 0x5A5A;  // screen space fixed function vertices, apart from untransformed

uint64_t VertexKey(const State& s, const Assembled& a, const DrawShaders& sh) {
    uint64_t seed = sh.prog ? s.vs->hash ^ a.regs : Hash(&s.vs_handle, 4, a.regs | kDeclarationSalt);
    uint64_t vkey = Hash(&a.decode, 8, seed);
    if (!sh.prog && a.pretransformed) vkey ^= kPretransformedSalt;
    if (!sh.prog) vkey = Hash(&sh.fk, sizeof(sh.fk), vkey);
    return vkey;
}

std::string VertexHlsl(const State& s, const Assembled& a, const DrawShaders& sh) {
    std::string src = sh.prog ? VertexProgram(*s.vs, a.regs, a.decode) : FixedVertexHlsl(a.regs, a.pretransformed, a.decode, sh.fk);
    auto insert_after = [&](const char* marker, const char* addition) {
        size_t at = src.find(marker);
        if (at != std::string::npos) src.insert(at + std::strlen(marker), addition);
    };
    insert_after("float fogamt : TEXCOORD4;", "\n    float4 raymeta : TEXCOORD7;\n    float4 raycolor : TEXCOORD8;\n    float4 raylightmap : TEXCOORD9;");
    insert_after("float4 zparams;", "\n    float4 ray_capture;");
    size_t at = src.find("return o;");
    if (at != std::string::npos)
        src.insert(at, "o.raymeta = float4(o.tc0.xy / max(abs(o.tc0.w), 1e-8), ray_capture.x, saturate(o.d0.a));\n    o.raycolor = o.d0;\n    if (ray_capture.z == 2) o.raycolor.b = saturate(o.fogamt);\n    o.raylightmap = float4(o.tc1.xy / max(abs(o.tc1.w), 1e-8), ray_capture.yz);\n    ");
    return src;
}

// sets sh.vh and sh.vs_code, compiling the shader on a cache miss
void D3D12Backend::EnsureVertexShader(const State& s, const Assembled& a, DrawShaders& sh) {
    auto vit = shader_src_.find(sh.vkey);
    if (vit != shader_src_.end()) {
        sh.vh = vit->second;
        sh.vs_code = blobs_[sh.vh].Get();
        return;
    }
    sh.vs_code = Compile(VertexHlsl(s, a, sh), "main", "vs_5_0", sh.vh);
    shader_src_[sh.vkey] = sh.vh;
}

// textures may have recorded copies that unbound the targets or moved them out of their target states
bool D3D12Backend::BindStageTexturesAndTargets(const State& s, DrawTextures& stages) {
    auto perf_t = PerfClock::now();
    draw_rt_ = bound_rt_;
    draw_ds_ = bound_ds_;
    for (int i = 0; i < 4; i++) stages.res[i] = BindTexture(s, i, stages);
    g_perf.bind += PerfMs(perf_t);
    if (bound_rt_ != draw_rt_ || bound_ds_ != draw_ds_) return BindTargets(s);
    if (bound_rt_) Transition(bound_rt_->res.Get(), bound_rt_->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (bound_ds_) Transition(bound_ds_->res.Get(), bound_ds_->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    return true;
}

constexpr uint64_t kPixelKeySalt = 0x9E3779B97F4A7C15ull;
constexpr uint64_t kNearDepthSalt = 0xC2B2AE3D27D4EB4Full;

// c-38, the viewport scale; its w the plane d3d8.cpp NearDepth set, 0 without
constexpr uint32_t kViewportScaleRow = 58;

bool NearDepth(const State& s) { return s.vsc[kViewportScaleRow][3] > 0; }

// The pixel shader writes the depth. Past the near plane it is the rasterizer's, squeezed behind a small front share
// of the range; nearer, the parts the plane would clip fill that share linearly in view depth (pos.w), in order
std::string NearDepthHlsl(std::string src) {
    const std::string head = "float4 main(VOut i, bool front : SV_IsFrontFace) : SV_Target {\n";
    const std::string with_depth =
        "float4 main(VOut i, bool front : SV_IsFrontFace, out float depth : SV_Depth) : SV_Target {\n"
        "    const float front_share = 1.0 / 4096;\n"
        "    float plane = c[" + std::to_string(kViewportScaleRow) + "].w;\n"
        "    float past = front_share + (1 - front_share) * i.pos.z;\n"
        "    depth = i.pos.w < plane ? front_share * i.pos.w / plane : past;\n";
    size_t at = src.find(head);
    if (at != std::string::npos) src.replace(at, head.size(), with_depth);
    return src;
}

// sets sh.ph and sh.ps_code, compiling the shader on a cache miss
void D3D12Backend::EnsurePixelShader(const PixelKey& pk, DrawShaders& sh) {
    // pixel shaders share the map with vertex shaders, the salt keeps their keys apart
    auto pit = shader_src_.find(sh.pkey ^ kPixelKeySalt);
    if (pit != shader_src_.end()) {
        sh.ph = pit->second;
        sh.ps_code = blobs_[sh.ph].Get();
        return;
    }
    std::string src = PixelHlsl(pk);
    if (sh.menu_glyph) {
        // Tighten the sampled glyph coverage only when a source texel spans multiple output pixels.
        size_t fetch = src.find("float4 t0 = ");
        if (fetch != std::string::npos) {
            auto end = src.find(';', fetch);
            src.insert(end + 1,
                "\nfloat2 glyphUV = tc0.xy * texsize[0].xy;"
                "\nfloat footprint = max(length(ddx(glyphUV)), length(ddy(glyphUV)));"
                "\nfloat strength = saturate(1 - footprint);"
                "\nt0.a = saturate(0.5 + (t0.a - 0.5) * (1 + 0.85 * strength));\n");
        }
    }
    if (sh.soft_particle) {
        auto at=src.find("float4 zparams;");
        if(at!=std::string::npos) src.insert(at+std::strlen("float4 zparams;"),
            "\nfloat4 ray_capture; float4 particle_params;");
        at=src.find("return outc;");
        if(at!=std::string::npos) src.insert(at,
            "float particle_fade=1;\n"
            "if(particle_params.z>0) {\n"
            "float scene_depth=tex3.Load(int3(int2(i.pos.xy),0)).r;\n"
            "float scene_z=particle_params.x/(scene_depth-particle_params.y);\n"
            "float particle_z=particle_params.x/(i.pos.z-particle_params.y);\n"
            "particle_fade=saturate((scene_z-particle_z)/particle_params.z);\n"
            "if(!isfinite(particle_fade)) particle_fade=1;\n"
            "}\n"
            "outc.a*=particle_fade*particle_params.w;\n");
    }
    if(sh.window_ssr || sh.water_surface) {
        auto at=src.find("float4 zparams;");
        if(at!=std::string::npos) src.insert(at+std::strlen("float4 zparams;"),
            "\nfloat4 ray_capture; float4 particle_params; float4 ssr_projection; float4 ssr_depth; float4 ssr_controls; float4 ssr_jitter; float4 ssr_world[3]; float4 water_params; float4 water_light; float4 water_light_color;");
        at=src.find("return outc;");
        if(at!=std::string::npos) {
            auto shaders = mods::Service<blackout::RasterShaders>(blackout::RasterShaderService);
            if (!shaders) return;
            src.insert(at, sh.water_surface ? shaders->Water : shaders->Reflections);
        }
    }
    if (sh.near_depth) src = NearDepthHlsl(std::move(src));
    sh.ps_code = Compile(src, "main", "ps_5_0", sh.ph);
    shader_src_[sh.pkey ^ kPixelKeySalt] = sh.ph;
}

void KeyBlend(const State& s, PsoKey& k) {
    k.blend = SimpleState(s, kMBlendEnable) != 0;
    if (k.blend) {
        k.src = SimpleState(s, kMSrcBlend);
        k.dst = SimpleState(s, kMDestBlend);
        k.op = SimpleState(s, kMBlendOp);
    }
    uint32_t cw = SimpleState(s, kMColorWriteEnable);
    // console ARGB bytes to D3D12 RGBA bits
    k.wmask = ((cw >> 16) & 1) | ((cw >> 8) & 1) << 1 | (cw & 1) << 2 | ((cw >> 24) & 1) << 3;
}

constexpr float kDepth24Max = 16777215.0f;  // 2^24 minus 1: a 24 bit depth buffer's units per 1.0

// stencil bit 7 marks a blended or alpha tested surface for the occlusion pass; the game never tests stencil
constexpr uint32_t kAoStencilBit = 0x80;
constexpr uint32_t kReflectionStencilBit = 0x40;
constexpr uint32_t kMetalStencilBit = 0x10;
constexpr uint32_t kFirstPersonStencilBit = 0x20;
bool RayTracingRequested();
bool RayMaterialCapture();
constexpr uint32_t kStencilAlways = 0x207;    // D3DCMP_ALWAYS
constexpr uint32_t kStencilKeep = 0x1E00;     // D3DSTENCILOP_KEEP
constexpr uint32_t kStencilReplace = 0x1E01;  // D3DSTENCILOP_REPLACE
constexpr uint32_t kAlphaKillEnable = 4;      // D3DTALPHAKILL_ENABLE

bool D3D12Backend::MarksOcclusion(const PsoKey& k) const {
    bool active = game::Opt().EnhancedShaders() || (ao_frame_ != 0 && ao_frame_ == presents_);
#ifdef BLACK_ENABLE_DXR
    active |= (m_RayPass && m_RayPass->available()) && RayTracingRequested();
#endif
#ifdef BLACK_ENABLE_FSR
    active |= fsr_test_enabled_;
#endif
    if (!active || k.sten || !k.zen || !k.zwrite) return false;
    return bound_ds_ && bound_ds_->gw == guest_w_ && bound_ds_->gh == guest_h_;
}

void KeyOcclusionMark(PsoKey& k) {
    k.ao_mark = 1;
    k.sten = 1;
    k.sfunc = kStencilAlways;
    k.swmask = kAoStencilBit;
#ifdef BLACK_ENABLE_FSR
    k.swmask |= kFirstPersonStencilBit;
#endif
#ifdef BLACK_ENABLE_DXR
    if (RayTracingRequested()) k.swmask |= kReflectionStencilBit | kMetalStencilBit;
#endif
    if (game::Opt().EnhancedShaders()) k.swmask |= kReflectionStencilBit | kMetalStencilBit | kFirstPersonStencilBit;
    k.sfail = kStencilKeep;
    k.szfail = kStencilKeep;
    k.spass = kStencilReplace;
}

bool Translucent(const State& s, const PsoKey& k) {
    if (k.blend || SimpleState(s, kMAlphaTestEnable)) return true;
    for (int i = 0; i < 4; i++) {
        if (s.textures[i] && s.tss[size_t(i)][kTssAlphaKill] == kAlphaKillEnable) return true;
    }
    return false;
}

void D3D12Backend::KeyDepthStencil(const State& s, const Assembled& a, PsoKey& k) {
    k.zen = s.rs[kRsZEnable] != 0;
    if (k.zen) {
        k.zwrite = SimpleState(s, kMZWriteEnable) != 0;
        k.zfunc = SimpleState(s, kMZFunc);
    }
    k.sten = s.rs[kRsStencilEnable] != 0;
    if (k.sten) {
        k.sfunc = SimpleState(s, kMStencilFunc);
        k.smask = SimpleState(s, kMStencilMask) & 0xFF;
        k.swmask = SimpleState(s, kMStencilWriteMask) & 0xFF;
        k.sfail = s.rs[kRsStencilFail];
        k.szfail = SimpleState(s, kMStencilZFail);
        k.spass = SimpleState(s, kMStencilPass);
    }
    if (MarksOcclusion(k)) KeyOcclusionMark(k);
    // polygon offset: bias in depth buffer units, the target is always 24 bit; the slope is per console pixel,
    // and an upscaled target's pixels are smaller
    if (a.topology == Topology::Triangles && SimpleState(s, kMSolidOffsetEnable)) {
        k.zbias = int32_t(std::lround(Bits(SimpleState(s, kMDepthOffset)) * kDepth24Max / s.zscale));
        k.zslope = Bits(SimpleState(s, kMSlopeScale)) * (bound_ds_ ? float(bound_ds_->w) / bound_ds_->gw : 1.0f);
    }
}

void KeyRasterizer(const State& s, const Assembled& a, PsoKey& k) {
    uint32_t cull = s.rs[kRsCullMode];
    k.cull = cull != 0 && a.topology == Topology::Triangles;
    k.ccw = cull == kCullCw;  // culling clockwise leaves counter clockwise as the front
    k.fill = s.rs[kRsFillMode];
    k.unclipped = NearDepth(s);
}

void D3D12Backend::BuildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, PsoKey& k) {
    std::memset(&k, 0, sizeof(k));
    k.vs = vh;
    k.ps = ph;
    k.regs = a.regs;
    for (int r = 0; r < 16; r++) {
        if ((a.regs >> r) & 1) {
            const VertexElement& e = a.elements[size_t(r)];
            k.elements[r] = e.format | uint32_t(e.buffer) << 8 | uint32_t(e.offset) << 16;
        }
    }
    k.topo = uint32_t(a.topology);
    k.has_rt = bound_rt_ != nullptr;
    k.has_ds = bound_ds_ != nullptr;
    k.rtfmt = bound_rt_ ? bound_rt_->fmt : 0;
    uint32_t samples = Ms(bound_rt_ ? *bound_rt_ : *bound_ds_);
    k.msaa = samples > 1 ? samples : 0;
    KeyBlend(s, k);
    if (k.has_ds) KeyDepthStencil(s, a, k);
    KeyRasterizer(s, a, k);
}

// alpha test off: compare always, in Cmp() minus 1 terms like the enabled test
constexpr float kAlphaTestAlways = float(D3D12_COMPARISON_FUNC_ALWAYS - 1);

void FillFogConstants(const State& s, DrawConstants& c) {
    if (!s.rs[kRsFogEnable]) return;
    c.fog[0] = Bits(s.rs[kRsFogStart]);
    c.fog[1] = Bits(s.rs[kRsFogEnd]);
    c.fog[2] = Bits(s.rs[kRsFogDensity]);
    c.fog[3] = float(s.rs[kRsFogTableMode]);
}

void FillSurfaceConstants(const State& s, GuestExtent size, DrawConstants& c) {
    c.surf[0] = float(size.w);
    c.surf[1] = float(size.h);
    c.surf[2] = 1.0f / s.zscale;
    Color(s.rs[kRsFogColor], c.fog_color);
    c.misc[0] = float(SimpleState(s, kMAlphaRef) & 0xFF);
    c.misc[1] = SimpleState(s, kMAlphaTestEnable) ? float(Cmp(SimpleState(s, kMAlphaFunc)) - 1) : kAlphaTestAlways;
    c.misc[2] = float(Cmp(s.rs[kRsShadowFunc]) - 1);
    c.misc[3] = s.rs[kRsSpecularEnable] ? 1.0f : 0.0f;
}

void FillCombinerConstants(const State& s, DrawConstants& c) {
    for (int i = 0; i < 8; i++) {
        Color(SimpleState(s, kMPsConstant0 + i * 4), c.pc[i * 2]);
        Color(SimpleState(s, kMPsConstant1 + i * 4), c.pc[i * 2 + 1]);
    }
    Color(SimpleState(s, kMPsFinalConstant0), c.pc[16]);
    Color(SimpleState(s, kMPsFinalConstant1), c.pc[17]);
    Color(s.rs[kRsTextureFactor], c.tfactor);
}

constexpr float kGlowBoxTexels = 3.0f;  // console texels across the box each wide tap averages
constexpr float kBlurTapTexels = 7.0f / 6;  // console texels between a blur's taps

void D3D12Backend::FillTexelConstants(int i, const TextureDesc& d, const DrawTextures& stages, DrawConstants& c) {
    c.texsize[i][0] = float(d.width);
    c.texsize[i][1] = float(d.height);
    if (!stages.rt[i]) return;
    float k = stages.k[i];
    // a 3 console texel box per tap keeps the console chain's glow width and brightness; a blur's taps
    // are 7/6 texel apart, so each covers that much, a sample per host texel
    if (stages.wide[i] > 0) {
        bool blur = stages.blur[i];
        float fw = blur ? kBlurTapTexels : kGlowBoxTexels;
        float per_texel = blur ? 1.0f : 0.5f;
        float n = std::ceil(fw * stages.wide[i] * per_texel);
        c.spread[i][0] = fw / (n * float(d.width) * k);
        c.spread[i][1] = fw / (n * float(d.height) * k);
        c.spread[i][2] = n;
    }
}

void D3D12Backend::FillTextureConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages,
                                        DrawConstants& c) {
    for (int i = 0; i < 4; i++) {
        TextureDesc d;
        if (s.textures[size_t(i)] && Describe(s.textures[size_t(i)], d)) FillTexelConstants(i, d, stages, c);
        if (stages.rt[i]) c.rtshift[i] = RenderTargetShift(s, sh);
        const auto& t = s.tss[size_t(i)];
        c.bump[i][0] = Bits(t[kTssBumpEnvMat00]);
        c.bump[i][1] = Bits(t[kTssBumpEnvMat01]);
        c.bump[i][2] = Bits(t[kTssBumpEnvMat10]);
        c.bump[i][3] = Bits(t[kTssBumpEnvMat11]);
        c.bumpl[i][0] = Bits(t[kTssBumpEnvLScale]);
        c.bumpl[i][1] = Bits(t[kTssBumpEnvLOffset]);
    }
}

void MatMul(const float* x, const float* y, float* o) {
    for (int r = 0; r < 4; r++) {
        for (int col = 0; col < 4; col++) {
            o[r * 4 + col] = x[r * 4] * y[col] + x[r * 4 + 1] * y[4 + col] + x[r * 4 + 2] * y[8 + col] +
                             x[r * 4 + 3] * y[12 + col];
        }
    }
}

// HLSL mul(row vector, matrix) with column major packing wants the transpose
void Transpose(const float* m, float* o) {
    for (int r = 0; r < 4; r++) {
        for (int col = 0; col < 4; col++) o[col * 4 + r] = m[r * 4 + col];
    }
}

void InverseTranspose3x3(const float* wv, float* n) {
    float det = wv[0] * (wv[5] * wv[10] - wv[6] * wv[9]) - wv[1] * (wv[4] * wv[10] - wv[6] * wv[8]) +
                wv[2] * (wv[4] * wv[9] - wv[5] * wv[8]);
    float id = det != 0 ? 1.0f / det : 0.0f;
    for (int r = 0; r < 3; r++) {
        for (int col = 0; col < 3; col++) {
            int r1 = (r + 1) % 3;
            int r2 = (r + 2) % 3;
            int c1 = (col + 1) % 3;
            int c2 = (col + 2) % 3;
            n[r * 4 + col] = (wv[r1 * 4 + c1] * wv[r2 * 4 + c2] - wv[r1 * 4 + c2] * wv[r2 * 4 + c1]) * id;
        }
    }
}

// D3DTRANSFORMSTATETYPE indices into s.transforms
constexpr size_t kTsView = 2;
constexpr size_t kTsProjection = 3;
constexpr size_t kTsTexture0 = 16;
constexpr size_t kTsWorld = 256;

void FillTransformConstants(const State& s, GuestExtent size, DrawConstants& c) {
    uint32_t gw = size.w;
    uint32_t gh = size.h;
    // world, view, projection, then the viewport inside the target
    float wv[16];
    float wvp[16];
    MatMul(s.transforms[kTsWorld].data(), s.transforms[kTsView].data(), wv);
    MatMul(wv, s.transforms[kTsProjection].data(), wvp);
    const auto& v = s.viewport;
    float sx = float(v.w) / gw;
    float sy = float(v.h) / gh;
    float ox = (2.0f * v.x + v.w) / gw - 1;
    float oy = 1 - (2.0f * v.y + v.h) / gh;
    float vpm[16] = {sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, v.max_z - v.min_z, 0, ox, oy, v.min_z, 1};
    float full[16];
    MatMul(wvp, vpm, full);
    Transpose(full, c.wvp);
    Transpose(wv, c.wv);
    // normals take the inverse transpose of the upper 3x3
    float n[16] = {};
    InverseTranspose3x3(wv, n);
    Transpose(n, c.wvn);
    for (int t = 0; t < 4; t++) Transpose(s.transforms[kTsTexture0 + size_t(t)].data(), c.tm[t]);
}

// D3DLIGHT8 as floats: Type, Diffuse[4], Specular[4], Ambient[4], Position[3], Direction[3], Range, Falloff,
// Attenuation0 to 2, Theta, Phi
constexpr int kLightFloats = 26;
constexpr int kLightDiffuse = 1;
constexpr int kLightSpecular = 5;
constexpr int kLightAmbient = 9;
constexpr int kLightPosition = 13;
constexpr int kLightDirection = 16;
constexpr int kLightRange = 19;
constexpr int kLightFalloff = 20;
constexpr int kLightAttenuation0 = 21;
constexpr int kLightAttenuation1 = 22;
constexpr int kLightAttenuation2 = 23;
constexpr int kLightTheta = 24;
constexpr int kLightPhi = 25;

void LightToView(const std::array<uint32_t, kLightFloats>& l, const float* vm, float (&o)[7][4]) {
    float f[kLightFloats];
    std::memcpy(f, l.data(), sizeof(f));
    for (int j = 0; j < 4; j++) {
        o[0][j] = f[kLightDiffuse + j];
        o[1][j] = f[kLightSpecular + j];
        o[2][j] = f[kLightAmbient + j];
    }
    const float* pos = f + kLightPosition;
    const float* dir = f + kLightDirection;
    for (int j = 0; j < 3; j++) {
        o[3][j] = pos[0] * vm[j] + pos[1] * vm[4 + j] + pos[2] * vm[8 + j] + vm[12 + j];
        o[4][j] = dir[0] * vm[j] + dir[1] * vm[4 + j] + dir[2] * vm[8 + j];
    }
    o[3][3] = f[kLightRange];
    o[4][3] = f[kLightFalloff];
    o[5][0] = f[kLightAttenuation0];
    o[5][1] = f[kLightAttenuation1];
    o[5][2] = f[kLightAttenuation2];
    o[6][0] = std::cos(f[kLightTheta] * 0.5f);
    o[6][1] = std::cos(f[kLightPhi] * 0.5f);
}

void FillLightConstants(const State& s, const FixedKey& fk, DrawConstants& c) {
    std::memcpy(c.mat, s.material.data(), sizeof(float) * 16);
    c.mat[4][0] = s.material[16];
    Color(s.rs[kRsAmbient], c.amb);
    // lights to view space
    const float* vm = s.transforms[kTsView].data();
    for (int i = 0; i < 8; i++) {
        if (!((fk.types >> (i * 2)) & 3)) continue;
        LightToView(s.lights[size_t(i)], vm, c.lt[i]);
    }
}

float D3D12Backend::TargetScale() const {
    const Target* t = bound_rt_ ? bound_rt_ : bound_ds_;
    if (!t || !t->gw) return 1;
    return float(t->w) / float(t->gw);
}

// the XDK's screen space offset puts the console's positions half a pixel right and down of the host's, unless a
// program writes them without c-37; render target reads move back that far (TexUv)
float D3D12Backend::RenderTargetShift(const State& s, const DrawShaders& sh) const {
    bool offset = !sh.prog || ReadsViewportOffset(s.vs->program);
    return offset ? -0.5f * TargetScale() : 0.0f;
}

void D3D12Backend::UploadConstants(const State& s, const DrawShaders& sh, const PsoKey& k, const DrawTextures& stages,
                                   GuestExtent size, DrawConstants& c) {
    Alloc vc = Upload(sizeof(s.vsc), 256);
    std::memcpy(vc.cpu, s.vsc.data(), sizeof(s.vsc));
    Alloc dc = Upload(sizeof(DrawConstants) + 192, 256);
    FillSurfaceConstants(s, size, c);
    FillFogConstants(s, c);
    FillCombinerConstants(s, c);
    if (ext_) ext_->Constants(reinterpret_cast<float(*)[4]>(vc.cpu), c.ext, bound_rt_, k.blend ? k.src : 1);
    FillTextureConstants(s, sh, stages, c);
    if (sh.fixed_transform) {
        FillTransformConstants(s, size, c);
        FillLightConstants(s, sh.fk, c);
    }
    std::memcpy(dc.cpu, &c, sizeof(c));
    const float ray_capture[4] = {ray_material_, ray_lightmap_, ray_shading_, 0};
    std::memcpy(static_cast<uint8_t*>(dc.cpu) + sizeof(c), ray_capture, sizeof(ray_capture));
    const float particle_params[4] = {particle_projection_[0], particle_projection_[1],
        sh.soft_particle ? std::min(game::Opt().particle_fade,500u)/100.f : 0.f,
        std::min(game::Opt().particle_opacity,100u)/100.f};
    std::memcpy(static_cast<uint8_t*>(dc.cpu)+sizeof(c)+16,particle_params,sizeof(particle_params));
    if(sh.window_ssr || sh.water_surface) {
        float reflection[40] = {};
        std::copy_n(reflection_projection_,4,reflection);
        reflection[4]=particle_projection_[0];reflection[5]=particle_projection_[1];
        reflection[6]=float(bound_rt_->w);reflection[7]=float(bound_rt_->h);
        reflection[8]=std::min(sh.water_surface ? game::Opt().water_reflections : game::Opt().shader_reflections,200u)/100.f;
        reflection[9]=float(std::clamp(game::Opt().shader_reflection_steps,8u,96u));
        reflection[10]=float(std::clamp(game::Opt().shader_reflection_distance,2u,40u));
#ifdef BLACK_ENABLE_FSR
        auto jitter=FSRSceneJitter(s,bound_rt_);reflection[12]=jitter[0];reflection[13]=jitter[1];
#endif
        for(int axis=0;axis<3;++axis) {
            for(int j=0;j<3;++j) reflection[16+axis*4+j]=reflection_view_[axis*4+j];
            reflection[19+axis*4]=-(reflection_view_[axis*4]*reflection_view_[12]+
                reflection_view_[axis*4+1]*reflection_view_[13]+reflection_view_[axis*4+2]*reflection_view_[14]);
        }
        static const auto water_epoch=PerfClock::now();
        reflection[28]=float(std::chrono::duration<double>(PerfClock::now()-water_epoch).count())*
            std::min(game::Opt().water_speed,200u)/100.f;
        reflection[29]=std::min(game::Opt().water_waves,200u)/100.f;
        reflection[30]=std::clamp(game::Opt().water_scale,25u,400u)/100.f;
        std::copy_n(water_light_,4,reflection+32);
        std::copy_n(water_light_color_,4,reflection+36);
        std::memcpy(static_cast<uint8_t*>(dc.cpu)+sizeof(c)+32,reflection,sizeof(reflection));
    }
    cl_->SetGraphicsRootConstantBufferView(0, vc.gpu);
    cl_->SetGraphicsRootConstantBufferView(1, dc.gpu);
}

void D3D12Backend::CaptureTextures(const State& s, const DrawTextures& stages) {
    for (int i = 0; i < 4; i++) {
        ID3D12Resource* res = stages.res[i];
        TextureDesc d;
        if (!s.textures[size_t(i)] || !Describe(s.textures[size_t(i)], d)) continue;
        bool tg = targets_.count(TargetMapKey(d.data, Format(d.format).depth));
        fprintf(cap_, " | t%d %08X fmt %X %ux%u%s%s", i, d.data, d.format, d.width, d.height, tg ? " target" : "",
                res ? "" : " unbound");
        const auto& sampler = s.tss[size_t(i)];
        fprintf(cap_, " mips=%u min=%u mag=%u mip=%u bias=%.4g maxmip=%u aniso=%u",
                stages.sv[i].ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2D ? stages.sv[i].Texture2D.MipLevels : d.levels,
                sampler[kTssMinFilter], sampler[kTssMagFilter], sampler[kTssMipFilter],
                double(Bits(sampler[kTssMipLodBias])), sampler[kTssMaxMipLevel], sampler[kTssMaxAnisotropy]);
        auto effective=StageSampler(s,i,stages,false,app::Get().aniso);
        fprintf(cap_, " host-filter=%u host-aniso=%u host-bias=%.4g hd=%u lod=%.4g..%.4g", unsigned(effective.Filter),
                effective.MaxAnisotropy,double(effective.MipLODBias),unsigned(stages.hd_replacement[i]),
                double(effective.MinLOD),double(effective.MaxLOD));
        if (res) {
            auto actual=res->GetDesc();
            fprintf(cap_, " uploaded=%llux%u", (unsigned long long)actual.Width, actual.Height);
        }

#ifdef BLACK_ENABLE_DXR
        if (!tg && !d.cube && !d.linear) {
            uint64_t hash = HDTextureHash(static_cast<const uint8_t*>(kernel::HostPtr(d.data)), LevelSize(d, 0));
            auto name = map_texture_names_.find(hash);
            if (name != map_texture_names_.end()) fprintf(cap_, " name=%s", name->second.c_str());
        }
#endif
        if (res && !tg && stages.info[i].kind == kTex2D && cap_seen_.insert(d.data).second) {
            cap_tex_.push_back({res, stages.sv[i].Format, d.data, d.width, d.height});
        }
    }
}

// s.vsc holds the 192 vertex shader constants in hardware order: D3D register + 96
constexpr int kVsConstants = 192;
constexpr int kVsConstantBias = 96;

void D3D12Backend::CaptureInputs(const State& s, const Assembled& a, const DrawConstants& c) {
    fprintf(cap_, "\n     verts");
    uint32_t n = 0;
    for (int r = 0; r < 16; r++) n += (a.regs >> r) & 1;
    for (size_t v = 0; v < std::min<size_t>(4, n ? a.vertices.size() / (n * 4) : 0); v++) {
        fprintf(cap_, " [");
        for (uint32_t k = 0; k < n * 4; k++) fprintf(cap_, " %g", a.vertices[v * n * 4 + k]);
        fprintf(cap_, " ]");
    }
    for (int r = 0; r < kVsConstants; r++) {
        const auto& v = s.vsc[r];
        if (v[0] || v[1] || v[2] || v[3]) {
            fprintf(cap_, "\n     c%d %g %g %g %g", r - kVsConstantBias, v[0], v[1], v[2], v[3]);
        }
    }
    fprintf(cap_, "\n     pc");
    for (size_t r = 0; r < std::size(c.pc); r++) {
        fprintf(cap_, " (%.3f %.3f %.3f %.3f)", c.pc[r][0], c.pc[r][1], c.pc[r][2], c.pc[r][3]);
    }
}

// the draw's line: its state, then its textures
void D3D12Backend::CaptureDraw(const State& s, uint32_t prim, uint32_t count, const PsoKey& k, const DrawConstants& c,
                               const DrawTextures& stages) {
    fprintf(cap_,
            "%04u draw rt %08X ds %08X prim %u count %u vs %08X ps %08X blend %u %X %X zen %u %X zwrite %u zbias %d %.2f cull %u cw %X c0 %.3f %.3f %.3f %.3f",
            cap_i_++, s.rt.data, bound_ds_ ? s.zs.data : 0, prim, count, s.vs_handle, s.ps ? s.ps->handle : 0, k.blend,
            k.src, k.dst, k.zen, k.zfunc, k.zwrite, k.zbias, k.zslope, k.cull, k.wmask, c.pc[0][0], c.pc[0][1],
            c.pc[0][2], c.pc[0][3]);
    CaptureTextures(s, stages);
}

// small draws: their inputs and constants; then ends the draw's line
void D3D12Backend::EndDrawCapture(const State& s, const Assembled& a, uint32_t count, const DrawConstants& c) {
    if (count <= kQuadVertices) CaptureInputs(s, a, c);
    fputc('\n', cap_);
    // Native light selection changes per object. A checkpoint alone only sees
    // the final selection, so retain each distinct submitted local light.
    for (unsigned slot = 0; slot < s.lights.size(); ++slot) {
        if (!(s.light_enable & (1u << slot))) continue;
        const auto& light = s.lights[slot];
        if (light[0] != 1 && light[0] != 2) continue;
        if (std::find(cap_lights_.begin(), cap_lights_.end(), light) != cap_lights_.end()) continue;
        cap_lights_.push_back(light);
        float values[26];
        std::memcpy(values, light.data(), sizeof(values));
        fprintf(cap_, "Local light %zu slot=%u draw=%u type=%u data", cap_lights_.size()-1, slot, cap_i_-1, light[0]);
        for (unsigned j = 1; j < 26; ++j) fprintf(cap_, " %.9g", values[j]);
        fputc('\n', cap_);
    }
}

// each shader once, as translated
void D3D12Backend::CaptureShader(const char* kind, uint64_t key, const std::string& src) {
    if (!cap_sh_.insert(key).second) return;
    char name[48];
    snprintf(name, sizeof(name), "%s_%016llX.hlsl", kind, (unsigned long long)key);
    if (FILE* f = _wfopen((cap_dir_ / name).c_str(), L"w")) {
        fwrite(src.data(), 1, src.size(), f);
        fclose(f);
    }
    fprintf(cap_, "     %s\n", name);
}

void D3D12Backend::CaptureShaders(const State& s, const Assembled& a, const DrawShaders& sh, const PixelKey& pk) {
    CaptureShader("vs", sh.vkey, VertexHlsl(s, a, sh));
    CaptureShader("ps", sh.pkey, PixelHlsl(pk));
}

D3D12_SRV_DIMENSION NullViewDimension(uint8_t kind) {
    if (kind == kTexCube) return D3D12_SRV_DIMENSION_TEXTURECUBE;
    if (kind == kTex3D) return D3D12_SRV_DIMENSION_TEXTURE3D;
    return D3D12_SRV_DIMENSION_TEXTURE2D;
}

// a stage without a texture gets a null view of its kind; the samplers read the views after
bool D3D12Backend::PrepareWindowReflection(const State& s, DrawTextures& stages, bool water) {
    if(!water) {
    if(!OcclusionFits(bound_rt_,bound_ds_) || !s.textures[0]) return false;
    TextureDesc texture;
    if(!Describe(s.textures[0],texture) || texture.linear || texture.cube) return false;
    uint64_t hash=HDTextureHash(static_cast<const uint8_t*>(kernel::HostPtr(texture.data)),LevelSize(texture,0));
    auto material=map_texture_names_.find(hash);
    if(material==map_texture_names_.end() ||
       (material->second!="Wilderness_Env_Map" && material->second!="NC_winReflection")) return false;
    }
    if(reflection_source_water_!=water) particle_depth_frame_=UINT64_MAX;
    if(!OcclusionFits(bound_rt_,bound_ds_) || !PrepareParticleDepth(s,stages)) return false;
    Target* rt=bound_rt_;
    D3D12_RESOURCE_STATES* state=nullptr;
    ID3D12Resource* source=Flat(*rt,state);
    if(!source) return false;
    auto desc=source->GetDesc();desc.Flags=D3D12_RESOURCE_FLAG_NONE;
    if(!reflection_source_ || reflection_source_->GetDesc().Width!=desc.Width ||
       reflection_source_->GetDesc().Height!=desc.Height || reflection_source_->GetDesc().Format!=desc.Format) {
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        ComPtr<ID3D12Resource> replacement;
        if(FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
           D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&replacement)))) return false;
        if(reflection_source_) CurrentFrame().garbage.push_back(reflection_source_);
        reflection_source_=std::move(replacement);
        reflection_source_state_=D3D12_RESOURCE_STATE_COPY_DEST;
        reflection_source_frame_=UINT64_MAX;
    }
    if(reflection_source_frame_!=presents_ || reflection_source_target_!=source || reflection_source_water_!=water) {
        cl_->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
        auto previous=*state;
        Transition(source,*state,D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(reflection_source_.Get(),reflection_source_state_,D3D12_RESOURCE_STATE_COPY_DEST);
        cl_->CopyResource(reflection_source_.Get(),source);
        Transition(source,*state,previous);
        Transition(reflection_source_.Get(),reflection_source_state_,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        reflection_source_frame_=presents_;reflection_source_target_=source;reflection_source_water_=water;
        bound_rt_=bound_ds_=nullptr;
    }
    if(!BindTargets(s)) return false;
    stages.res[2]=reflection_source_.Get();stages.sv[2]={};
    stages.sv[2].Format=rt->fmt;stages.sv[2].ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
    stages.sv[2].Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    stages.sv[2].Texture2D.MipLevels=1;
    return true;
}

// Read a separate depth snapshot: the native particle pass keeps its DSV bound.
bool D3D12Backend::PrepareParticleDepth(const State& s, DrawTextures& stages) {
    if(!bound_ds_ || !bound_rt_ || particle_projection_frame_!=presents_) return false;
    Target* ds=bound_ds_;
    if(ds->w!=bound_rt_->w || ds->h!=bound_rt_->h) return false;
    D3D12_RESOURCE_STATES* source_state=nullptr;
    ID3D12Resource* source=Flat(*ds,source_state);
    if(!source) return false;
    auto desc=source->GetDesc();
    if(desc.SampleDesc.Count!=1) return false;
    if(!particle_depth_ || particle_depth_->GetDesc().Width!=desc.Width ||
        particle_depth_->GetDesc().Height!=desc.Height || particle_depth_->GetDesc().Format!=desc.Format) {
        desc.Flags=D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        ComPtr<ID3D12Resource> replacement;
        if(FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&replacement)))) return false;
        if(particle_depth_) CurrentFrame().garbage.push_back(particle_depth_);
        particle_depth_=std::move(replacement);
        particle_depth_state_=D3D12_RESOURCE_STATE_COPY_DEST;
        particle_depth_frame_=UINT64_MAX;
    }
    if(particle_depth_frame_!=presents_ || particle_depth_source_!=source) {
        cl_->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
        auto previous=*source_state;
        Transition(source,*source_state,D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(particle_depth_.Get(),particle_depth_state_,D3D12_RESOURCE_STATE_COPY_DEST);
        cl_->CopyResource(particle_depth_.Get(),source);
        Transition(source,*source_state,previous);
        Transition(particle_depth_.Get(),particle_depth_state_,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        particle_depth_source_=source;particle_depth_frame_=presents_;
        bound_rt_=bound_ds_=nullptr;
    }
    if(!BindTargets(s)) return false;
    stages.res[3]=particle_depth_.Get();
    stages.sv[3]={};
    stages.sv[3].Format=SceneDepthSrvFormat();
    stages.sv[3].ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
    stages.sv[3].Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    stages.sv[3].Texture2D.MipLevels=1;
    return true;
}

void D3D12Backend::SetTextureViewsAndSamplers(const State& s, const Assembled& a, DrawTextures& stages) {
    uint32_t slot = AllocSrvSlots(4);
    for (int i = 0; i < 4; i++) {
        D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.sv[i];
        if (!stages.res[i]) {
            sv.ViewDimension = NullViewDimension(stages.info[i].kind);
            sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        }
        dev_->CreateShaderResourceView(stages.res[i], &sv, Cpu(srv_heap_.Get(), slot + i, srv_inc_));
    }
    cl_->SetGraphicsRootDescriptorTable(2, Gpu(srv_heap_.Get(), slot, srv_inc_));
    uint32_t samplers = EnsureStageSamplers(s, stages, AnyStageWraps(s) && UnitTexcoords(a));
    cl_->SetGraphicsRootDescriptorTable(3, Gpu(smp_heap_.Get(), samplers, smp_inc_));
}

// viewport covers the target, the guest viewport is in the shader; scissor clips to it
void D3D12Backend::SetViewportScissor(const State& s, uint32_t gw) {
    float W = float(bound_rt_ ? bound_rt_->w : bound_ds_->w);
    float H = float(bound_rt_ ? bound_rt_->h : bound_ds_->h);
    D3D12_VIEWPORT vp{0, 0, W, H, 0, 1};
#ifdef BLACK_ENABLE_FSR
    if (bound_ds_) {
        auto jitter = FSRSceneJitter(s, bound_rt_);
        vp.TopLeftX = jitter[0]; vp.TopLeftY = jitter[1];
        if (cap_ && s.rs[kRsZEnable]) fprintf(cap_, "FSR raster rt=%08X ds=%08X jitter=%.9g/%.9g\n",
            s.rt.data, s.zs.data, jitter[0], jitter[1]);
    }
#endif
    cl_->RSSetViewports(1, &vp);
    float sc = W / gw;
    LONG x0 = LONG(s.viewport.x * sc);
    LONG y0 = LONG(s.viewport.y * sc);
    LONG x1 = LONG((s.viewport.x + s.viewport.w) * sc);
    LONG y1 = LONG((s.viewport.y + s.viewport.h) * sc);
    if (s.scissor_count) {
        x0 = std::max(x0, LONG(s.scissors[0] * sc));
        y0 = std::max(y0, LONG(s.scissors[1] * sc));
        x1 = std::min(x1, LONG(s.scissors[2] * sc));
        y1 = std::min(y1, LONG(s.scissors[3] * sc));
    }
    D3D12_RECT rect{std::clamp<LONG>(x0, 0, LONG(W)), std::clamp<LONG>(y0, 0, LONG(H)),
                    std::clamp<LONG>(x1, 0, LONG(W)), std::clamp<LONG>(y1, 0, LONG(H))};
    cl_->RSSetScissorRects(1, &rect);
}

void D3D12Backend::SetBlendFactorStencilRef(const State& s, const PsoKey& k) {
    float bf[4];
    Color(SimpleState(s, kMBlendColor), bf);
    cl_->OMSetBlendFactor(bf);
    uint32_t ref = SimpleState(s, kMStencilRef) & 0xFF;
    if (k.ao_mark) {
        ref = (first_person_ || k.unclipped || (Translucent(s, k) && !reflective_metal_)) ? kAoStencilBit : 0;
#ifdef BLACK_ENABLE_FSR
        if (first_person_) ref |= kFirstPersonStencilBit;
#endif
        bool reflections = game::Opt().EnhancedShaders();
        if (game::Opt().EnhancedShaders() && first_person_) ref |= kFirstPersonStencilBit;
#ifdef BLACK_ENABLE_DXR
        reflections |= RayTracingRequested();
#endif
        // Until original roughness is recovered, only environment-mapped draws
        // opt into reflections. Ordinary diffuse floors must stay matte.
        if (!ref && reflections) {
            if (reflective_metal_) ref |= kReflectionStencilBit | kMetalStencilBit;
            for (uint32_t texture : s.textures) {
                TextureDesc desc;
                if (texture && Describe(texture, desc) && desc.cube) {
                    ref |= kReflectionStencilBit;
                    break;
                }
            }
        }
    }
    cl_->OMSetStencilRef(ref);
}

D3D_PRIMITIVE_TOPOLOGY PrimitiveTopology(const Assembled& a) {
    if (a.topology == Topology::Points) return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
    if (a.topology == Topology::Lines) {
        return a.strip ? D3D_PRIMITIVE_TOPOLOGY_LINESTRIP : D3D_PRIMITIVE_TOPOLOGY_LINELIST;
    }
    return a.strip ? D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

void D3D12Backend::UploadVertexBuffers(const Assembled& a) {
    D3D12_VERTEX_BUFFER_VIEW vbv[16];
    for (uint32_t i = 0; i < a.buffer_count; i++) {
        const VertexBuffer& b = a.buffers[i];
        Alloc vb = Upload(b.bytes, 16);
        std::memcpy(vb.cpu, b.src, b.bytes);
        vbv[i] = {vb.gpu, b.bytes, b.stride};
    }
    cl_->IASetVertexBuffers(0, a.buffer_count, vbv);
}

void D3D12Backend::DrawGeometry(const Assembled& a) {
    UploadVertexBuffers(a);
    cl_->IASetPrimitiveTopology(PrimitiveTopology(a));
    if (a.index_count) {
        uint32_t ibytes = a.index_count * (a.index16 ? 2 : 4);
        Alloc ib = Upload(ibytes, 4);
        std::memcpy(ib.cpu, a.index_src, ibytes);
        D3D12_INDEX_BUFFER_VIEW ibv{ib.gpu, ibytes, a.index16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT};
        cl_->IASetIndexBuffer(&ibv);
        cl_->DrawIndexedInstanced(a.index_count, 1, 0, a.base_vertex, 0);
    } else {
        cl_->DrawInstanced(a.draw_count, 1, 0, 0);
    }
}

// calls the extension's EndDraw on every return from Draw once made
struct DrawEnd {
    Extension* e;
    ~DrawEnd() {
        if (e) e->EndDraw();
    }
};

// Assemble, timed and counted
bool D3D12Backend::AssembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count,
                                const uint8_t* indices, Assembled& a) {
    auto perf_t = PerfClock::now();
    bool assembled = Assemble(s, prim, start, count, indices, a);
    g_perf.assemble += PerfMs(perf_t);
    g_perf.verts += a.vertex_count;
    g_perf.raw += a.vertices.empty();
    return assembled;
}

bool RayTracingRequested() {
#ifndef BLACK_ENABLE_DXR
    return false;
#else
    const auto& o = game::Opt();
    if (!o.AllowsRayTracing()) return false;
    return o.raytraced_ao || o.raytraced_shadows || o.raytraced_reflections || o.raytraced_volumetrics || o.raytraced_gi || o.raytracing_debug != 0;
#endif
}

bool RayMaterialCapture() {
#ifndef BLACK_ENABLE_DXR
    return false;
#else
    const auto& o = game::Opt();
    if (!o.AllowsRayTracing()) return false;
    return o.raytraced_reflections || o.raytracing_debug == 3 ||
        (o.raytracing_debug >= 7 && o.raytracing_debug <= 9) || o.raytracing_debug == 11;
#endif
}

bool D3D12Backend::PrepareRayCapture(const State& s, const Assembled& a, const PsoKey& k, const DrawTextures& stages, uint64_t pixel_key) {
    ray_material_ = -1;
    ray_lightmap_ = -1;
    ray_shading_ = game::Opt().EnhancedShaders() && pixel_key == 0xBC3D1429AB63D226ull ? 2.f : 0.f;
    ray_glass_ = false;
    bool capture = game::Opt().EnhancedShaders() && (game::Opt().shader_shadows || game::Opt().shader_shafts);
#ifdef BLACK_ENABLE_DXR
    capture |= game::g_raytracing_available.load() && (m_RayPass && m_RayPass->available()) && RayTracingRequested();
#endif
    // Reject non-world draws before hashing a texture or looking up materials.
    if (!capture ||
        !OcclusionFits(bound_rt_, bound_ds_) || a.pretransformed || a.topology != Topology::Triangles ||
        !k.zen || first_person_ || k.unclipped) return false;
#ifdef BLACK_ENABLE_DXR
    if (RayMaterialCapture() && !k.zwrite && k.blend && k.src == 0x302 && k.dst == 0x303 &&
        s.textures[0] && stages.res[0] && stages.sv[0].ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2D) {
        TextureDesc desc;
        if (Describe(s.textures[0], desc) && !desc.cube && !desc.linear) {
            uint64_t hash = HDTextureHash(static_cast<const uint8_t*>(kernel::HostPtr(desc.data)), LevelSize(desc, 0));
            auto name = map_texture_names_.find(hash);
            // Captured Treneska and Dockyard panes share the same sphere-map
            // vertex shader and combiner: env + specular * (1-env), vertex alpha.
            ray_glass_ = name != map_texture_names_.end() &&
                (name->second == "Wilderness_Env_Map" || name->second == "NC_winReflection");
        }
    }
#endif
    static unsigned glass_reports = 0;
    if (ray_glass_ && glass_reports++ < 3) LOGR("RT glass eligibility: pre=%u topology=%u fits=%u first=%u unclipped=%u consumed=%u",
        unsigned(a.pretransformed), unsigned(a.topology), unsigned(OcclusionFits(bound_rt_, bound_ds_)),
        unsigned(first_person_), unsigned(k.unclipped), unsigned(CurrentFrame().ray_generation == presents_ && CurrentFrame().ray_consumed));
    // This shader always outputs alpha 1; base alpha controls reflection strength,
    // not coverage, even when the guest leaves alpha blending enabled.
    const bool opaque_metal = pixel_key == 0xBC3D1429AB63D226ull && k.zen && k.zwrite &&
        (!k.blend || (k.src == 1 && k.dst == 0) || (k.src == 0x302 && k.dst == 0x303));
    bool cutout = !ray_glass_ && !opaque_metal && Translucent(s, k);
    TextureDesc alpha_desc;
    if (cutout && (!s.textures[0] || !Describe(s.textures[0], alpha_desc) || alpha_desc.cube || alpha_desc.linear ||
        !stages.res[0] || stages.sv[0].ViewDimension != D3D12_SRV_DIMENSION_TEXTURE2D ||
        (k.blend && (k.src != 0x302 || k.dst != 0x303)))) return false;
    if (!k.zwrite && !ray_glass_) return false;
    Frame& f = CurrentFrame();
    if (f.ray_generation == presents_ && f.ray_consumed) return false;
    // Freeze the layout for the whole capture, even if options change mid-frame.
    const uint32_t capture_stride = f.ray_generation == presents_ ? f.ray_capture_stride :
                                   RayMaterialCapture() ? 64 : 32;
    const uint64_t capture_bytes = uint64_t(kRayVertexLimit) * capture_stride;
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    if (!f.ray_vertices || f.ray_buffer_bytes != capture_bytes) {
        auto vb = BufferDesc(capture_bytes);
        ComPtr<ID3D12Resource> vertices;
        if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &vb,
                D3D12_RESOURCE_STATE_STREAM_OUT, nullptr, IID_PPV_ARGS(&vertices)))) {
            LOGE("DXR: stream-output allocation failed; effects disabled");
            game::g_raytracing_available.store(false);
            return false;
        }
        if (f.ray_vertices) f.garbage.push_back(f.ray_vertices);
        f.ray_vertices = std::move(vertices);
        f.ray_buffer_bytes = capture_bytes;
        f.ray_vertices_state = D3D12_RESOURCE_STATE_STREAM_OUT;
        LOGR("DXR capture buffer: %llu MiB, %u bytes per vertex", capture_bytes / (1024 * 1024), capture_stride);
    }
    if (!f.ray_count || !f.ray_readback) {
        D3D12_HEAP_PROPERTIES readback{D3D12_HEAP_TYPE_READBACK};
        auto cb = BufferDesc(8);
        if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &cb,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&f.ray_count))) ||
            FAILED(dev_->CreateCommittedResource(&readback, D3D12_HEAP_FLAG_NONE, &cb,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&f.ray_readback)))) {
            LOGE("DXR: stream-output counter allocation failed; effects disabled");
            game::g_raytracing_available.store(false);
            return false;
        }
        f.ray_count_state = D3D12_RESOURCE_STATE_COPY_DEST;
    }
    if (f.ray_generation != presents_) {
        Transition(f.ray_count.Get(), f.ray_count_state, D3D12_RESOURCE_STATE_COPY_DEST);
        Alloc zero = Upload(8, 8);
        std::memset(zero.cpu, 0, 8);
        cl_->CopyBufferRegion(f.ray_count.Get(), 0, zero.res, zero.off, 8);
        Transition(f.ray_count.Get(), f.ray_count_state, D3D12_RESOURCE_STATE_STREAM_OUT);
        Transition(f.ray_vertices.Get(), f.ray_vertices_state, D3D12_RESOURCE_STATE_STREAM_OUT);
        f.ray_generation = presents_;
        f.ray_capture_stride = capture_stride;
        f.ray_vertex_count = 0;
        f.ray_consumed = false;
        f.ray_alpha_resources.clear();
        f.ray_alpha_views.clear();
        f.ray_ranges.clear();
        f.ray_lights.clear();
    }
    // Keep distinct native local lights seen on world geometry. Slots are reused
    // per object; keeping only the final eight loses earlier emitters.
    for (unsigned slot = 0; slot < s.lights.size(); ++slot) {
        if (!(s.light_enable & (1u << slot))) continue;
        const auto& light = s.lights[slot];
        if (light[0] != 1 && light[0] != 2) continue;
        if (f.ray_lights.size() >= 128) break;
        if (std::find(f.ray_lights.begin(), f.ray_lights.end(), light) == f.ray_lights.end())
            f.ray_lights.push_back(light);
    }
    uint64_t n = a.index_count ? a.index_count : a.draw_count;
    n = a.strip ? (n > 2 ? (n - 2) * 3 : 0) : (n / 3) * 3;
    if (!n || n > kRayVertexLimit - f.ray_vertex_count) {
        LOG_FIRST(1, "DXR: frame geometry cap reached; remaining draws are raster-only");
        return false;
    }
    // RT uses a fixed geometry-offset table. Raster shadows bind a texture per
    // range and do not share that limit. Texture changes can create many ranges
    // in foliage-heavy scenes even while the captured vertex count is small.
    const bool raster_capture = game::Opt().EnhancedShaders() && !RayTracingRequested();
    if (!raster_capture && (f.ray_ranges.empty() ||
        f.ray_ranges.back().Alpha != cutout || f.ray_ranges.back().Glass != ray_glass_) &&
        f.ray_ranges.size() >= 256) return false;
    auto capture_texture = [&](unsigned stage, size_t first, size_t limit) -> float {
        if (!s.textures[stage]) return -1;
        if (!stages.res[stage] || stages.sv[stage].ViewDimension != D3D12_SRV_DIMENSION_TEXTURE2D) return -2;
        size_t id = first, empty = limit;
        for (; id < limit; ++id) {
            if (id >= f.ray_alpha_resources.size() || !f.ray_alpha_resources[id]) {
                if (empty == limit) empty = id;
                continue;
            }
            if (f.ray_alpha_resources[id].Get() == stages.res[stage] &&
                std::memcmp(&f.ray_alpha_views[id], &stages.sv[stage], sizeof(stages.sv[stage])) == 0) break;
        }
        if (id == limit) {
            id = empty;
            if (id < limit) {
                if (f.ray_alpha_resources.size() <= id) {
                    f.ray_alpha_resources.resize(id + 1);
                    f.ray_alpha_views.resize(id + 1);
                }
                f.ray_alpha_resources[id] = stages.res[stage];
                f.ray_alpha_views[id] = stages.sv[stage];
            }
        }
        return id < limit ? float(id) : -2.f;
    };
    if (cutout || f.ray_capture_stride == 64) {
        // Reserve half the table for alpha coverage so opaque materials cannot
        // evict foliage. Missing opaque materials never fall back to screen color.
        ray_material_ = capture_texture(0, cutout ? 0 : 128, cutout ? 128 : 256);
        if (cutout && ray_material_ < 0) return false;
    }
    // Verified diffuse combiner in Treneska and Dockyard: (base - lightmap.rgb)
    // * lightmap.a. The latter shader adds a separate environment lobe afterward.
    if (f.ray_capture_stride == 64 && !ray_glass_ &&
        (pixel_key == 0xC50BE160550C438Eull || pixel_key == 0xBC3D1429AB63D226ull)) {
        ray_shading_ = opaque_metal ? 2.f : 1.f;
        ray_lightmap_ = capture_texture(1, 128, 256);
        static unsigned metal_reports = 0;
        if (ray_shading_ == 2 && metal_reports++ < 3)
            LOGR("RT metal receiver: %llu vertices, base %.0f lightmap %.0f", (unsigned long long)n, ray_material_, ray_lightmap_);
        LOG_FIRST(2, "DXR: captured subtractive lightmap material");
    }
    const int material = cutout && game::Opt().EnhancedShaders() ? int(ray_material_) : -1;
    if (!f.ray_ranges.empty() && f.ray_ranges.back().Alpha == cutout &&
        f.ray_ranges.back().Glass == ray_glass_ && f.ray_ranges.back().Material == material)
        f.ray_ranges.back().Count += uint32_t(n);
    else {
        if (!raster_capture && f.ray_ranges.size() >= 256) return false;
        f.ray_ranges.push_back({f.ray_vertex_count, uint32_t(n), cutout, ray_glass_, material});
    }
    f.ray_vertex_count += uint32_t(n);
    return true;
}

#ifdef BLACK_ENABLE_DXR
bool D3D12Backend::RayEffects(const State& s, Target& rt, Target& ds, const float* projection) {
    Frame& f = CurrentFrame();
    if (!(m_RayPass && m_RayPass->available()) || !RayTracingRequested() || f.ray_generation != presents_ ||
        !f.ray_vertex_count || f.ray_consumed) return false;
    f.ray_consumed = true;
    cl_->SOSetTargets(0, 0, nullptr);
    cl_->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
    Transition(f.ray_vertices.Get(), f.ray_vertices_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Transition(f.ray_count.Get(), f.ray_count_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Transition(ds.res.Get(), ds.state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Transition(rt.res.Get(), rt.state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    DXRFrame input;
    input.Slot = uint32_t(frame_ % kFrames);
    input.FrameNumber = presents_;
    input.ClipVertices = f.ray_vertices.Get();
    input.CaptureCount = f.ray_count.Get();
    input.VertexCount = f.ray_vertex_count;
    input.CaptureStride = f.ray_capture_stride;
    std::copy_n(projection + 12, 3, input.FogColor);
    input.GeometryRanges = f.ray_ranges;
    for (const auto& raw : f.ray_lights) {
        float v[7][4] = {};
        LightToView(raw, projection + 20, v);
        DXRLocalLight light;
        light.Type = raw[0];
        std::copy_n(v[0], 3, light.Color);
        std::copy_n(v[3], 3, light.Position);
        std::copy_n(v[4], 3, light.Direction);
        std::copy_n(v[5], 3, light.Attenuation);
        light.Range = v[3][3];
        light.Falloff = v[4][3];
        light.CosInner = v[6][0]; light.CosOuter = v[6][1];
        bool finite = true;
        for (const auto& row : v) for (float value : row) finite &= std::isfinite(value);
        if (!finite || light.Range <= 0 || light.Falloff < 0 ||
            light.Attenuation[0] < 0 || light.Attenuation[1] < 0 || light.Attenuation[2] < 0 ||
            light.Attenuation[0] + light.Attenuation[1] + light.Attenuation[2] <= 0) continue;
        float length = std::sqrt(light.Direction[0]*light.Direction[0] +
            light.Direction[1]*light.Direction[1] + light.Direction[2]*light.Direction[2]);
        if (light.Type == 2) {
            if (!std::isfinite(length) || length < 1e-6f || light.CosInner < light.CosOuter) continue;
            for (float& value : light.Direction) value /= length;
        }
        for (float& value : light.Color) value = std::max(0.f, value);
        if (light.Color[0] + light.Color[1] + light.Color[2] <= 0) continue;
        input.LocalLights.push_back(light);
    }
    if (cap_) fprintf(cap_, "RT native local lights: %zu collected, %zu valid\n",
        f.ray_lights.size(), input.LocalLights.size());
    input.AlphaCount = uint32_t(f.ray_alpha_resources.size());
    for (uint32_t i = 0; i < input.AlphaCount; ++i) {
        input.AlphaTextures[i] = {f.ray_alpha_resources[i].Get(), f.ray_alpha_views[i]};
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        bool first = input.AlphaTextures[i].Resource != nullptr;
        for (uint32_t j = 0; j < i; ++j) first &= input.AlphaTextures[j].Resource != input.AlphaTextures[i].Resource;
        if (first) Transition(input.AlphaTextures[i].Resource, state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    input.Depth = ds.res.Get();
    input.DepthFormat = SceneDepthSrvFormat();
    input.Color = rt.res.Get();
    input.ColorFormat = rt.fmt;
    input.Width = rt.w;
    input.Height = rt.h;
    input.Samples = Ms(rt);
    std::copy_n(projection, 6, input.Projection);
    D3D12_RECT rect = ViewRect(s.viewport, rt);
    input.Viewport[0] = float(rect.left);
    input.Viewport[1] = float(rect.top);
    input.Viewport[2] = float(rect.right - rect.left);
    input.Viewport[3] = float(rect.bottom - rect.top);
#ifdef BLACK_ENABLE_FSR
    auto jitter = FSRSceneJitter(s, &rt);
    input.Jitter[0] = jitter[0]; input.Jitter[1] = jitter[1];
#endif
    input.MinDepth = s.viewport.min_z;
    input.MaxDepth = s.viewport.max_z;
    const auto& o = game::Opt();
    static const bool profile_rays = std::getenv("BLACK_DXR_PROFILE") != nullptr;
    input.CaptureTiming = cap_ != nullptr;
    if (profile_rays || input.CaptureTiming) queue_->GetTimestampFrequency(&input.TimestampFrequency);
    if (cap_) fprintf(cap_, "RT timing frame=%llu (GPU results follow in logs/black.log)\n",
        (unsigned long long)input.FrameNumber);
    if (presents_ % 120 == 0) {
        size_t materials = std::count_if(f.ray_alpha_resources.begin(), f.ray_alpha_resources.end(),
            [](const auto& resource) { return resource.Get() != nullptr; });
        LOGR("DXR materials: %zu textures, capture stride %u", materials, input.CaptureStride);
    }
    input.Settings.AmbientOcclusion = o.raytraced_ao;
    input.Settings.Reflections = o.raytraced_reflections;
    input.Settings.Shadows = o.raytraced_shadows;
    input.Settings.Volumetrics = o.raytraced_volumetrics;
    input.Settings.VolumeIntensity = o.raytracing_volume_intensity;
    input.Settings.VolumeDensity = o.raytracing_volume_density;
    input.Settings.VolumeDistance = o.raytracing_volume_distance;
    input.Settings.GlobalIllumination = o.raytraced_gi;
    input.Settings.GISamples = o.raytracing_quality == 0 ? 1 : (o.raytracing_quality == 1 ? 2 : 4);
    input.Settings.DebugView = o.raytracing_debug;
    input.Settings.ShadowSamples = o.raytracing_quality == 0 ? 4 : (o.raytracing_quality == 1 ? 8 : 16);
    input.Settings.VolumeSteps = o.raytracing_quality == 0 ? 12 : (o.raytracing_quality == 1 ? 24 : 32);
    input.Settings.SunAngularRadius = o.raytracing_sun_angular_radius * 0.01745329252f;
    const float warm[3] = {1.0f, 0.85f, 0.60f};
    for (int i = 0; i < 3; ++i) input.Settings.SunColor[i] = o.raytracing_sun_color ? warm[i] : 1.0f;
    input.Settings.Downsample = o.raytracing_quality == 2 ? 1 : 2;
    // Keep Quality surface detail while tracing smooth fog on a half-resolution grid.
    input.Settings.VolumeDownsample = o.raytracing_quality == 2 ? 2 : 0;
    input.Settings.Samples = o.raytracing_quality == 0 ? 4 : (o.raytracing_quality == 1 ? 6 : 8);
    // Only the camera-begin-update view is valid here: later draws can replace
    // SetTransform(view) with weapon/HUD transforms. d3d8.cpp caches that camera.
    if (projection[19] != 0) std::copy_n(projection + 16, 3, input.Settings.LightDirection);
    else {
        input.Settings.Shadows = false;
        input.Settings.Volumetrics = false;
    }
    int mission = int(projection[36]);
    ray_mission_ = mission;
    auto [map, inserted] = map_lights_.try_emplace(mission);
    if (inserted && mission >= 0 && mission <= 8 && mission != 2) {
        for (int unit = 1; unit <= 99; ++unit) {
            char name[80];
            std::snprintf(name, sizeof(name), "D:\\levels\\level_%02d\\Unit_%02d.bin", mission, unit);
            std::vector<uint8_t> bytes;
            if (!kernel::ReadGameFile(name, bytes)) break;
            for (auto& [hash, name] : d3d::ReadMapTextureNames(bytes)) {
                auto [entry, added] = map_texture_names_.try_emplace(hash, name);
                if (!added && entry->second != name) entry->second = "(multiple asset names)";
            }
            auto additives = d3d::ReadMapAdditives(bytes);
            auto& records = map_additives_[mission];
            records.insert(records.end(), additives.begin(), additives.end());
            auto lights = d3d::ReadMapCelestials(bytes);
            for (const auto& light : lights)
                LOGR("RT map light: mission %d unit %d position %.3f %.3f %.3f", mission, unit,
                    light.position[0], light.position[1], light.position[2]);
            map->second.insert(map->second.end(), lights.begin(), lights.end());
        }
        LOGR("RT map lights: mission %d, %zu celestial placements%s", mission, map->second.size(),
            map->second.empty() ? "; using manual light" : "");
    }
    bool moon = false;
    if (projection[19] != 0)
        d3d::MapLightDirection(map->second, projection + 20, input.Settings.LightDirection, &moon);
    if (moon) {
        // Artistic moonlight exposure, not radiance recovered from the map.
        // Preserve the user's intensity control as a multiplier for night scenes.
        input.Settings.VolumeIntensity *= 0.3f;
        const float cold[3] = {0.55f, 0.70f, 1.0f};
        if (o.raytracing_sun_color)
            std::copy_n(cold, 3, input.Settings.SunColor);
    }
#ifdef BLACK_ENABLE_FSR
    if(fsr_test_enabled_ && input.Settings.Reflections && input.Settings.DebugView==0 &&
       std::any_of(f.ray_ranges.begin(),f.ray_ranges.end(),[](const auto& range){return range.Glass;}) &&
       f.fsr_alpha_end==presents_ && f.fsr_alpha_rt==rt.data && f.fsr_reactive &&
       f.fsr_reactive->GetDesc().Width==rt.w && f.fsr_reactive->GetDesc().Height==rt.h) {
        if(!f.fsr_ray_reactive || f.fsr_ray_reactive->GetDesc().Width!=rt.w || f.fsr_ray_reactive->GetDesc().Height!=rt.h) {
            ComPtr<ID3D12Resource> mask;
            auto desc=Texture2DDesc(DXGI_FORMAT_R8_UNORM,rt.w,rt.h);
            desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
            if(SUCCEEDED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                       nullptr,IID_PPV_ARGS(&mask)))) {
                if(f.fsr_ray_reactive) f.garbage.push_back(std::move(f.fsr_ray_reactive));
                f.fsr_ray_reactive=std::move(mask);
                f.fsr_ray_reactive_state=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            }
        }
        if(f.fsr_ray_reactive && f.fsr_ray_reactive->GetDesc().Width==rt.w && f.fsr_ray_reactive->GetDesc().Height==rt.h) {
            Transition(f.fsr_reactive.Get(),f.fsr_reactive_state,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            Transition(f.fsr_ray_reactive.Get(),f.fsr_ray_reactive_state,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            input.Reactive=f.fsr_reactive.Get();input.ReactiveOutput=f.fsr_ray_reactive.Get();
        }
    }
#endif
    ID3D12Resource* result = m_RayPass->render(cl_.Get(), input);
#ifdef BLACK_ENABLE_FSR
    if(result && input.ReactiveOutput) {
        Transition(f.fsr_ray_reactive.Get(),f.fsr_ray_reactive_state,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        f.fsr_ray_reactive_frame=presents_;
    }
#endif
    for (uint32_t i = 0; i < input.AlphaCount; ++i) {
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        bool first = input.AlphaTextures[i].Resource != nullptr;
        for (uint32_t j = 0; j < i; ++j) first &= input.AlphaTextures[j].Resource != input.AlphaTextures[i].Resource;
        if (first) Transition(input.AlphaTextures[i].Resource, state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    Transition(f.ray_count.Get(), f.ray_count_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    cl_->CopyBufferRegion(f.ray_readback.Get(), 0, f.ray_count.Get(), 0, 8);
    f.ray_readback_pending = true;
    game::g_raytracing_available.store((m_RayPass && m_RayPass->available()));
    // The compute pass uses its own descriptors. Restore graphics heaps/root state.
    Begin();
    Transition(ds.res.Get(), ds.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    Transition(rt.res.Get(), rt.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (!result) return false;
    if (cap_ && (input.Settings.DebugView == 4 || input.Settings.DebugView == 5 ||
                 (input.Settings.DebugView >= 7 && input.Settings.DebugView <= 11))) {
        // Capture the isolated lighting before later guest effects/HUD can mix
        // other scene color back in. Gain is diagnostic only, never displayed.
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        CapImage image{.res = result, .state = &state, .fmt = DXGI_FORMAT_R16G16B16A16_FLOAT,
                       .w = rt.w, .h = rt.h};
        CapSave(image, "rt_lighting");
        image.mul = 8;
        CapSave(image, "rt_lighting_gain8");
    }
    if ((input.Settings.Volumetrics && input.Settings.DebugView == 0) || input.Settings.DebugView == 4)
        volumetric_frame_ = presents_;
    auto view = Cpu(rtv_heap_.Get(), rt.view, rtv_inc_);
    cl_->OMSetRenderTargets(1, &view, FALSE, nullptr);
    SetFullViewport(rt.w, rt.h);
    const float uv[4] = {0, 0, 1, 1};
    Blit(result, DXGI_FORMAT_R16G16B16A16_FLOAT, uv, {.rtv = rt.fmt, .samples = Ms(rt)});
    rt.drawn = true;
    if (presents_ % 120 == 0)
        LOGR("DXR: frame %llu, up to %u triangles, AO=%u reflections=%u shadows=%u GI=%u shafts=%u debug=%u, scale=1/%u rays=%u light=%.3f,%.3f,%.3f",
             (unsigned long long)presents_, f.ray_vertex_count / 3,
             unsigned(input.Settings.AmbientOcclusion), unsigned(input.Settings.Reflections), unsigned(input.Settings.Shadows),
             unsigned(input.Settings.GlobalIllumination), unsigned(input.Settings.Volumetrics), input.Settings.DebugView,
             input.Settings.Downsample, input.Settings.Samples, input.Settings.LightDirection[0],
             input.Settings.LightDirection[1], input.Settings.LightDirection[2]);
    return true;
}
#endif

#ifdef BLACK_ENABLE_DXR
void D3D12Backend::FinishRayScene(const State& next) {
    if (!ray_pending_ || !ray_late_ready_ || next.rt.data == ray_scene_state_.rt.data) return;
    ray_pending_ = false;
    if (cap_) fprintf(cap_, "%04u RT main scene before target transition\n", cap_i_++);
    Occlusion(ray_scene_state_, ray_scene_projection_.data());
}
#endif

void D3D12Backend::Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) {
    if (pause_active_) {
        if (pause_flash_) DrawInternal(s, prim, start, count, indices);
        return;
    }
#ifdef BLACK_ENABLE_FSR
    if (!fsr_hud_open_ && fsr_present_frame_ == presents_) fsr_present_frame_ = UINT64_MAX;
#endif
    DrawInternal(s, prim, start, count, indices);
#ifdef BLACK_ENABLE_FSR
    if (fsr_hud_open_ && fsr_present_frame_ == presents_ && s.rt.data == fsr_present_rt_) {
        fsr_drawing_hud_ = true;
        DrawInternal(s, prim, start, count, indices);
        fsr_drawing_hud_ = false;
        bound_rt_ = bound_ds_ = nullptr;
    }
#endif
}

// Native grass follows the alpha-list checkpoint. Collect it until list 6 or
// a render-target transition, then shade before the reduced-resolution effects.
void D3D12Backend::FinishShaderScene(const State& next, bool force) {
    if(!shader_scene_pending_) return;
    if(!force && next.rt.data==shader_scene_state_.rt.data && next.zs.data==shader_scene_state_.zs.data) return;
    shader_scene_pending_=false;
    Occlusion(shader_scene_state_,shader_scene_projection_.data());
}

// Track the grouped source, not whichever flame sprite is brightest this frame.
void D3D12Backend::FilterParticleLights() {
    if(particle_filter_frame_==presents_)return;
    particle_filter_frame_=presents_;
    auto now=std::chrono::steady_clock::now();
    float dt=particle_filter_time_.time_since_epoch().count() ?
        std::chrono::duration<float>(now-particle_filter_time_).count() : 1.f/60;
    particle_filter_time_=now;
    dt=std::clamp(dt,.001f,.1f);
    for(auto& track:stable_particle_lights_)track.matched=false;
    if(particle_lights_frame_!=UINT64_MAX && presents_<=particle_lights_frame_+1) {
        for(const auto& source:particle_lights_) {
            StableParticleLight* nearest=nullptr;float best=6.25f;
            for(auto& track:stable_particle_lights_) {
                if(track.matched)continue;
                float distance=0;
                for(unsigned axis=0;axis<3;++axis) {
                    float delta=track.light.position[axis]-source.position[axis];distance+=delta*delta;
                }
                float radius=std::clamp(std::min(track.light.radius,source.radius)*.3f,.35f,2.5f);
                if(distance<best && distance<radius*radius){best=distance;nearest=&track;}
            }
            if(!nearest) {
                if(stable_particle_lights_.size()<128)stable_particle_lights_.push_back({source,1,0,true});
                continue;
            }
            nearest->matched=true;nearest->missing=0;++nearest->observations;
            // A single-frame muzzle flash is immediate. Repeated sources settle
            // over roughly 120 ms, retaining broad flame flicker without strobing.
            float blend=nearest->observations<3 ? 1.f : 1-std::exp(-dt/.12f);
            auto& light=nearest->light;
            for(unsigned axis=0;axis<3;++axis) {
                light.position[axis]+=blend*(source.position[axis]-light.position[axis]);
                light.color[axis]+=blend*(source.color[axis]-light.color[axis]);
            }
            light.radius+=blend*(source.radius-light.radius);
            light.strength+=blend*(source.strength-light.strength);
        }
    }
    for(auto& track:stable_particle_lights_)if(!track.matched) {
        track.missing+=dt;
        track.light.strength*=std::exp(-dt/.06f);
    }
    std::erase_if(stable_particle_lights_,[](const auto& track) {
        return (!track.matched && track.observations<3) || track.missing>.15f || track.light.strength<.015f;
    });
}

void D3D12Backend::CollectParticleLights(const State& s,const Assembled& a,uint32_t primitive,uint64_t key) {
    if(!game::Opt().EnhancedShaders()||!game::Opt().shader_local_lights||primitive!=8||key!=0xB04C6549626342C1ull||
       !s.rs[kRsZEnable]||SimpleState(s,kMZWriteEnable)||!SimpleState(s,kMBlendEnable)||
       SimpleState(s,kMSrcBlend)!=0x302||SimpleState(s,kMDestBlend)!=1||
       !OcclusionFits(bound_rt_,bound_ds_)||particle_projection_frame_!=presents_)return;
    TextureDesc texture;
    if(!s.textures[0]||!Describe(s.textures[0],texture)||texture.linear||texture.cube||texture.width>256||texture.height>256||
       (texture.format!=0x0c&&texture.format!=0x0e&&texture.format!=0x0f))return;
    auto it=textures_.find(texture.data);if(it==textures_.end())return;
    uint64_t signature=it->second.sig^(uint64_t(texture.format)<<48)^(uint64_t(texture.width)<<32)^texture.height;
    auto radiance=particle_radiance_.find(signature);
    if(radiance==particle_radiance_.end()) {
        std::vector<uint8_t> blocks;uint32_t pitch;
        DecodeLevel(texture,0,0,static_cast<const uint8_t*>(kernel::HostPtr(texture.data)),nullptr,blocks,pitch);
        if(particle_radiance_.size()>256)particle_radiance_.clear();
        radiance=particle_radiance_.emplace(signature,d3d::ParticleRadiance(blocks,texture.width,texture.height,texture.format)).first;
    }
    if(radiance->second[3]<=0)return;
    if(particle_lights_frame_!=presents_){particle_lights_.clear();particle_lights_frame_=presents_;}
    const uint32_t count=a.index_count?a.index_count:a.draw_count;
    // Assembler turns Xbox quads into two indexed triangles (six indices).
    const uint32_t step=a.index_count?6:4;
    for(uint32_t quad=0;quad+step<=count;quad+=step) {
        float center[3]={},color[4]={};float lo[3]={INFINITY,INFINITY,INFINITY},hi[3]={-INFINITY,-INFINITY,-INFINITY};bool valid=true;
        for(uint32_t corner=0;corner<step;++corner) {
            float vertex[4],tint[4];
            if(!d3d::LightVertex(a,quad+corner,0,vertex)||!d3d::LightVertex(a,quad+corner,3,tint)){valid=false;break;}
            float projected[3];for(int axis=0;axis<3;++axis)projected[axis]=vertex[axis]*s.vsc[98][axis]+s.vsc[97][axis];
            float raw=projected[2]/16777215.f;
            float z=particle_projection_[0]/(raw-particle_projection_[1]);
            if(!std::isfinite(z)||z<=.02f||z>150){valid=false;break;}
            float view[3]={((projected[0]-s.viewport.x)/s.viewport.w*2-1-reflection_projection_[2])*reflection_projection_[0]*z,
                (1-(projected[1]-s.viewport.y)/s.viewport.h*2-reflection_projection_[3])*reflection_projection_[1]*z,z};
            for(int axis=0;axis<3;++axis) {
                float world=0;for(int j=0;j<3;++j)world+=reflection_view_[axis*4+j]*(view[j]-reflection_view_[12+j]);
                center[axis]+=world/step;lo[axis]=std::min(lo[axis],world);hi[axis]=std::max(hi[axis],world);
            }
            for(int channel=0;channel<4;++channel)color[channel]+=std::clamp(tint[channel],0.f,1.f)/step;
        }
        if(!valid)continue;
        float size2=0;for(int axis=0;axis<3;++axis)size2+=(hi[axis]-lo[axis])*(hi[axis]-lo[axis]);
        float size=std::sqrt(size2);if(size<.015f||size>20)continue;
        ParticleLight emitter;
        std::copy_n(center,3,emitter.position.data());
        for(int channel=0;channel<3;++channel)emitter.color[channel]=color[channel]*radiance->second[channel];
        emitter.radius=std::clamp(std::sqrt(size)*5.f,1.f,18.f);
        emitter.strength=std::clamp(radiance->second[3]*color[3]*std::sqrt(size)*12.f,0.f,4.f);
        if(emitter.strength<.015f)continue;
        emitter.weight=emitter.strength;
        bool merged=false;
        for(auto& previous:particle_lights_) {
            float distance=0;for(int axis=0;axis<3;++axis)distance+=(previous.position[axis]-center[axis])*(previous.position[axis]-center[axis]);
            float merge_radius=std::clamp(std::min(previous.radius,emitter.radius)*.3f,.35f,2.5f);
            if(distance>merge_radius*merge_radius)continue;
            float weight=previous.weight+emitter.weight;
            float blend=emitter.weight/std::max(weight,.0001f);
            for(unsigned axis=0;axis<3;++axis) {
                previous.position[axis]+=blend*(emitter.position[axis]-previous.position[axis]);
                previous.color[axis]+=blend*(emitter.color[axis]-previous.color[axis]);
            }
            previous.radius+=blend*(emitter.radius-previous.radius);
            previous.strength+=blend*(emitter.strength-previous.strength);
            previous.weight=weight;
            merged=true;break;
        }
        if(!merged&&particle_lights_.size()<128)particle_lights_.push_back(emitter);
    }
    if(cap_)fprintf(cap_,"Particle illumination: %zu clustered emitters, texture energy %.4f\n",particle_lights_.size(),radiance->second[3]);
}

void D3D12Backend::CollectBulb(const State& s,const Assembled& a,uint64_t key) {
    if(!game::Opt().EnhancedShaders()||!game::Opt().shader_local_lights||
       !OcclusionFits(bound_rt_,bound_ds_)||NearDepth(s)) return;
    if(bulb_frame_!=presents_){raster_native_lights_.clear();bulb_frame_=presents_;}
    for(unsigned slot=0;slot<s.lights.size();++slot) {
        if(!(s.light_enable&(1u<<slot))||(s.lights[slot][0]!=1&&s.lights[slot][0]!=2)||raster_native_lights_.size()>=128)continue;
        if(std::find(raster_native_lights_.begin(),raster_native_lights_.end(),s.lights[slot])==raster_native_lights_.end())
            raster_native_lights_.push_back(s.lights[slot]);
    }
    if(key!=0xF3B3FC26771C0F72ull||!(a.regs&1))return;
    TextureDesc texture;
    if(!s.textures[0]||!Describe(s.textures[0],texture)||texture.linear||texture.cube) return;
    auto name=map_texture_names_.find(HDTextureHash(static_cast<const uint8_t*>(kernel::HostPtr(texture.data)),LevelSize(texture,0)));
    if(name==map_texture_names_.end()||name->second!="Bulb") return;
    uint32_t count=a.index_count?a.index_count:a.draw_count;
    if(!count||count>256) return;
    float lo[3]={INFINITY,INFINITY,INFINITY},hi[3]={-INFINITY,-INFINITY,-INFINITY};
    for(uint32_t i=0;i<count;++i) {
        uint32_t index=i;
        if(a.index_count) {
            if(!a.index_src)return;
            if(a.index16){uint16_t value;std::memcpy(&value,static_cast<const uint8_t*>(a.index_src)+i*2,2);index=value;}
            else std::memcpy(&index,static_cast<const uint8_t*>(a.index_src)+i*4,4);
            int64_t adjusted=int64_t(index)+a.base_vertex;if(adjusted<0||adjusted>=a.vertex_count)return;index=uint32_t(adjusted);
        }
        float vertex[3];
        if(!a.vertices.empty()) {
            size_t at=size_t(index)*std::popcount(a.regs)*4;if(at+3>a.vertices.size())return;
            std::copy_n(a.vertices.data()+at,3,vertex);
        } else {
            auto& e=a.elements[0];auto& b=a.buffers[e.buffer];
            if(e.format!=DXGI_FORMAT_R32G32B32_FLOAT&&e.format!=DXGI_FORMAT_R32G32B32A32_FLOAT)return;
            size_t at=size_t(index)*b.stride+e.offset;if(!b.src||at+12>b.bytes)return;
            std::memcpy(vertex,b.src+at,12);
        }
        for(int axis=0;axis<3;++axis){if(!std::isfinite(vertex[axis]))return;lo[axis]=std::min(lo[axis],vertex[axis]);hi[axis]=std::max(hi[axis],vertex[axis]);}
    }
    float center[4]={0,0,0,1};
    for(int axis=0;axis<3;++axis){if(hi[axis]-lo[axis]>2)return;center[axis]=(hi[axis]+lo[axis])*.5f;}
    for(size_t lamp=0;lamp<bulb_positions_.size();++lamp) {
        float distance=0;for(int axis=0;axis<3;++axis)distance+=(center[axis]-bulb_positions_[lamp][axis])*(center[axis]-bulb_positions_[lamp][axis]);
        if(distance<.01f){bulb_seen_[lamp]=presents_;return;}
    }
    if(bulb_positions_.size()<128){bulb_positions_.push_back({center[0],center[1],center[2],1});bulb_seen_.push_back(presents_);}
    else {auto oldest=std::min_element(bulb_seen_.begin(),bulb_seen_.end());size_t lamp=oldest-bulb_seen_.begin();
        bulb_positions_[lamp]={center[0],center[1],center[2],1};*oldest=presents_;}
    if(cap_)fprintf(cap_,"Bulb geometry center: %.5f %.5f %.5f\n",center[0],center[1],center[2]);
}

void D3D12Backend::DrawInternal(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) {
    FinishShaderScene(s);
    PerfScope perf_draw{g_perf.draw};
    g_perf.draws++;
    if (cap_) CapStep(s.rt);
#ifdef BLACK_ENABLE_DXR
    FinishRayScene(s);
#endif
    if (DepthCopy(s)) return;
    DrawEnd draw_end{ext_};
    if (ext_) ext_->BeginDraw(s);
    Assembled& a = asm_;
    if (!AssembleDraw(s, prim, start, count, indices, a)) return;
    if (!BindTargets(s)) return;
    if (ext_ && ext_->Bound(*this, s, bound_rt_, bound_ds_, a.pretransformed) && !BindTargets(s)) return;

    // vertex shader
    DrawShaders sh = ClassifyShaders(s, a);
    if (sh.prog) EnsureProgramHash(s);
    sh.vkey = VertexKey(s, a, sh);
    EnsureVertexShader(s, a, sh);
    CollectBulb(s,a,sh.vkey);

    // stage textures, then the pixel shader made for them
    DrawTextures stages;
    if (!BindStageTexturesAndTargets(s, stages)) return;
    CollectParticleLights(s,a,prim,sh.vkey);
    PixelKey pk = MakePixelKey(s, stages.info);
    sh.near_depth = NearDepth(s);
    sh.pkey = Hash(&pk, sizeof(pk)) ^ (sh.near_depth ? kNearDepthSalt : 0);
    if (pause_flash_ && s.textures[0]) {
        uint32_t data = kernel::R32(s.textures[0] + 4);
        sh.menu_glyph = data && (data == menu_font_textures_[0] || data == menu_font_textures_[1]);
    }
    if (sh.menu_glyph) sh.pkey ^= 0xB579C8B85A60C214ull;
    if (!game::Opt().nativeShaders() && sh.pkey == 0x92B2279A97F70C7Dull && !sh.near_depth &&
        s.rs[kRsZEnable] && !SimpleState(s,kMZWriteEnable) &&
        SimpleState(s,kMBlendEnable) && SimpleState(s,kMSrcBlend)==0x302 &&
        SimpleState(s,kMDestBlend)==0x303 &&
        (game::Opt().particle_fade || game::Opt().particle_opacity!=100) &&
        PrepareParticleDepth(s,stages)) {
        sh.soft_particle=true;
        sh.pkey ^= 0xBE7098C401A2F615ull;
        if(cap_) fprintf(cap_, "Soft particles: matching depth snapshot, fade=%u cm opacity=%u%%\n",
            game::Opt().particle_fade,game::Opt().particle_opacity);
    }
    if(game::Opt().EnhancedShaders() && game::Opt().shader_reflections &&
        (sh.pkey==0xDF9D1BE3F48F0523ull || sh.pkey==0x3FDC6D5C848E72D0ull) && !sh.near_depth &&
        s.rs[kRsZEnable] && !SimpleState(s,kMZWriteEnable) &&
        SimpleState(s,kMBlendEnable) && SimpleState(s,kMSrcBlend)==0x302 &&
        SimpleState(s,kMDestBlend)==0x303 && PrepareWindowReflection(s,stages)) {
        sh.window_ssr=true;sh.pkey^=0xCF6D9728B031A455ull;
        if(cap_) fprintf(cap_,"Window SSR: pane derivatives and scene color/depth snapshot\n");
    }
    if(game::Opt().EnhancedShaders() && (game::Opt().water_waves || game::Opt().water_reflections) &&
        sh.pkey==0x59717C0F1858DBA6ull && sh.vkey==0x2A9A80B7D87CF1BAull &&
        !sh.near_depth && s.rs[kRsZEnable] && SimpleState(s,kMZWriteEnable) &&
        SimpleState(s,kMSrcBlend)==1 && SimpleState(s,kMDestBlend)==0 &&
        PrepareWindowReflection(s,stages,true)) {
        if(water_surface_frame_!=presents_) {water_surface_meshes_.clear();water_surface_frame_=presents_;}
        if (auto mesh=WaterMeshKey(a,s.rt.data)) water_surface_meshes_.insert(mesh);
        sh.water_surface=true;sh.pkey^=0xD2F391843A760CB1ull;
        if(cap_) fprintf(cap_,"Water surface: world-space wave normals and Fresnel SSR\n");
    }
    // The captured water path repeats these strips with a paletted wave-alpha
    // modulation pass. Procedural water already supplies its shading and fog.
    if(game::Opt().EnhancedShaders() && water_surface_frame_==presents_ &&
        sh.pkey==0x480F8358D2F21D45ull &&
        SimpleState(s,kMBlendEnable) && SimpleState(s,kMSrcBlend)==0x303 &&
        SimpleState(s,kMDestBlend)==0x302 && SimpleState(s,kMZWriteEnable) &&
        OcclusionFits(bound_rt_,bound_ds_)) {
        TextureDesc modulation;
        if(s.textures[0] && Describe(s.textures[0],modulation) && modulation.format==0x0b &&
           modulation.width==64 && modulation.height==64 &&
           water_surface_meshes_.contains(WaterMeshKey(a,s.rt.data))) {
            if(cap_) fprintf(cap_,"Water surface: replaced native wave-alpha modulation\n");
            return;
        }
    }
    EnsurePixelShader(pk, sh);
    if (!sh.vs_code || !sh.ps_code) return;

    // pipeline
    PsoKey k;
    BuildPipelineKey(s, a, sh.vh, sh.ph, k);
    reflective_metal_ = sh.pkey == 0xBC3D1429AB63D226ull && k.zen && k.zwrite &&
        (!k.blend || (k.src == 1 && k.dst == 0) || (k.src == 0x302 && k.dst == 0x303));
#ifdef BLACK_ENABLE_DXR
    // This pass also contains moon halos and horizon glows. Only replace draws
    // whose map signature belongs to local geometry; preserve distant or unknown
    // records. Keep the original pass when RT scattering did not render.
    if (volumetric_frame_ == presents_ && draw_list_ == 3 && k.blend && k.src == 0x302 && k.dst == 1 &&
        k.zen && !k.zwrite && !s.textures[0] && s.textures[1] && bound_rt_ &&
        bound_rt_->gw * 4 == guest_w_ && bound_rt_->gh * 4 == guest_h_) {
        TextureDesc fog;
        auto materials = map_additives_.find(ray_mission_);
        if (Describe(s.textures[1], fog) && fog.format == 0x0b && fog.width == 128 && fog.height == 128 &&
            materials != map_additives_.end() &&
            d3d::ReplaceLocalAdditive(materials->second, count, &s.vsc[21][0], &s.vsc[22][0], s.vsc[23][0])) {
            if (cap_) fprintf(cap_, "%04u RT volumetric replaced authored shaft draw, list %u, vertices %u\n", cap_i_++, draw_list_, count);
            static bool reported = false;
            if (!reported) { LOGR("RT volumetric: replacing local additive meshes; distant and unknown draws retained"); reported = true; }
            return;
        }
    }
#endif
    k.capture_rays = PrepareRayCapture(s, a, k, stages, sh.pkey) ? (CurrentFrame().ray_capture_stride == 64 ? 2 : 1) : 0;
#ifdef BLACK_ENABLE_DXR
    if (k.capture_rays && ray_glass_) {
        // Compute composites the captured glass once, after tracing the scene.
        k.wmask = 0;
        if (cap_) fprintf(cap_, "RT glass receiver: %u vertices\n", count);
    }
#endif
    ID3D12PipelineState* pso = EnsurePipeline(k, sh.vs_code, sh.ps_code);
    if (!pso) return;
    cl_->SetPipelineState(pso);

    // constants
    GuestExtent size;
    SurfaceSize(bound_rt_ ? s.rt : s.zs, size.w, size.h);
    DrawConstants c{};
    UploadConstants(s, sh, k, stages, size, c);

    if (cap_) {
        CaptureDraw(s, prim, count, k, c, stages);
        EndDrawCapture(s, a, count, c);
        CaptureShaders(s, a, sh, pk);
    }

    // texture views and samplers, viewport and scissor, blend factor and stencil reference
    SetTextureViewsAndSamplers(s, a, stages);
    SetViewportScissor(s, size.w);
    SetBlendFactorStencilRef(s, k);

    // geometry
    if (k.capture_rays) {
        Frame& f = CurrentFrame();
        D3D12_STREAM_OUTPUT_BUFFER_VIEW output{f.ray_vertices->GetGPUVirtualAddress(),
            f.ray_buffer_bytes, f.ray_count->GetGPUVirtualAddress()};
        cl_->SOSetTargets(0, 1, &output);
    }
    DrawGeometry(a);
    if (k.capture_rays) cl_->SOSetTargets(0, 0, nullptr);
}

// a guest rect scaled to the target and clamped to it
D3D12_RECT ScaledRect(const Target& t, int x0, int y0, int x1, int y1) {
    float sc = float(t.w) / t.gw;
    return {std::clamp<LONG>(LONG(x0 * sc), 0, t.w), std::clamp<LONG>(LONG(y0 * sc), 0, t.h),
            std::clamp<LONG>(LONG(x1 * sc), 0, t.w), std::clamp<LONG>(LONG(y1 * sc), 0, t.h)};
}

void D3D12Backend::ReleasePausedScene() {
    if (pause_background_) CurrentFrame().garbage.push_back(pause_background_);
    if (pause_output_.res) CurrentFrame().garbage.push_back(pause_output_.res);
    pause_background_.Reset();
    if (pause_view_) free_rtv_.push_back(pause_output_.view);
    pause_output_ = {};
    pause_view_ = pause_active_ = pause_flash_ = false;
    pause_canvas_frame_ = UINT64_MAX;
    bound_rt_ = bound_ds_ = nullptr;
#ifdef BLACK_ENABLE_FSR
    fsr_history_valid_ = false;
    fsr_camera_ = {};
#endif
}

void D3D12Backend::PauseOverlay(const State& s, bool enabled) {
    pause_flash_ = enabled;
    if (!enabled || !pause_requested_) return;
    if (!pause_active_) {
        Target* scene = FindTarget(s.rt, false);
#ifdef BLACK_ENABLE_FSR
        if (fsr_present_frame_ == presents_ && s.rt.data == fsr_present_rt_) scene = &fsr_present_target_;
#endif
        if (!scene || !scene->res || free_rtv_.empty()) return;
        D3D12_RESOURCE_STATES* state;
        auto* source = Flat(*scene, state);
        if (!source) return;
        auto desc = source->GetDesc();
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        ComPtr<ID3D12Resource> background, output;
        if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&background))) ||
            FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&output)))) return;
        Transition(source, *state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cl_->CopyResource(background.Get(), source);
        pause_background_ = background;
        pause_background_state_ = D3D12_RESOURCE_STATE_COPY_DEST;
        pause_output_ = {};
        pause_output_.res = output; pause_output_.state = D3D12_RESOURCE_STATE_COPY_DEST;
        pause_output_.fmt = scene->fmt; pause_output_.w = scene->w; pause_output_.h = scene->h;
        pause_output_.gw = scene->gw; pause_output_.gh = scene->gh; pause_output_.range = scene->range;
        pause_output_.view = free_rtv_.back(); free_rtv_.pop_back(); pause_view_ = true;
        dev_->CreateRenderTargetView(output.Get(), nullptr, Cpu(rtv_heap_.Get(), pause_output_.view, rtv_inc_));
        pause_active_ = true;
#ifdef BLACK_ENABLE_DXR
        ray_pending_ = false;
#endif
    }
    // Refresh only the menu canvas; the captured scene is immutable until resume.
    if (pause_canvas_frame_ == presents_) return;
    pause_canvas_frame_ = presents_;
    Transition(pause_background_.Get(), pause_background_state_, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(pause_output_.res.Get(), pause_output_.state, D3D12_RESOURCE_STATE_COPY_DEST);
    cl_->CopyResource(pause_output_.res.Get(), pause_background_.Get());
    bound_rt_ = bound_ds_ = nullptr;
}

// rs: the rects buffer, reused across targets
void D3D12Backend::ClearTarget(Target& t, const State& s, const ClearArgs& c, std::vector<D3D12_RECT>& rs) {
    rs.clear();
    if (c.count && c.rects) {
        for (uint32_t i = 0; i < c.count; i++) {
            int32_t r[4];
            std::memcpy(r, c.rects + size_t(i) * sizeof(r), sizeof(r));
            rs.push_back(ScaledRect(t, r[0], r[1], r[2], r[3]));
        }
    } else {
        const auto& v = s.viewport;
        rs.push_back(ScaledRect(t, int(v.x), int(v.y), int(v.x + v.w), int(v.y + v.h)));
    }
    if (t.depth) {
        Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        D3D12_CLEAR_FLAGS cf = D3D12_CLEAR_FLAGS(((c.flags & kClearZ) ? D3D12_CLEAR_FLAG_DEPTH : 0) |
                                                 ((c.flags & kClearStencil) ? D3D12_CLEAR_FLAG_STENCIL : 0));
        cl_->ClearDepthStencilView(Cpu(dsv_heap_.Get(), t.view, dsv_inc_), cf, std::clamp(c.z, 0.0f, 1.0f),
                                   UINT8(c.stencil), UINT(rs.size()), rs.data());
    } else {
        // pixels the CPU wrote before this clear go in first, a later upload would paint over the clear
        if (LatchCpuWrite(t)) UploadTarget(t, s.rt);
        Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        float col[4];
        Color(c.color, col);
        for (int i = 0; t.range != 1 && i < 3; i++) col[i] /= t.range;
        cl_->ClearRenderTargetView(Cpu(rtv_heap_.Get(), t.view, rtv_inc_), col, UINT(rs.size()), rs.data());
    }
    t.drawn = true;
}

void D3D12Backend::Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
                         uint32_t stencil) {
    if (flags & kClearPauseScene) {
        pause_requested_ = color != 0;
        if (!pause_requested_ && pause_active_) ReleasePausedScene();
        return;
    }
    if (flags & kClearFlashOverlay) {
        if (count && rects) std::memcpy(menu_font_textures_.data(), rects, sizeof(menu_font_textures_));
        PauseOverlay(s, color != 0);
        return;
    }
    if (pause_active_) return;
    if (flags & kClearHud) {
        if (cap_) fprintf(cap_, "%04u HUD %s rt %08X ds %08X\n", cap_i_++, color ? "begin" : "end", s.rt.data, s.zs.data);
#ifdef BLACK_ENABLE_FSR
        fsr_hud_open_ = color != 0;
        if (color) fsr_after_hud_ = true;
        if (color && fsr_test_enabled_ && fsr_camera_.frame == presents_ && fsr_dispatch_frame_ != presents_ &&
            fsr_input_textures_.depth && fsr_input_textures_.motion) {
            Target* target = FindTarget(s.rt, false);
            if (target && target->w == fsr_camera_.width && target->h == fsr_camera_.height) {
                cl_->OMSetRenderTargets(0, nullptr, FALSE, nullptr);
                TestFsrScene(*target);
                fsr_dispatch_frame_ = presents_;
                Begin(); // FSR owns descriptor heaps; restore them before capture blits too.
                bound_rt_ = bound_ds_ = nullptr;
                if (cap_ && fsr_test_enabled_ && fsr_test_output_) {
                    // Keep the FSR input at its real render resolution. The
                    // generic target capture shrinks to the guest's 640x480.
                    D3D12_RESOURCE_STATES* input_state;
                    if (auto* input = Flat(*target, input_state))
                        CapSave({.res=input, .state=input_state, .fmt=target->fmt,
                                 .w=target->w, .h=target->h, .mul=target->range}, "fsr_scene_input");
                    if (fsr_input_textures_.depth) {
                        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                        CapSave({.res=fsr_input_textures_.depth, .state=&state, .fmt=DXGI_FORMAT_R32_FLOAT,
                                 .w=target->w, .h=target->h}, "fsr_depth");
                        Transition(fsr_input_textures_.depth, state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                    }
                    if (auto* motion = fsr_input_textures_.motion) {
                        // Two signed FP16 channels, packed rows, no color conversion.
                        // Preserve subpixel vectors that an 8-bit image would lose.
                        auto state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                        Transition(motion, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
                        std::vector<uint8_t> bytes;
                        if (ReadBack(motion, target->w, target->h, bytes)) {
                            FILE* file = _wfopen((cap_dir_ / "fsr_motion_rg16f.bin").c_str(), L"wb");
                            if (file) {
                                fwrite(bytes.data(), 1, bytes.size(), file);
                                fclose(file);
                            }
                        }
                        Transition(motion, state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                    }
                    fprintf(cap_, "FSR inputs %ux%u jitter %.9g %.9g sharpness %u history %u; motion RG16F pixels, previous-minus-current\n",
                        target->w, target->h, fsr_frame_jitter_[0], fsr_frame_jitter_[1], game::Opt().fsr_sharpness,
                        unsigned(fsr_history_valid_));
                    for (unsigned row = 0; row < 4; ++row)
                        fprintf(cap_, "FSR reprojection[%u] %.9g %.9g %.9g %.9g\n", row,
                            fsr_reprojection_[row*4], fsr_reprojection_[row*4+1], fsr_reprojection_[row*4+2], fsr_reprojection_[row*4+3]);
                    auto& alpha = CurrentFrame();
                    if (alpha.fsr_alpha_end == presents_ && alpha.fsr_reactive) {
                        bool rays=alpha.fsr_ray_reactive_frame==presents_ && alpha.fsr_ray_reactive;
                        CapSave({.res=rays ? alpha.fsr_ray_reactive.Get() : alpha.fsr_reactive.Get(),
                                 .state=rays ? &alpha.fsr_ray_reactive_state : &alpha.fsr_reactive_state,
                                 .fmt=DXGI_FORMAT_R8_UNORM, .w=target->w, .h=target->h}, "fsr_reactive");
                        if(rays) CapSave({.res=alpha.fsr_reactive.Get(), .state=&alpha.fsr_reactive_state,
                                 .fmt=DXGI_FORMAT_R8_UNORM, .w=target->w, .h=target->h}, "fsr_reactive_before_rt");
                    }
                    if (fsr_input_textures_.composition) {
                        D3D12_RESOURCE_STATES state=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                        CapSave({.res=fsr_input_textures_.composition, .state=&state, .fmt=DXGI_FORMAT_R8_UNORM,
                                 .w=target->w, .h=target->h}, "fsr_composition");
                        Transition(fsr_input_textures_.composition, state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                    }
                    CapSave({.res = fsr_test_output_.Get(), .state = &fsr_test_output_state_,
                             .fmt = DXGI_FORMAT_R16G16B16A16_FLOAT,
                             .w = fsr_output_width_, .h = fsr_output_height_}, "fsr_scene_output");
                }
                if (fsr_present_requested_ && fsr_test_enabled_ && fsr_test_output_) {
                    if (!fsr_present_view_ && !free_rtv_.empty()) {
                        fsr_present_target_.view = free_rtv_.back(); free_rtv_.pop_back();
                        fsr_present_view_ = true;
                    }
                    if (fsr_present_view_) {
                        auto& output = fsr_present_target_;
                        output.res = fsr_test_output_; output.state = fsr_test_output_state_;
                        output.fmt = DXGI_FORMAT_R16G16B16A16_FLOAT;
                        output.w = fsr_output_width_; output.h = fsr_output_height_;
                        output.gw = target->gw; output.gh = target->gh;
                        output.range = target->range;
                        dev_->CreateRenderTargetView(output.res.Get(), nullptr, Cpu(rtv_heap_.Get(), output.view, rtv_inc_));
                        fsr_present_frame_ = presents_; fsr_present_rt_ = s.rt.data;
                    }
                }
                if (cap_) fprintf(cap_, "%04u FSR scene before HUD\n", cap_i_++);
            }
        }
#endif
        return;
    }
    if (flags & kClearDrawList) {
        if (cap_) fprintf(cap_, "%04u draw list %u -> %u rt %08X\n", cap_i_++, draw_list_, color, s.rt.data);
#ifdef BLACK_ENABLE_FSR
        if (draw_list_ == 2 && color != 2) CaptureFsrAlpha(s, true);
        if (color == 2 && draw_list_ != 2) CaptureFsrAlpha(s, false);
#endif
#ifdef BLACK_ENABLE_DXR
        // List 6 precedes the final blended environment surfaces. Some maps
        // switch targets for an earlier effect pass before reaching this list.
        if (draw_list_ == 6 && color != 6 && ray_pending_ && s.rt.data == ray_scene_state_.rt.data)
            ray_late_ready_ = true;
#endif
        if(color==6) FinishShaderScene(s,true);
        draw_list_ = color;
        return;
    }
    if (flags & kClearFirstPerson) {
        first_person_ = color != 0;
        return;
    }
    if (flags & kClearOcclusion) {
        if (count != kOcclusionRects || !rects) return;
        float p[4 * kOcclusionRects];
        std::memcpy(p, rects, sizeof(p));
        if(game::Opt().EnhancedShaders() && p[37]==float(d3d::SceneCheckpoint::RayEffects) &&
            OcclusionFits(FindTarget(s.rt,false),FindTarget(s.zs,true))) {
            shader_scene_state_=s;
            std::copy_n(p,shader_scene_projection_.size(),shader_scene_projection_.begin());
            shader_scene_pending_=true;
            return;
        }
#ifdef BLACK_ENABLE_DXR
        if (RayMaterialCapture() && OcclusionFits(FindTarget(s.rt, false), FindTarget(s.zs, true))) {
            ray_scene_state_ = s;
            std::copy_n(p, ray_scene_projection_.size(), ray_scene_projection_.begin());
            ray_pending_ = true;
            ray_late_ready_ = false;
            return;
        }
#endif
        Occlusion(s, p);
        return;
    }
#ifdef BLACK_ENABLE_DXR
    FinishRayScene(s);
#endif
#ifdef BLACK_ENABLE_FSR
    if ((flags & kClearTarget) && s.rt.data == fsr_present_rt_ && fsr_present_frame_ == presents_)
        fsr_present_frame_ = UINT64_MAX;
#endif
    FinishShaderScene(s);
    PerfScope perf_clear{g_perf.clear};
    if (cap_) {
        CapStep(s.rt);
        fprintf(cap_, "%04u clear rt %08X ds %08X flags %X color %08X z %.3f\n", cap_i_++, s.rt.data, s.zs.data, flags,
                color, z);
    }
    Target* rt = (flags & kClearTarget) ? EnsureTarget(s.rt, false) : nullptr;
    Target* ds = (flags & (kClearZ | kClearStencil)) ? EnsureTarget(s.zs, true) : nullptr;
    uint32_t gw;
    uint32_t gh;
    SurfaceSize(rt ? s.rt : s.zs, gw, gh);
    std::vector<D3D12_RECT> rs;
    ClearArgs c{.count = count, .rects = rects, .flags = flags, .color = color, .z = z, .stencil = stencil};
    for (Target* t : {rt, ds}) {
        if (t) ClearTarget(*t, s, c, rs);
    }
}

// CopyRects' guest lists: src_rects RECTs, dst_points POINTs, all int32
constexpr uint32_t kGuestRectBytes = 16;
constexpr uint32_t kRectLeft = 0;
constexpr uint32_t kRectTop = 4;
constexpr uint32_t kRectRight = 8;
constexpr uint32_t kRectBottom = 12;
constexpr uint32_t kGuestPointBytes = 8;
constexpr uint32_t kPointX = 0;
constexpr uint32_t kPointY = 4;

struct GuestRect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

struct GuestPoint {
    int32_t x;
    int32_t y;
};

GuestRect ReadGuestRect(uint32_t rects, uint32_t i) {
    uint32_t r = rects + i * kGuestRectBytes;
    GuestRect g;
    g.left = int32_t(kernel::R32(r + kRectLeft));
    g.top = int32_t(kernel::R32(r + kRectTop));
    g.right = int32_t(kernel::R32(r + kRectRight));
    g.bottom = int32_t(kernel::R32(r + kRectBottom));
    return g;
}

GuestPoint ReadGuestPoint(uint32_t points, uint32_t i) {
    uint32_t p = points + i * kGuestPointBytes;
    GuestPoint g;
    g.x = int32_t(kernel::R32(p + kPointX));
    g.y = int32_t(kernel::R32(p + kPointY));
    return g;
}

// a drawn copy's rect in guest pixels: the source corners and where it lands
struct DrawnRect {
    float x0 = 0;
    float y0 = 0;
    float x1 = 0;
    float y1 = 0;
    float dx = 0;
    float dy = 0;
};

// without dst_points the rect lands where it is
DrawnRect ReadDrawnRect(uint32_t src_rects, uint32_t dst_points, uint32_t i) {
    GuestRect g = ReadGuestRect(src_rects, i);
    DrawnRect r;
    r.x0 = float(g.left);
    r.y0 = float(g.top);
    r.x1 = float(g.right);
    r.y1 = float(g.bottom);
    r.dx = r.x0;
    r.dy = r.y0;
    if (dst_points) {
        GuestPoint p = ReadGuestPoint(dst_points, i);
        r.dx = float(p.x);
        r.dy = float(p.y);
    }
    return r;
}

// a guest coordinate read as unsigned, times the host scale
UINT ScaleUnsigned(int32_t v, float sc) { return UINT(uint32_t(v) * sc); }

// a drawn copy's taps round down a ratio a hair over a whole number
constexpr float kTapsSlack = 1e-3f;

// one Blit per rect: for formats that differ or a multisampled target
void D3D12Backend::CopyByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state,
                              Target& dst_t, const CopyList& l) {
    Transition(src_res, src_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rh = Cpu(rtv_heap_.Get(), dst_t.view, rtv_inc_);
    cl_->OMSetRenderTargets(1, &rh, FALSE, nullptr);
    float src_scale = float(src_t.w) / src_t.gw;
    float dst_scale = float(dst_t.w) / dst_t.gw;
    bool listed = l.count && l.src_rects;
    uint32_t n = listed ? l.count : 1;
    for (uint32_t i = 0; i < n; i++) {
        float whole_w = float(std::min(src_t.gw, dst_t.gw));
        float whole_h = float(std::min(src_t.gh, dst_t.gh));
        DrawnRect r{.x0 = 0, .y0 = 0, .x1 = whole_w, .y1 = whole_h};
        if (listed) r = ReadDrawnRect(l.src_rects, l.dst_points, i);
        if (r.x1 <= r.x0 || r.y1 <= r.y0) continue;
        D3D12_VIEWPORT vp{r.dx * dst_scale, r.dy * dst_scale, (r.x1 - r.x0) * dst_scale, (r.y1 - r.y0) * dst_scale,
                          0, 1};
        LONG right = std::min(LONG(vp.TopLeftX + vp.Width), LONG(dst_t.w));
        LONG bottom = std::min(LONG(vp.TopLeftY + vp.Height), LONG(dst_t.h));
        D3D12_RECT scissor{LONG(vp.TopLeftX), LONG(vp.TopLeftY), right, bottom};
        if (scissor.right <= scissor.left || scissor.bottom <= scissor.top) continue;
        cl_->RSSetViewports(1, &vp);
        cl_->RSSetScissorRects(1, &scissor);
        float uv[4] = {r.x0 / src_t.gw, r.y0 / src_t.gh, (r.x1 - r.x0) / src_t.gw, (r.y1 - r.y0) / src_t.gh};
        uint32_t taps = uint32_t(std::ceil(std::max(src_scale / dst_scale, 1.0f) - kTapsSlack));
        float mul = 1 / dst_t.range;
        BlitOptions o{.alpha = true, .taps = taps, .mul = mul, .rtv = dst_t.fmt, .samples = Ms(dst_t)};
        Blit(src_res, src_t.fmt, uv, o);
    }
    dst_t.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}

// one CopyTextureRegion per rect, clamped to both targets
void D3D12Backend::CopyByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state,
                                Target& dst_t, const CopyList& l) {
    Transition(src_res, src_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dl{dst_t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION sl{src_res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    float dst_scale = float(dst_t.w) / dst_t.gw;
    bool listed = l.count && l.src_rects;
    uint32_t n = listed ? l.count : 1;
    for (uint32_t i = 0; i < n; i++) {
        D3D12_BOX b{0, 0, 0, std::min(src_t.w, dst_t.w), std::min(src_t.h, dst_t.h), 1};
        uint32_t dx = 0;
        uint32_t dy = 0;
        if (listed) {
            GuestRect r = ReadGuestRect(l.src_rects, i);
            b.left = ScaleUnsigned(r.left, dst_scale);
            b.top = ScaleUnsigned(r.top, dst_scale);
            b.right = std::min(ScaleUnsigned(r.right, dst_scale), src_t.w);
            b.bottom = std::min(ScaleUnsigned(r.bottom, dst_scale), src_t.h);
            dx = b.left;
            dy = b.top;
            if (l.dst_points) {
                GuestPoint p = ReadGuestPoint(l.dst_points, i);
                dx = ScaleUnsigned(p.x, dst_scale);
                dy = ScaleUnsigned(p.y, dst_scale);
            }
        }
        if (b.right <= b.left || b.bottom <= b.top || dx >= dst_t.w || dy >= dst_t.h) continue;
        b.right = std::min<UINT>(b.right, b.left + dst_t.w - dx);
        b.bottom = std::min<UINT>(b.bottom, b.top + dst_t.h - dy);
        cl_->CopyTextureRegion(&dl, dx, dy, 0, &sl, &b);
    }
    dst_t.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}

void D3D12Backend::Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects,
                        uint32_t dst_points) {
    if (pause_active_ && !pause_flash_) return;
    PerfScope perf_copy{g_perf.copy};
#ifdef BLACK_ENABLE_FSR
    if (dst.data == fsr_present_rt_ && fsr_present_frame_ == presents_)
        fsr_present_frame_ = UINT64_MAX;
#endif
    Target* src_t = FindTarget(src, false);
    if (cap_) {
        const char* from = "memory";
        if (src_t) from = src_t->drawn ? "target" : "idle target";
        fprintf(cap_, "%04u copy %08X %s to %08X\n", cap_i_++, src.data, from, dst.data);
    }
    // pixels the CPU made: the copy happens in memory, textures and targets pick it up from there
    if (!src_t || !src_t->drawn) {
        if (!CopySurfaceMemory(src, dst, count, src_rects, dst_points)) {
            LOG_FIRST(8, "d3d12: CopyRects %08X to %08X skipped", src.data, dst.data);
        } else if (Target* dst_t = FindTarget(dst, false)) {
            UploadTarget(*dst_t, dst);
        }
        return;
    }
    Resolve(*src_t);
    Target* dst_t = EnsureTarget(dst, false);
    if (!dst_t || src_t == dst_t) return;
    D3D12_RESOURCE_STATES* st;
    ID3D12Resource* from = Flat(*src_t, st);
    if (!from) return;
    CopyList l{.count = count, .src_rects = src_rects, .dst_points = dst_points};
    if (src_t->fmt != dst_t->fmt || Ms(*dst_t) > 1) {
        // formats differ, or a multisampled target takes no copy: drawn across
        CopyByDraw(*src_t, from, *st, *dst_t, l);
        return;
    }
    CopyByRegion(*src_t, from, *st, *dst_t, l);
    if (cap_) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_copy_%08X", cap_i_, dst_t->data);
        CapSave(*dst_t, name, dst_t->range);
    }
}

// the output the window's display has: a factory made before Windows HDR was switched no longer tells
void D3D12Backend::UpdateHdrDisplay() {
    HMONITOR mon = MonitorFromWindow(static_cast<HWND>(app::Window()), MONITOR_DEFAULTTONEAREST);
    if (mon == hdr_mon_ && factory_->IsCurrent()) return;
    hdr_mon_ = mon;
    ComPtr<IDXGIFactory4> fresh;
    if (!factory_->IsCurrent() && SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&fresh)))) factory_ = fresh;
    DXGI_OUTPUT_DESC1 desc{};
    bool found = FindOutput(factory_.Get(), mon, desc);
    hdr_display_ = found && desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    bool known_peak = found && desc.MaxLuminance > 0 && desc.MaxLuminance <= kMaxPeakNits;
    peak_nits_ = known_peak ? desc.MaxLuminance : kDefaultPeakNits;
    paper_nits_ = SdrWhiteNits(mon);
    game::g_hdr_display = hdr_display_;
    LOGR("Display HDR: %s, peak %.0f nits, SDR white %.0f nits", hdr_display_ ? "on" : "off", peak_nits_,
         paper_nits_);
}

void D3D12Backend::ResizeSwap() {
    HWND hwnd = static_cast<HWND>(app::Window());
    RECT rc;
    GetClientRect(hwnd, &rc);
    uint32_t w = std::max<LONG>(rc.right - rc.left, 1);
    uint32_t h = std::max<LONG>(rc.bottom - rc.top, 1);
    bool hdr = hdr_display_ && game::Opt().hdr_output;
    if (w == bb_w_ && h == bb_h_ && hdr == hdr_want_) return;
    Flush();
    for (auto& f : frames_) {
        if (f.fence) WaitFence(f.fence);
    }
    for (auto& b : bb_) b.Reset();
    hdr_want_ = hdr;
    hdr_out_ = hdr && ResizeBackBuffers(w, h, kHdr10Format, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
    if (!hdr_out_) ResizeBackBuffers(w, h, kBgra, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    if (hdr && !hdr_out_) LOGR("Display HDR: the swap chain can't show HDR10, SDR it is");
    CreateBackBufferViews();
    bb_w_ = w;
    bb_h_ = h;
}

// false when the swap chain can't present in that colour space
bool D3D12Backend::ResizeBackBuffers(uint32_t w, uint32_t h, DXGI_FORMAT fmt, DXGI_COLOR_SPACE_TYPE space) {
    UINT flags = tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    if (FAILED(swap_->ResizeBuffers(kFrames, w, h, fmt, flags))) return false;
    UINT support = 0;
    swap_->CheckColorSpaceSupport(space, &support);
    if (!(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) return false;
    return SUCCEEDED(swap_->SetColorSpace1(space));
}

void D3D12Backend::DrawFrame(Target* t, uint32_t bi) {
    D3D12_RESOURCE_STATES bs = D3D12_RESOURCE_STATE_PRESENT;
    ID3D12Resource* r = PrepareShownFrame(t);
    Transition(bb_[bi].Get(), bs, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rh = Cpu(rtv_heap_.Get(), kRtvCount + bi, rtv_inc_);
    // without its targets an HDR10 back buffer stays black: the SDR pipelines don't match its format
    if (!hdr_out_) {
        DrawSdrFrame(t, r, rh);
    } else if (EnsureOutTargets()) {
        DrawHdrFrame(t, r, rh);
    } else {
        float black[4] = {0, 0, 0, 1};
        cl_->ClearRenderTargetView(rh, black, 0, nullptr);
    }
    Transition(bb_[bi].Get(), bs, D3D12_RESOURCE_STATE_PRESENT);
}

// what the frame shows: the target made readable, SMAA's blend of it when that is on
ID3D12Resource* D3D12Backend::PrepareShownFrame(Target* t) {
    if (!t) return nullptr;
    D3D12_RESOURCE_STATES* st;
    ID3D12Resource* r = Flat(*t, st);
    if (!r) return nullptr;
    Transition(r, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (game::Opt().smaa) {
        if (ID3D12Resource* aa = Smaa(r, t->fmt, t->w, t->h)) r = aa;
    }
    return r;
}

// src in the pixel shader resource state: SMAA's blend of it, null when it can't run
ID3D12Resource* D3D12Backend::Smaa(ID3D12Resource* src, DXGI_FORMAT fmt, uint32_t w, uint32_t h) {
    static const std::string hlsl = std::string(kSmaaConfig) + kSmaaHlsl + kSmaaPasses;
    if (!EnsureSmaaLookups()) return nullptr;
    if (!EnsureSmaaTargets(fmt, w, h)) return nullptr;
    if (!DrawSmaaPasses(src, fmt, w, h, hlsl.c_str())) return nullptr;
    return smaa_[2].Get();
}

bool D3D12Backend::EnsureSmaaLookups() {
    // smaa_textures.h: area 160 x 560 in two channels, search 64 x 16 in one
    constexpr SmaaLookup area{DXGI_FORMAT_R8G8_UNORM, 160, 560, 2, kSmaaArea};
    constexpr SmaaLookup search{DXGI_FORMAT_R8_UNORM, 64, 16, 1, kSmaaSearch};
    static_assert(sizeof(kSmaaArea) == area.w * area.h * area.bpp);
    static_assert(sizeof(kSmaaSearch) == search.w * search.h * search.bpp);
    if (smaa_lut_[1]) return true;
    if (!CreateLookupTexture(smaa_lut_[0], area) || !CreateLookupTexture(smaa_lut_[1], search)) {
        smaa_lut_[0].Reset();
        smaa_lut_[1].Reset();
        return false;
    }
    return true;
}

// a lookup texture filled from l's data, left in the pixel shader resource state
bool D3D12Backend::CreateLookupTexture(ComPtr<ID3D12Resource>& r, const SmaaLookup& l) {
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(l.fmt, l.w, l.h);
    D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
    if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, st, nullptr, IID_PPV_ARGS(&r)))) {
        return false;
    }
    uint32_t row = l.w * l.bpp;
    uint32_t pitch = UploadPitch(row);
    Alloc a = Upload(uint64_t(pitch) * l.h, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    for (uint32_t y = 0; y < l.h; y++) std::memcpy(a.cpu + size_t(y) * pitch, l.data + size_t(y) * row, row);
    D3D12_TEXTURE_COPY_LOCATION dl{r.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION sl{a.res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    sl.PlacedFootprint.Offset = a.off;
    sl.PlacedFootprint.Footprint = {l.fmt, l.w, l.h, 1, pitch};
    cl_->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
    Transition(r.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return true;
}

// SMAA's own targets: edges, then blend weights, then the blended frame in the frame's format
constexpr DXGI_FORMAT kSmaaEdgeFormat = DXGI_FORMAT_R8G8_UNORM;
constexpr DXGI_FORMAT kSmaaWeightFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

bool D3D12Backend::EnsureSmaaTargets(DXGI_FORMAT fmt, uint32_t w, uint32_t h) {
    if (smaa_[2] && smaa_w_ == w && smaa_h_ == h && smaa_fmt_ == fmt) return true;
    smaa_w_ = smaa_h_ = 0;
    const DXGI_FORMAT f[kSmaaTargets] = {kSmaaEdgeFormat, kSmaaWeightFormat, fmt};
    for (int i = 0; i < kSmaaTargets; i++) {
        if (!CreateSmaaTarget(i, f[i], w, h)) {
            for (auto& r : smaa_) {
                if (r) Release(std::move(r));
            }
            return false;
        }
    }
    smaa_w_ = w;
    smaa_h_ = h;
    smaa_fmt_ = fmt;
    LOGI("d3d12: SMAA %ux%u", w, h);
    return true;
}

bool D3D12Backend::CreateSmaaTarget(int i, DXGI_FORMAT fmt, uint32_t w, uint32_t h) {
    if (smaa_[i]) Release(std::move(smaa_[i]));
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(fmt, w, h);
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    smaa_state_[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
    HRESULT hr = dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, smaa_state_[i], nullptr,
                                               IID_PPV_ARGS(&smaa_[i]));
    if (FAILED(hr)) return false;
    dev_->CreateRenderTargetView(smaa_[i].Get(), nullptr, SmaaView(i));
    return true;
}

// edges, blend weights, then the blend of src into smaa_[2], left readable
bool D3D12Backend::DrawSmaaPasses(ID3D12Resource* src, DXGI_FORMAT fmt, uint32_t w, uint32_t h, const char* hlsl) {
    // edge detection discards where there is no edge, so the edges start clear each frame
    const float clear[4] = {};
    float p[8] = {1.0f / w, 1.0f / h, float(w), float(h)};
    Transition(smaa_[0].Get(), smaa_state_[0], D3D12_RESOURCE_STATE_RENDER_TARGET);
    cl_->ClearRenderTargetView(SmaaView(0), clear, 0, nullptr);
    ID3D12Resource* const edges[3] = {src, nullptr, nullptr};
    const DXGI_FORMAT edges_fmt[3] = {fmt, fmt, fmt};
    if (!Pass(hlsl, "vs_edges", "smaa_edges", kSmaaEdgeFormat, SmaaView(0), w, h, edges, edges_fmt, p, -1)) {
        return false;
    }
    Transition(smaa_[0].Get(), smaa_state_[0], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(smaa_[1].Get(), smaa_state_[1], D3D12_RESOURCE_STATE_RENDER_TARGET);
    cl_->ClearRenderTargetView(SmaaView(1), clear, 0, nullptr);
    ID3D12Resource* const weights[3] = {smaa_[0].Get(), smaa_lut_[0].Get(), smaa_lut_[1].Get()};
    const DXGI_FORMAT weights_fmt[3] = {kSmaaEdgeFormat, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8_UNORM};
    if (!Pass(hlsl, "vs_weights", "smaa_weights", kSmaaWeightFormat, SmaaView(1), w, h, weights, weights_fmt, p, -1)) {
        return false;
    }
    Transition(smaa_[1].Get(), smaa_state_[1], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(smaa_[2].Get(), smaa_state_[2], D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource* const blend[3] = {src, smaa_[1].Get(), nullptr};
    const DXGI_FORMAT blend_fmt[3] = {fmt, kSmaaWeightFormat, fmt};
    if (!Pass(hlsl, "vs_blend", "smaa_blend", fmt, SmaaView(2), w, h, blend, blend_fmt, p, -1)) return false;
    Transition(smaa_[2].Get(), smaa_state_[2], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return true;
}

void D3D12Backend::DrawSdrFrame(Target* t, ID3D12Resource* r, D3D12_CPU_DESCRIPTOR_HANDLE bb) {
    float black[4] = {0, 0, 0, 1};
    cl_->ClearRenderTargetView(bb, black, 0, nullptr);
    cl_->OMSetRenderTargets(1, &bb, FALSE, nullptr);
    bound_rt_ = bound_ds_ = nullptr;
    if (t) BlitFrame(*t, r, kBgra);
    RenderUi();
}

bool D3D12Backend::EnsureOutTargets() {
    if (out_[kOutFrame] && out_[kOutPanel] && out_w_ == bb_w_ && out_h_ == bb_h_) return true;
    out_w_ = bb_w_;
    out_h_ = bb_h_;
    return CreateOutTarget(kOutFrame, kOutFrameFormat) && CreateOutTarget(kOutPanel, kBgra);
}

bool D3D12Backend::CreateOutTarget(int i, DXGI_FORMAT fmt) {
    if (out_[i]) Release(std::move(out_[i]));
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(fmt, bb_w_, bb_h_);
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    out_state_[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
    HRESULT hr = dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, out_state_[i], nullptr,
                                               IID_PPV_ARGS(&out_[i]));
    if (FAILED(hr)) {
        LOGE("d3d12: no %ux%u HDR10 output target", bb_w_, bb_h_);
        return false;
    }
    dev_->CreateRenderTargetView(out_[i].Get(), nullptr, OutView(i));
    return true;
}

// frame and panel into their own targets, then both into the back buffer as HDR10, panel at SDR white
void D3D12Backend::DrawHdrFrame(Target* t, ID3D12Resource* r, D3D12_CPU_DESCRIPTOR_HANDLE bb) {
    D3D12_CPU_DESCRIPTOR_HANDLE frame = OutView(kOutFrame);
    D3D12_CPU_DESCRIPTOR_HANDLE panel = OutView(kOutPanel);
    float clear[4] = {0, 0, 0, 0};
    for (int i = 0; i < kOutTargets; i++) {
        Transition(out_[i].Get(), out_state_[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    cl_->ClearRenderTargetView(frame, clear, 0, nullptr);
    cl_->ClearRenderTargetView(panel, clear, 0, nullptr);
    cl_->OMSetRenderTargets(1, &frame, FALSE, nullptr);
    bound_rt_ = bound_ds_ = nullptr;
    if (t) BlitFrame(*t, r, kOutFrameFormat);
    cl_->OMSetRenderTargets(1, &panel, FALSE, nullptr);
    RenderUi();
    Begin();  // RenderUi left ImGui's heap and root signature bound
    for (int i = 0; i < kOutTargets; i++) {
        Transition(out_[i].Get(), out_state_[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    ID3D12Resource* const src[3] = {out_[kOutFrame].Get(), out_[kOutPanel].Get(), nullptr};
    const DXGI_FORMAT fmt[3] = {kOutFrameFormat, kBgra, kBgra};
    float p[8] = {paper_nits_, peak_nits_, 0, 0};
    Pass(kHdrHlsl, "hdr10", kHdr10Format, bb, bb_w_, bb_h_, src, fmt, p, -1);
}

// Colour blind modes: Machado 2009 simulation at full severity, then Fidaner's daltonize, which moves the difference
// the eye loses into channels it still sees. Rows of protanopia, deuteranopia, tritanopia.
constexpr float kColourBlindSimulate[3][9] = {
    {0.152286f, 1.052583f, -0.204868f, 0.114503f, 0.786281f, 0.099216f, -0.003882f, -0.048116f, 1.051998f},
    {0.367322f, 0.860646f, -0.227968f, 0.280085f, 0.672501f, 0.047413f, -0.011820f, 0.042940f, 0.968881f},
    {1.255528f, -0.076749f, -0.178779f, -0.078411f, 0.930809f, 0.147602f, 0.004733f, 0.691367f, 0.303900f},
};
constexpr float kColourBlindShift[3][9] = {
    {0, 0, 0, 0.7f, 1, 0, 0.7f, 0, 1},
    {0, 0, 0, 0.7f, 1, 0, 0.7f, 0, 1},
    {1, 0, 0.7f, 0, 1, 0.7f, 0, 0, 0},
};

// mode 1 to 3: identity + shift * (identity - simulate)
std::array<float, 9> ColourBlindMatrix(uint32_t mode) {
    const float* sim = kColourBlindSimulate[mode - 1];
    const float* shift = kColourBlindShift[mode - 1];
    std::array<float, 9> m{};
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            float lost = 0;
            for (int k = 0; k < 3; k++) lost += shift[r * 3 + k] * (float(k == c) - sim[k * 3 + c]);
            m[r * 3 + c] = float(r == c) + lost;
        }
    }
    return m;
}

// the frame letterboxed to the game's aspect into the bound target
void D3D12Backend::BlitFrame(Target& t, ID3D12Resource* r, DXGI_FORMAT rtv) {
    float aspect = game::Aspect();
    float w = float(bb_w_);
    float h = float(bb_h_);
    float vw = std::min(w, h * aspect);
    float vh = vw / aspect;
    float uv[4] = {0, 0, 1, 1};
    D3D12_VIEWPORT vp{(w - vw) / 2, (h - vh) / 2, vw, vh, 0, 1};
    D3D12_RECT scissor{0, 0, LONG(bb_w_), LONG(bb_h_)};
    cl_->RSSetViewports(1, &vp);
    cl_->RSSetScissorRects(1, &scissor);
    uint32_t mode = std::min(game::Opt().colour_blind, 3u);
    std::array<float, 9> colour = mode ? ColourBlindMatrix(mode) : std::array<float, 9>{};
    if (r) Blit(r, t.fmt, uv, {.gamma = gamma_, .rtv = rtv, .colour = mode ? colour.data() : nullptr});
}

void D3D12Backend::RenderUi() {
    std::lock_guard lock(app::UiLock());
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (app::kGame.ui) app::kGame.ui(fps_);
    ImGui::Render();
    ID3D12DescriptorHeap* uh[] = {ui_heap_.Get()};
    cl_->SetDescriptorHeaps(1, uh);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cl_.Get());
}

void D3D12Backend::FinishCapture(const Surface& front) {
    CapStep(Surface{});
    if (Target* f = FindTarget(front, false)) CapSave(*f, "final", f->range);
    for (auto& t : cap_tex_) {
        char name[32];
        snprintf(name, sizeof(name), "tex_%08X", t.data);
        D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        CapSave({.res = t.res.Get(), .state = &st, .fmt = t.fmt, .w = t.w, .h = t.h}, name);
    }
    fclose(cap_);
    cap_ = nullptr;
    cap_tex_.clear();
    LOGI("d3d12: frame captured to %s", cap_dir_.string().c_str());
}

void D3D12Backend::StartCapture() {
    SYSTEMTIME tm;
    GetLocalTime(&tm);
    char stamp[32];
    snprintf(stamp, sizeof(stamp), "%02u%02u%02u", tm.wHour, tm.wMinute, tm.wSecond);
    std::error_code ec;
    cap_dir_ = std::filesystem::weakly_canonical(app::ExeDir() / diag::CaptureDir() / stamp, ec);
    std::filesystem::create_directories(cap_dir_, ec);
    cap_ = _wfopen((cap_dir_ / "frame.txt").c_str(), L"w");
    cap_i_ = cap_rt_ = 0;
    cap_seen_.clear();
    cap_lights_.clear();
    cap_sh_.clear();
}

// ramp_ holds the red, green and blue ramps, 256 entries each
constexpr int kRampRed = 0;
constexpr int kRampGreen = 256;
constexpr int kRampBlue = 512;

void D3D12Backend::UploadGammaRamp() {
    constexpr uint32_t kRampBytes = 256 * 4;  // one BGRA texel per ramp entry
    ramp_dirty_ = false;
    Alloc a = Upload(kRampBytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    bool identity = true;
    for (int i = 0; i < 256; i++) {
        uint8_t* p = a.cpu + i * 4;
        p[0] = ramp_[kRampBlue + i];
        p[1] = ramp_[kRampGreen + i];
        p[2] = ramp_[kRampRed + i];
        p[3] = 255;
        identity &= ramp_[kRampRed + i] == i && ramp_[kRampGreen + i] == i && ramp_[kRampBlue + i] == i;
    }
    gamma_ = !identity;
    Transition(lut_.Get(), lut_state_, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dl{lut_.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION sl{a.res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    sl.PlacedFootprint.Offset = a.off;
    sl.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, 256, 1, 1, kRampBytes};
    cl_->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
}

void D3D12Backend::ReleaseOldTextures() {
    constexpr uint64_t kSweepEvery = 60;    // presents between sweeps
    constexpr size_t kTexturesKept = 2048;  // no sweep below this many
    constexpr uint64_t kIdleFrames = 600;
    // textures unused for ten seconds go, levels stream theirs in and out
    if (presents_ % kSweepEvery != 0 || textures_.size() <= kTexturesKept) return;
    for (auto it = textures_.begin(); it != textures_.end();) {
        if (it->second.frame + kIdleFrames < presents_) {
            CurrentFrame().garbage.push_back(it->second.res);
            it = textures_.erase(it);
        } else {
            ++it;
        }
    }
}

void D3D12Backend::ResetFrame() {
    Frame& f = CurrentFrame();
    if (f.fence && fence_->GetCompletedValue() < f.fence) {
        auto perf_wait = PerfClock::now();
        WaitFence(f.fence);
        g_perf.wait += PerfMs(perf_wait);
    }
    if (f.raster_finished && f.raster_timings && raster_timestamp_frequency_) {
        void* mapped = nullptr;
        D3D12_RANGE read{0, 8 * sizeof(uint64_t)};
        if (SUCCEEDED(f.raster_timings->Map(0, &read, &mapped))) {
            const auto* timestamps = static_cast<const uint64_t*>(mapped);
            double ms[4] = {-1,-1,-1,-1};
            for (unsigned i=0;i<4;++i)
                if ((f.raster_finished & (1u<<i)) && timestamps[i*2+1]>=timestamps[i*2])
                    ms[i] = double(timestamps[i*2+1]-timestamps[i*2])*1000.0/raster_timestamp_frequency_;
            D3D12_RANGE written{}; f.raster_timings->Unmap(0, &written);
            LOGR("Raster GPU ms frame %llu: snapshot=%.3f shadow-map=%.3f surface=%.3f volumes=%.3f",
                 (unsigned long long)f.raster_profile_frame, ms[0],ms[1],ms[2],ms[3]);
            std::ofstream report(f.raster_capture_dir / "raster-timings.txt");
            report << "Frame " << f.raster_profile_frame << " GPU milliseconds\n"
                   << "Scene copy: " << ms[0] << "\nShadow map: " << ms[1]
                   << "\nSurface effects: " << ms[2] << "\nVolumetrics: " << ms[3]
                   << "\nCapture overhead can affect these timings. -1 means not recorded.\n";
        }
    }
    f.raster_started = f.raster_finished = 0;
#ifdef BLACK_ENABLE_FSR
    if (f.fsr_finished && f.fsr_timings && fsr_timestamp_frequency_) {
        void* mapped = nullptr;
        D3D12_RANGE read{0, 8 * sizeof(uint64_t)};
        if (SUCCEEDED(f.fsr_timings->Map(0, &read, &mapped))) {
            const auto* timestamps = static_cast<const uint64_t*>(mapped);
            double ms[4] = {-1,-1,-1,-1};
            for (unsigned i=0;i<4;++i)
                if ((f.fsr_finished & (1u<<i)) && timestamps[i*2+1]>=timestamps[i*2])
                    ms[i] = double(timestamps[i*2+1]-timestamps[i*2])*1000.0/fsr_timestamp_frequency_;
            D3D12_RANGE written{}; f.fsr_timings->Unmap(0, &written);
            LOGR("FSR GPU ms frame %llu (%ux%u input): snapshot=%.3f reactive=%.3f inputs=%.3f upscale=%.3f",
                 (unsigned long long)f.fsr_profile_frame, f.fsr_profile_width, f.fsr_profile_height, ms[0],ms[1],ms[2],ms[3]);
        }
    }
    f.fsr_started = f.fsr_finished = 0;
    fsr_after_hud_ = false;
    fsr_hud_open_ = false;
    fsr_present_frame_ = UINT64_MAX;
    fsr_jitter_ = {};
    static const bool jitter_requested = std::getenv("BLACK_FSR_JITTER") != nullptr;
    if ((jitter_requested || fsr_quality_) && fsr_test_enabled_ && fsr_test_width_) {
        if (!m_Upscaler->jitter(presents_, fsr_jitter_)) LOGR("FSR jitter: %s", m_Upscaler->error().c_str());
        else if (presents_ % 120 == 0)
            LOGR("FSR jitter frame %llu: %.6f %.6f (%u phases)", (unsigned long long)presents_,
                 fsr_jitter_.X, fsr_jitter_.Y, fsr_jitter_.Phases);
    }
    if (f.fsr_readback_pending) {
        void* mapped = nullptr; D3D12_RANGE read{0,16*256};
        if (SUCCEEDED(f.fsr_readback->Map(0,&read,&mapped))) {
            unsigned invalid = 0; float low = INFINITY, high = -INFINITY;
            for (unsigned y=0;y<16;++y) for (unsigned x=0;x<16;++x) {
                auto pixel = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped)+y*256+x*8);
                for(unsigned c=0;c<3;++c) {
                    uint16_t half=pixel[c]; unsigned exponent=(half>>10)&31;
                    if(exponent==31){++invalid;continue;}
                    float fraction=(half&1023)/1024.f;
                    float value=exponent?std::ldexp(1+fraction,int(exponent)-15):std::ldexp(fraction,-14);
                    if(half&0x8000)value=-value;
                    low=std::min(low,value);high=std::max(high,value);
                }
            }
            D3D12_RANGE written{};f.fsr_readback->Unmap(0,&written);
            LOGR("FSR scene readback frame %llu: invalid=%u RGB range %.5f..%.5f",(unsigned long long)f.fsr_readback_frame,invalid,low,high);
            if(invalid) { fsr_test_enabled_=false; game::g_fsr_active=false; }
        }
        f.fsr_readback_pending=false;
    }
#endif
#ifdef BLACK_ENABLE_DXR
    if (f.ray_readback_pending) {
        void* data = nullptr;
        D3D12_RANGE read{0, 8};
        if (SUCCEEDED(f.ray_readback->Map(0, &read, &data))) {
            uint64_t bytes = 0;
            std::memcpy(&bytes, data, 8);
            static bool reported = false;
            if (!reported || f.ray_generation % 120 == 0) {
                LOGR("DXR: GPU captured %llu triangles for frame %llu",
                     (unsigned long long)(bytes / (3 * f.ray_capture_stride)), (unsigned long long)f.ray_generation);
                reported = true;
            }
            D3D12_RANGE written{0, 0};
            f.ray_readback->Unmap(0, &written);
        }
        f.ray_readback_pending = false;
    }
#endif
    f.alloc->Reset();
    f.garbage.clear();
    f.used = 0;
    f.srv = 0;
    cl_->Reset(f.alloc.Get(), nullptr);
    Begin();
}

void D3D12Backend::CountFps() {
    fps_n_++;
    auto now = std::chrono::steady_clock::now();
    double el = std::chrono::duration<double>(now - fps_t_).count();
    if (el >= 0.5) {
        fps_ = fps_n_ / el;
        fps_n_ = 0;
        fps_t_ = now;
    }
}

void LogPerf() {
    static PerfClock::time_point perf_start = PerfClock::now();
    static uint64_t perf_frames = 0;
    perf_frames++;
    double el = PerfMs(perf_start);
    if (el >= 1000.0) {
        Perf& p = g_perf;
        double n = double(perf_frames);
        double host = p.draw + p.clear + p.copy + p.present + p.sync;
        LOGI("perf: %.1f fps %.2f ms/frame | host %.2f (draw %.2f: assemble %.2f bind %.2f [check %.2f, upload %.2f] compile %.2f; "
             "clear %.2f copy %.2f sync %.2f present %.2f [swap %.2f wait %.2f]) other %.2f",
             n * 1000.0 / el, el / n, host / n, p.draw / n, p.assemble / n, p.bind / n, p.sig / n, p.texup / n,
             p.compile / n, p.clear / n, p.copy / n, p.sync / n, p.present / n, p.swap / n, p.wait / n,
             (el - host) / n);
        LOGI("perf: title thread per frame: recording %.2f ms, waiting %.2f ms (%.1f waits: read-back %.2f resource %.2f fence %.2f "
             "flush %.2f copy %.2f, next frame %.2f) | read-backs waited for: %.1f lock, %.1f NOOVERWRITE",
             g_perf_capture_ns.exchange(0) / n / 1e6, g_perf_wait_ns.exchange(0) / n / 1e6,
             g_perf_waits.exchange(0) / n, g_perf_wait_kind_ns[0].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[1].exchange(0) / n / 1e6, g_perf_wait_kind_ns[2].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[3].exchange(0) / n / 1e6, g_perf_wait_kind_ns[4].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[5].exchange(0) / n / 1e6, g_perf_sync_block.exchange(0) / n,
             g_perf_sync_late.exchange(0) / n);
        LOGI("perf: per frame %.0f draws (%.0f raw) %.0fk verts %.1f MB upload %.1f overflow | %.0f checks %.2f MB hashed | %.1f tex uploads "
             "%.2f MB, %.1f new tex, %.1f new targets, %.1f target uploads, %.1f shrinks, %.1f read-backs %.1f late | %llu shaders %llu psos this second",
             p.draws / n, p.raw / n, p.verts / n / 1000.0, p.upload / n / 1048576.0, p.overflow / n, p.sigs / n,
             p.sig_bytes / n / 1048576.0, p.texups / n, p.texup_bytes / n / 1048576.0, p.newtex / n,
             p.targets / n, p.rtups / n, p.shrinks / n, p.syncs / n, p.lates / n,
             (unsigned long long)p.shaders, (unsigned long long)p.psos);
        g_perf = Perf{};
        perf_start = PerfClock::now();
        perf_frames = 0;
    }
}

#ifdef BLACK_ENABLE_DXR
void D3D12Backend::updateRayProvider() {
    auto next = mods::Service<RayProvider>("graphics.raytracing.1");
    if (next == m_RayProvider) return;
    if (m_RayPass) {
        Flush();
        m_RayPass.reset();
    }
    m_RayProvider = std::move(next);
    if (m_RayProvider) m_RayPass.reset(m_RayProvider->create(dev_.Get()));
    game::g_raytracing_available = m_RayPass && m_RayPass->available();
}
#endif

void D3D12Backend::Present(const Surface& front) {
#ifdef BLACK_ENABLE_FSR
    updateFsrProvider();
#endif
#ifdef BLACK_ENABLE_DXR
    updateRayProvider();
#endif
#ifdef BLACK_ENABLE_DXR
    // Never carry an unconsumed scene packet into a different frame.
    ray_pending_ = false;
#endif
    PerfScope perf_present{g_perf.present};
    if (cap_) {
#ifdef BLACK_ENABLE_FSR
        if (fsr_present_frame_ == presents_ && front.data == fsr_present_rt_)
            CapSave(fsr_present_target_, "fsr_presented_hud", fsr_present_target_.range);
#endif
        FinishCapture(front);
    } else if ((g_capture.exchange(false) || [] (uint64_t frame) {
        static const uint64_t requested = [] {
            const char* value = std::getenv("BLACK_CAPTURE_FRAME");
            return value ? std::strtoull(value, nullptr, 10) : 0ull;
        }();
        return requested && frame == requested;
    }(presents_)) && CaptureOn()) {
        StartCapture();
    }
    UpdateHdrDisplay();
    ResizeSwap();
    Target* t = EnsureTarget(front, false);
    if (t && LatchCpuWrite(*t)) UploadTarget(*t, front);
    if (t) Resolve(*t);
    if (ramp_dirty_) UploadGammaRamp();
    Transition(lut_.Get(), lut_state_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

    uint32_t bi = swap_->GetCurrentBackBufferIndex();
#ifdef BLACK_ENABLE_FSR
    if (fsr_present_frame_ == presents_ && front.data == fsr_present_rt_) {
        t = &fsr_present_target_;
        if (presents_ % 120 == 0) LOGR("FSR presentation: %ux%u with output-resolution HUD", t->w, t->h);
    }
#endif
    if (pause_active_) t = &pause_output_;
    DrawFrame(t, bi);
    Submit(false);
    present_fence_[presents_ % (kFrames + 1)].store(fence_value_);
    bool vsync = app::Get().vsync;
    auto perf_swap = PerfClock::now();
    swap_->Present(vsync ? 1 : 0, !vsync && tearing_ ? DXGI_PRESENT_ALLOW_TEARING : 0);
    g_perf.swap += PerfMs(perf_swap);

    presents_++;
    presents_seen_.store(presents_);
    frame_++;
    ReleaseOldTextures();
    ResetFrame();
    CountFps();
    if (diag::Perf()) LogPerf();
    ApplySettings();
}

void D3D12Backend::ApplySettings() {
    auto video = mods::Service<blackout::VideoTexture>(blackout::VideoTextureService);
    if (m_VideoTexture.res && (video != m_VideoProvider || presents_ - m_LastVideoPresent > 3)) {
        Release(std::move(m_VideoTexture.res));
        m_VideoSerial = 0;
    }
    m_VideoProvider = std::move(video);
    auto textureProvider = mods::Service<mods::TextureProvider>("graphics.hdtextures.1");
    bool texturesChanged = texturedumper::Update();
    if (texturesChanged || textureProvider != m_TextureProvider) {
        for (auto& [id, texture] : textures_) { texture.pack_gen = 0; texture.swap = nullptr; }
        ReleasePackTextures();
        m_TextureProvider = std::move(textureProvider);
    }
    float want = app::RenderScale(guest_h_);
#ifdef BLACK_ENABLE_FSR
    UpdateFsrQuality();
    want = SceneRenderScale();
#endif
    bool remake = ext_ && ext_->Settings();
    uint32_t msaa = game::Opt().msaa;
    if (std::fabs(want - scale_) > 1e-4f || remake || msaa != msaa_set_) {
        Flush();
        for (auto& [key, tg] : targets_) (tg.depth ? free_dsv_ : free_rtv_).push_back(tg.view);
        targets_.clear();
        scale_ = want;
        if (msaa != msaa_set_) {
            msaa_set_ = msaa;
            msaa_ = Samples(msaa_set_);
        }
        if (ext_) ext_->Reset(*this);
        bound_rt_ = bound_ds_ = nullptr;
    }
}

// the target resolved, then shrunk with o when it is not guest sized BGRA; res null on failure
D3D12Backend::CopySource D3D12Backend::PrepareCopySource(Target& t, const ShrinkOptions& o) {
    Resolve(t);
    D3D12_RESOURCE_STATES* st;
    CopySource out{Flat(t, st), nullptr};
    if (!out.res) return out;
    if (t.w != t.gw || t.h != t.gh || t.fmt != kBgra) {
        out.down = Shrink(out.res, *st, t.fmt, t.gw, t.gh, o);
        out.res = out.down.Get();
    } else {
        Transition(out.res, *st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    }
    return out;
}

// the CPU reads a surface the GPU drew: bring the pixels back
void D3D12Backend::Sync(uint32_t data, uint32_t) {
    auto it = targets_.find(TargetMapKey(data, false));
    if (it == targets_.end() || !it->second.drawn) return;
    PerfScope perf_sync{g_perf.sync};
    g_perf.syncs++;
    if (diag::Perf()) {
        LOG_FIRST(16, "perf: read-back of %08X (%ux%u guest, %ux%u host)", data, it->second.gw, it->second.gh,
                  it->second.w, it->second.h);
    }
    Target& t = it->second;
    // src.down, when there is one, stays alive until ReadBack is done
    CopySource src = PrepareCopySource(t, {});
    if (!src.res) return;
    std::vector<uint8_t> px;
    if (!ReadBack(src.res, t.gw, t.gh, px)) return;
    // color targets are 32 bit linear in guest memory, the pitch rounds to 64 bytes
    uint32_t pitch = GuestPitch(t.gw);
    uint8_t* guest = static_cast<uint8_t*>(kernel::HostPtr(data));
    for (uint32_t y = 0; y < t.gh; y++) std::memcpy(guest + size_t(y) * pitch, &px[size_t(y) * t.gw * 4], t.gw * 4);
    t.read = std::move(px);
    t.drawn = false;
    t.sig = MemSig(t.data, t.bytes);
}

// A NOOVERWRITE lock: the console reads whatever the GPU has finished, so a surface locked every frame gets the newest
// finished copy (a frame or two old) and the CPU never waits on the GPU; one locked now and then still waits in Sync
void D3D12Backend::SyncLate(uint32_t data) {
    if (!DeliverLate(data)) Sync(data, 0);
    RecordLate(data);
}

bool D3D12Backend::DeliverLate(uint32_t data) {
    std::lock_guard lock(late_lock_);
    auto it = late_.find(data);
    if (it == late_.end()) return false;
    Late& l = it->second;
    uint64_t done = fence_->GetCompletedValue();
    uint64_t now = presents_seen_.load();
    int best = -1;
    for (int i = 0; i < kFrames; i++) {
        bool finished = l.fence[i] && l.fence[i] <= done;
        bool recent = now - l.frame[i] <= uint64_t(kFrames) + 1;
        bool newest = best < 0 || l.fence[i] > l.fence[best];
        if (finished && recent && newest) best = i;
    }
    if (best < 0) {
        if (diag::Perf()) {
            LOG_FIRST(16, "perf: late %08X nothing finished: done %llu now %llu, slots %llu/%llu %llu/%llu %llu/%llu",
                      data, (unsigned long long)done, (unsigned long long)now, (unsigned long long)l.fence[0],
                      (unsigned long long)l.frame[0], (unsigned long long)l.fence[1], (unsigned long long)l.frame[1],
                      (unsigned long long)l.fence[2], (unsigned long long)l.frame[2]);
        }
        return false;
    }
    if (l.fence[best] > l.delivered) {
        uint8_t* p = nullptr;
        // the last row is not padded to the pitch: a range to the end of the pitch fails to map
        D3D12_RANGE rr{0, size_t(l.row_pitch) * (l.gh - 1) + l.gw * 4};
        if (FAILED(l.rb[best]->Map(0, &rr, reinterpret_cast<void**>(&p)))) return false;
        uint32_t pitch = GuestPitch(l.gw);
        uint8_t* dst = static_cast<uint8_t*>(kernel::HostPtr(data));
        for (uint32_t y = 0; y < l.gh; y++) std::memcpy(dst + size_t(y) * pitch, p + size_t(y) * l.row_pitch, l.gw * 4);
        D3D12_RANGE none{0, 0};
        l.rb[best]->Unmap(0, &none);
        l.delivered = l.fence[best];
    }
    return true;
}

// a slot set for another size: its buffers go with the frame
void D3D12Backend::ResetLate(Late& l, const Target& t) {
    auto& garbage = CurrentFrame().garbage;
    for (auto& r : l.rb) {
        if (r) garbage.push_back(r);
    }
    if (l.down) garbage.push_back(l.down);
    l = Late{};
    l.gw = t.gw;
    l.gh = t.gh;
}

// the target as a guest sized BGRA copy source, shrunk into l.down when it is not one already
ID3D12Resource* D3D12Backend::PrepareLateSource(Target& t, Late& l) {
    ShrinkOptions reuse{.into = l.down.Get(), .into_state = l.down_state};
    CopySource src = PrepareCopySource(t, reuse);
    if (src.down) {
        l.down = src.down;
        l.down_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
    }
    return src.res;
}

// src into the readback buffer of the slot, made on first use
void D3D12Backend::RecordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src) {
    D3D12_RESOURCE_DESC rd = src->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    UINT rows;
    UINT64 row_size;
    UINT64 bytes;
    dev_->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_size, &bytes);
    if (!l.rb[slot]) {
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC bd = BufferDesc(bytes);
        if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                 nullptr, IID_PPV_ARGS(&l.rb[slot])))) {
            return;
        }
    }
    D3D12_TEXTURE_COPY_LOCATION dl{l.rb[slot].Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    dl.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION sl{src, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    cl_->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
    l.row_pitch = fp.Footprint.RowPitch;
    l.fence[slot] = fence_value_ + 1;  // the next Submit carries it
    l.frame[slot] = presents_;
    l.next = (slot + 1) % kFrames;
}

void D3D12Backend::RecordLate(uint32_t data) {
    auto it = targets_.find(TargetMapKey(data, false));
    if (it == targets_.end()) return;
    Target& t = it->second;
    PerfScope perf_sync{g_perf.sync};
    g_perf.lates++;
    // what DeliverLate or Sync left in guest memory is no CPU write to upload back
    t.sig = MemSig(t.data, t.bytes);
    t.read.clear();
    std::lock_guard lock(late_lock_);
    Late& l = late_[data];
    if (l.gw != t.gw || l.gh != t.gh) {
        if (diag::Perf()) LOG_FIRST(16, "perf: late %08X ring reset, %ux%u -> %ux%u", data, l.gw, l.gh, t.gw, t.gh);
        ResetLate(l, t);
    }
    // a copy for a later lock, unless the GPU is a whole ring behind
    uint32_t slot = l.next;
    if (l.fence[slot] > fence_->GetCompletedValue()) return;
    ID3D12Resource* src = PrepareLateSource(t, l);
    if (!src) return;
    RecordLateCopy(l, slot, src);
}

// filters src into a new w x h target, left as a copy source
ComPtr<ID3D12Resource> D3D12Backend::Shrink(ID3D12Resource* src, D3D12_RESOURCE_STATES& st, DXGI_FORMAT fmt,
                                            uint32_t w, uint32_t h, const ShrinkOptions& o) {
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, w, h);
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE cv{};
    cv.Format = td.Format;
    ComPtr<ID3D12Resource> down = o.into;
    D3D12_RESOURCE_STATES down_state = o.into ? o.into_state : D3D12_RESOURCE_STATE_RENDER_TARGET;
    g_perf.shrinks++;
    if (free_rtv_.empty()) return nullptr;
    if (down) {
        Transition(down.Get(), down_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    } else if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                                                    D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, IID_PPV_ARGS(&down)))) {
        return nullptr;
    }
    // borrows the next free view without taking it, only for this recording
    D3D12_CPU_DESCRIPTOR_HANDLE rh = Cpu(rtv_heap_.Get(), free_rtv_.back(), rtv_inc_);
    dev_->CreateRenderTargetView(down.Get(), nullptr, rh);
    Transition(src, st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    SetBlitTarget(rh, w, h);
    float uv[4] = {0, 0, 1, 1};
    Blit(src, fmt, uv, {.alpha = true, .taps = o.taps, .mul = o.mul});
    Transition(down.Get(), down_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    return down;
}

// a BGRA copy source to the CPU, rows packed; waits for the GPU
bool D3D12Backend::ReadBack(ID3D12Resource* res, uint32_t w, uint32_t h, std::vector<uint8_t>& out) {
    D3D12_RESOURCE_DESC rd = res->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
    UINT rows;
    UINT64 row_size;
    UINT64 bytes;
    dev_->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_size, &bytes);
    ComPtr<ID3D12Resource> rb;
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd = BufferDesc(bytes);
    if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&rb)))) {
        return false;
    }
    D3D12_TEXTURE_COPY_LOCATION dl{rb.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    dl.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION sl{res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    cl_->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
    Flush();
    uint8_t* p = nullptr;
    rb->Map(0, nullptr, reinterpret_cast<void**>(&p));
    out.resize(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; y++) std::memcpy(&out[size_t(y) * w * 4], p + size_t(y) * fp.Footprint.RowPitch, w * 4);
    rb->Unmap(0, nullptr);
    return true;
}

// BMP file and info header: byte offsets of the fields CapSave writes
constexpr int kBmpHeaderBytes = 54;
constexpr int kBmpFileSize = 2;
constexpr int kBmpPixelOffset = 10;
constexpr int kBmpInfoSize = 14;
constexpr int kBmpWidth = 18;
constexpr int kBmpHeight = 22;  // negative: rows top down
constexpr int kBmpPlanes = 26;
constexpr int kBmpBitCount = 28;
constexpr int kBmpImageSize = 34;
constexpr uint32_t kBmpInfoBytes = 40;

void D3D12Backend::CapSave(const CapImage& img, const char* name) {
    ComPtr<ID3D12Resource> down = Shrink(img.res, *img.state, img.fmt, img.w, img.h, {.mul = img.mul});
    std::vector<uint8_t> px;
    if (!down || !ReadBack(down.Get(), img.w, img.h, px)) return;
    FILE* f = _wfopen((cap_dir_ / (std::string(name) + ".bmp")).c_str(), L"wb");
    if (!f) return;
    uint8_t hd[kBmpHeaderBytes] = {'B', 'M'};  // BITMAPFILEHEADER and BITMAPINFOHEADER, top down 32 bit
    auto put = [&](int o, uint32_t v) { std::memcpy(hd + o, &v, 4); };
    put(kBmpFileSize, kBmpHeaderBytes + uint32_t(px.size()));
    put(kBmpPixelOffset, kBmpHeaderBytes);
    put(kBmpInfoSize, kBmpInfoBytes);
    put(kBmpWidth, img.w);
    put(kBmpHeight, uint32_t(-int32_t(img.h)));
    hd[kBmpPlanes] = 1;
    hd[kBmpBitCount] = 32;
    put(kBmpImageSize, uint32_t(px.size()));
    fwrite(hd, 1, kBmpHeaderBytes, f);
    fwrite(px.data(), 1, px.size(), f);
    fclose(f);
}

void D3D12Backend::CapSave(Target& t, const char* name, float mul) {
    D3D12_RESOURCE_STATES* st;
    ID3D12Resource* r = Flat(t, st);
    if (!r) return;
    DXGI_FORMAT fmt = t.depth ? SceneDepthSrvFormat() : t.fmt;
    CapSave({.res = r, .state = st, .fmt = fmt, .w = t.gw, .h = t.gh, .mul = mul}, name);
}

// the frame moves to another target: save the one it leaves
void D3D12Backend::CapStep(const Surface& rt) {
    uint32_t d = rt.header ? mem::VirtualFromPhysical(rt.data) : 0;
    if (d == cap_rt_) return;
    auto it = targets_.find(TargetMapKey(cap_rt_, false));
    if (cap_rt_ && it != targets_.end()) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_%08X", cap_i_, cap_rt_);
        CapSave(it->second, name, it->second.range);
    }
    auto z = targets_.find(TargetMapKey(cap_rt_, true));
    if (cap_rt_ && z != targets_.end()) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_%08X_z", cap_i_, cap_rt_);
        CapSave(z->second, name, 1);
    }
    cap_rt_ = d;
}

void D3D12Backend::Capture(Target& t, const char* tag, float mul) {
    if (!cap_) return;
    char name[32];
    snprintf(name, sizeof(name), "%04u_%s_%08X", cap_i_, tag, t.data);
    CapSave(t, name, mul);
}

void D3D12Backend::SetGamma(const uint8_t* ramp) {
    std::memcpy(ramp_, ramp, sizeof(ramp_));
    ramp_dirty_ = true;
}

// the slot is not reused before the caller's wait: the title runs at most one present ahead
void D3D12Backend::WaitGpuFrame(uint64_t n) {
    uint64_t fence = present_fence_[n % (kFrames + 1)].load();
    if (fence > fence_->GetCompletedValue()) fence_->SetEventOnCompletion(fence, nullptr);
}

D3D12Backend* g_d3d12 = nullptr;

}  // namespace

std::unique_ptr<Backend> CreateBackend() {
    auto backend = std::make_unique<D3D12Backend>();
    g_d3d12 = backend.get();
    return backend;
}

void WaitGpuFrame(uint64_t n) {
    if (g_d3d12) g_d3d12->WaitGpuFrame(n);
}

}  // namespace gpu
