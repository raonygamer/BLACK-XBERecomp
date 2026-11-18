#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "core/log.h"
#include "d3d/raytracing.h"
#include "ConvertVertices.h"
#include "TraceEffects.h"
#include "TraceVolume.h"
#include "CompositeEffects.h"
#include "ResolveVolume.h"

using Microsoft::WRL::ComPtr;

void logx::Write(logx::Level, const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
}

namespace {

constexpr uint32_t kSize = 64;
constexpr float kNear = 1, kFar = 10;
constexpr float kZOffset = kFar / (kFar - kNear);
constexpr float kZNumerator = -kNear * kFar / (kFar - kNear);
constexpr float kBackground[] = {0.2f, 0.3f, 0.4f, 1};
constexpr float kOccluder[] = {0.9f, 0.1f, 0.05f, 1};
constexpr float kDetail[] = {0.7f, 0.6f, 0.5f, 1};
constexpr D3D12_RECT kBlockerRect{44, 24, 56, 40};

void Check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
        char error[256];
        std::snprintf(error, sizeof(error), "%s failed: 0x%08lx", operation, static_cast<unsigned long>(hr));
        throw std::runtime_error(error);
    }
}

void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

float Depth(float z) { return kZOffset + kZNumerator / z; }

float Half(uint16_t h) {
    uint32_t sign = uint32_t(h & 0x8000) << 16;
    uint32_t exp = (h >> 10) & 31, mantissa = h & 1023, bits;
    if (!exp) {
        if (!mantissa) bits = sign;
        else {
            int shift = 0;
            while (!(mantissa & 1024)) { mantissa <<= 1; ++shift; }
            bits = sign | uint32_t(113 - shift) << 23 | (mantissa & 1023) << 13;
        }
    } else {
        bits = sign | (exp == 31 ? 255 : exp + 112) << 23 | mantissa << 13;
    }
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

using Pixel = std::array<float, 4>;
using Image = std::vector<Pixel>;

gpu::DxrSettings TestSettings() {
    gpu::DxrSettings settings;
    settings.ao_radius = 3;
    settings.ao_strength = 0.8f;
    settings.shadow_distance = settings.reflection_distance = 10;
    settings.shadow_strength = 0.5f;
    settings.reflection_strength = 1;
    settings.light_direction[0] = 0.6f;
    settings.light_direction[1] = 0;
    settings.light_direction[2] = -0.8f;
    settings.sun_color[0] = settings.sun_color[1] = settings.sun_color[2] = 1;
    settings.sun_angular_radius = 0;
    settings.shadow_samples = 1;
    return settings;
}

class Fixture {
public:
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> vertices, counter, depth, color, alpha, reactive, reactive_output;
    uint32_t capture_stride = 16;
    bool glass_scene = false;
    std::array<float, 2> jitter{};
    std::array<float, 3> fog_color{};
    std::array<float, 4> viewport{0, 0, kSize, kSize};
    ComPtr<ID3D12DescriptorHeap> dsv, rtv;
    HANDLE completed = nullptr;
    uint64_t serial = 0;
    uint32_t vertex_count = 0;
    gpu::DxrEffects effects;

    ~Fixture() { if (completed) CloseHandle(completed); }

    bool Initialize() {
        ComPtr<IDXGIFactory6> factory;
        Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        ComPtr<IDXGIAdapter1> adapter;
        Check(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                 IID_PPV_ARGS(&adapter)), "EnumAdapterByGpuPreference");
        Check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "D3D12CreateDevice");
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 support{};
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &support, sizeof(support))) ||
            support.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) {
            std::puts("SKIP: DXR 1.1 is not available");
            return false;
        }
        D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_5};
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) ||
            model.HighestShaderModel < D3D_SHADER_MODEL_6_5) {
            std::puts("SKIP: shader model 6.5 is not available");
            return false;
        }
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        Check(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)), "CreateCommandQueue");
        Check(device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
        Check(device->CreateCommandList(0, q.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "CreateCommandList");
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
        completed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Require(completed != nullptr, "CreateEventW failed");
        Require(effects.Initialize(device.Get(), {kDxrConvertVertices, sizeof(kDxrConvertVertices)},
                                  {kDxrTraceEffects, sizeof(kDxrTraceEffects)},
                                  {kDxrCompositeEffects, sizeof(kDxrCompositeEffects)},
                                  {kDxrResolveVolume, sizeof(kDxrResolveVolume)},
                                  {kDxrTraceVolume, sizeof(kDxrTraceVolume)}), "DXR initialization failed");
        Scene();
        Submit();
        return true;
    }

    ComPtr<ID3D12Resource> Buffer(uint64_t bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES hp{heap};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> resource;
        Check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                               IID_PPV_ARGS(&resource)), "Create buffer");
        return resource;
    }

    void Barrier(ID3D12Resource* resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &barrier);
    }

    void Submit() {
        Check(list->Close(), "Close list");
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        Check(queue->Signal(fence.Get(), ++serial), "Signal fence");
        Check(fence->SetEventOnCompletion(serial, completed), "SetEventOnCompletion");
        Require(WaitForSingleObject(completed, 30000) == WAIT_OBJECT_0, "GPU completion timed out");
        Check(device->GetDeviceRemovedReason(), "GPU work");
    }

    void Begin() {
        Check(allocator->Reset(), "Reset allocator");
        Check(list->Reset(allocator.Get(), nullptr), "Reset list");
    }

    void Scene() {
        std::vector<Pixel> clip;
        auto vertex = [&](float x, float y, float z) { clip.push_back({x, y, Depth(z) * z, z}); };
        auto quad = [&](float x0, float y0, float x1, float y1, float z) {
            vertex(x0, y0, z); vertex(x1, y0, z); vertex(x0, y1, z);
            vertex(x0, y1, z); vertex(x1, y0, z); vertex(x1, y1, z);
        };
        quad(-5, -5, 5, 5, 5);
        quad(1.5f, -1, 3, 1, 4);
        counter = Buffer(8, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        Geometry(clip);

        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = desc.Height = kSize;
        desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R24G8_TYPELESS;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        Check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&depth)), "Create depth");
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        Check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&color)), "Create color");
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hd.NumDescriptors = 1;
        Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsv)), "Create DSV heap");
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        Check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv)), "Create RTV heap");
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth.Get(), &dv, dsv->GetCPUDescriptorHandleForHeapStart());
        device->CreateRenderTargetView(color.Get(), nullptr, rtv->GetCPUDescriptorHandleForHeapStart());
        auto dh = dsv->GetCPUDescriptorHandleForHeapStart();
        list->ClearDepthStencilView(dh, D3D12_CLEAR_FLAGS(D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL), Depth(5), 0x40, 0, nullptr);
        list->ClearDepthStencilView(dh, D3D12_CLEAR_FLAGS(D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL), Depth(4), 0, 1, &kBlockerRect);
        auto rh = rtv->GetCPUDescriptorHandleForHeapStart();
        list->ClearRenderTargetView(rh, kBackground, 0, nullptr);
        list->ClearRenderTargetView(rh, kOccluder, 1, &kBlockerRect);
        // One-pixel detail must survive half-resolution ray tracing. Only effect
        // factors may be upsampled, never the underlying scene color.
        for (int y = 8; y < 16; ++y) for (int x = 8; x < 16; ++x) {
            if ((x + y) & 1) {
                D3D12_RECT pixel{x, y, x + 1, y + 1};
                list->ClearRenderTargetView(rh, kDetail, 1, &pixel);
            }
        }
        Barrier(depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Barrier(color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    void Geometry(const std::vector<Pixel>& clip) {
        capture_stride = 16;
        glass_scene = false;
        alpha.Reset();
        vertex_count = uint32_t(clip.size());
        vertices = Buffer(clip.size() * sizeof(Pixel), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped;
        Check(vertices->Map(0, nullptr, &mapped), "Map vertices");
        std::memcpy(mapped, clip.data(), clip.size() * sizeof(Pixel));
        vertices->Unmap(0, nullptr);
        SetCapturedBytes(clip.size() * sizeof(Pixel));
    }

    // A side wall at x=2 has a real geometric opening. Center camera rays see
    // sunlight through it between z=2 and z=3; rays above it remain in shadow.
    void DepthPatch(float z, const D3D12_RECT& rect) {
        Begin();
        Barrier(depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        list->ClearDepthStencilView(dsv->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_DEPTH,
                                   Depth(z), 0, 1, &rect);
        Barrier(depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Submit();
    }

    void WindowGeometry(bool open, float gap_start = 2, float gap_end = 3) {
        std::vector<Pixel> clip;
        auto vertex = [&](float x, float y, float z) { clip.push_back({x, y, Depth(z) * z, z}); };
        vertex(-5, -5, 5); vertex(5, -5, 5); vertex(-5, 5, 5);
        vertex(-5, 5, 5); vertex(5, -5, 5); vertex(5, 5, 5);
        auto wall = [&](float y0, float z0, float y1, float z1) {
            vertex(2, y0, z0); vertex(2, y1, z0); vertex(2, y0, z1);
            vertex(2, y0, z1); vertex(2, y1, z0); vertex(2, y1, z1);
        };
        // Extend behind the camera: starting at z=.001 leaves a real light gap
        // that full-cell stochastic samples can hit before the wall begins.
        if (open) {
            wall(-10, -1.0f, -0.5f, 8);
            wall(0.5f, -1.0f, 10, 8);
            wall(-0.5f, -1.0f, 0.5f, gap_start);
            wall(-0.5f, gap_end, 0.5f, 8);
        } else {
            wall(-10, -1.0f, 10, 8);
        }
        Geometry(clip);
        Begin();
        Barrier(depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        Barrier(color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ClearDepthStencilView(dsv->GetCPUDescriptorHandleForHeapStart(),
            D3D12_CLEAR_FLAGS(D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL), Depth(5), 0x40, 0, nullptr);
        list->ClearRenderTargetView(rtv->GetCPUDescriptorHandleForHeapStart(), kBackground, 0, nullptr);
        Barrier(depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Barrier(color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Submit();
    }

    void AlphaWall(int mode) {
        WindowGeometry(false);
        std::vector<Pixel> packed(vertex_count * 2);
        void* mapped;
        Check(vertices->Map(0, nullptr, &mapped), "Map source geometry");
        for (uint32_t i = 0; i < vertex_count; ++i) {
            packed[2 * i] = static_cast<Pixel*>(mapped)[i];
            packed[2 * i + 1] = {packed[2 * i][3] / 8, (packed[2 * i][1] + 10) / 20,
                                      i < 6 ? -1.0f : 0.0f, 1};
        }
        vertices->Unmap(0, nullptr);
        vertices = Buffer(packed.size() * sizeof(Pixel), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        Check(vertices->Map(0, nullptr, &mapped), "Map alpha geometry");
        std::memcpy(mapped, packed.data(), packed.size() * sizeof(Pixel));
        vertices->Unmap(0, nullptr);
        capture_stride = 32;
        SetCapturedBytes(packed.size() * sizeof(Pixel));
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = desc.Height = 64;
        desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        Check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&alpha)), "Create alpha texture");
        auto upload = Buffer(64 * 256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        Check(upload->Map(0, nullptr, &mapped), "Map alpha texture");
        for (unsigned y = 0; y < 64; ++y) for (unsigned x = 0; x < 64; ++x) {
            bool hole = x >= 16 && x < 24 && y >= 30 && y < 34;
            bool solid = mode == 1 || (mode == 2 && !hole);
            static_cast<uint32_t*>(mapped)[y * 64 + x] = solid ? 0xffffffff : 0x00ffffff;
        }
        upload->Unmap(0, nullptr);
        Begin();
        D3D12_TEXTURE_COPY_LOCATION source{}, dest{};
        source.pResource = upload.Get(); source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, 1, 256};
        dest.pResource = alpha.Get(); dest.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&dest, 0, 0, 0, &source, nullptr);
        Barrier(alpha.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Submit();
    }

    void SetCapturedBytes(uint64_t bytes) {
        void* mapped;
        Check(counter->Map(0, nullptr, &mapped), "Map capture counter");
        std::memcpy(mapped, &bytes, sizeof(bytes));
        counter->Unmap(0, nullptr);
    }

    void MaterialGeometry() {
        Begin();
        Scene();
        Submit();
        // The reflected green wall is behind the camera. Screen radiance cannot
        // sample it; the visible color buffer deliberately contains other colors.
        std::vector<Pixel> packed(vertex_count * 3);
        void* mapped;
        Check(vertices->Map(0,nullptr,&mapped), "Map material source");
        for (uint32_t i=0;i<vertex_count;++i) {
            packed[i*3]=static_cast<Pixel*>(mapped)[i];
            packed[i*3+1]={0.5f,0.5f,0,1};
            packed[i*3+2]={0.2f,0.8f,0.1f,1};
        }
        vertices->Unmap(0,nullptr);
        const float xy[6][2]={{-20,-20},{20,-20},{-20,20},{-20,20},{20,-20},{20,20}};
        for(uint32_t i=0;i<6;++i) packed[(i+6)*3]={xy[i][0],xy[i][1],Depth(-2)*-2,-2};
        vertices=Buffer(packed.size()*sizeof(Pixel),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        Check(vertices->Map(0,nullptr,&mapped), "Map material geometry");
        std::memcpy(mapped,packed.data(),packed.size()*sizeof(Pixel));vertices->Unmap(0,nullptr);
        capture_stride=48;SetCapturedBytes(packed.size()*sizeof(Pixel));
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;desc.Width=desc.Height=1;
        desc.DepthOrArraySize=desc.MipLevels=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        Check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&alpha)),"Create material texture");
        auto upload=Buffer(256,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        Check(upload->Map(0,nullptr,&mapped),"Map material texel");
        const uint8_t texel[4]={255,128,255,255};std::memcpy(mapped,texel,4);upload->Unmap(0,nullptr);
        Begin();
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=alpha.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=upload.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint={DXGI_FORMAT_R8G8B8A8_UNORM,1,1,1,256};
        list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        Barrier(alpha.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);Submit();
    }

    void GlassGeometry() {
        MaterialGeometry();
        std::vector<Pixel> packed((vertex_count+6)*3);
        void* mapped;Check(vertices->Map(0,nullptr,&mapped),"Read material geometry");
        std::memcpy(packed.data(),mapped,vertex_count*48);vertices->Unmap(0,nullptr);
        const float xy[6][2]={{-1,-1},{1,-1},{-1,1},{-1,1},{1,-1},{1,1}};
        for(unsigned i=0;i<6;++i){
            unsigned at=(vertex_count+i)*3;
            packed[at]={xy[i][0],xy[i][1],Depth(2)*2,2};
            packed[at+1]={0.5f,0.5f,0,1};packed[at+2]={0,0,0,0.5f};
        }
        vertex_count+=6;
        vertices=Buffer(packed.size()*16,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        Check(vertices->Map(0,nullptr,&mapped),"Upload glass geometry");
        std::memcpy(mapped,packed.data(),packed.size()*16);vertices->Unmap(0,nullptr);SetCapturedBytes(packed.size()*16);
        glass_scene=true;
        Begin();Barrier(depth.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_DEPTH_WRITE);
        list->ClearDepthStencilView(dsv->GetCPUDescriptorHandleForHeapStart(),D3D12_CLEAR_FLAG_STENCIL,0,0,0,nullptr);
        Barrier(depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);Submit();
    }

    void ClearScreenColor(const float rgba[4]) {
        Begin();Barrier(color.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ClearRenderTargetView(rtv->GetCPUDescriptorHandleForHeapStart(),rgba,0,nullptr);
        Barrier(color.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);Submit();
    }

    void GlassBackdrop(float z, uint8_t stencil) {
        Begin();
        Barrier(depth.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_DEPTH_WRITE);
        list->ClearDepthStencilView(dsv->GetCPUDescriptorHandleForHeapStart(),
            D3D12_CLEAR_FLAGS(D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL),Depth(z),stencil,0,nullptr);
        Barrier(depth.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Submit();
    }

    void LightmappedGlassGeometry(bool missing = false) {
        GlassGeometry();
        std::vector<Pixel> packed(vertex_count * 4);
        void* mapped;
        Check(vertices->Map(0,nullptr,&mapped), "Read lightmap test geometry");
        for (unsigned i=0;i<vertex_count;++i) {
            for (unsigned j=0;j<3;++j) packed[i*4+j]=static_cast<Pixel*>(mapped)[i*3+j];
            packed[i*4+3]={0,0,-1,0};
            if (i>=6 && i<12) {
                packed[i*4+1][2]=-1; // White untextured base; vertex color must not tint the lightmap.
                packed[i*4+3]={.5f,.5f,missing ? -2.f : 0.f,1};
            }
        }
        vertices->Unmap(0,nullptr);
        vertices=Buffer(packed.size()*sizeof(Pixel),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        Check(vertices->Map(0,nullptr,&mapped), "Upload lightmap test geometry");
        std::memcpy(mapped,packed.data(),packed.size()*sizeof(Pixel));
        vertices->Unmap(0,nullptr);
        capture_stride=64;SetCapturedBytes(packed.size()*sizeof(Pixel));
    }

    void MetalGeometry(float weight, float fog) {
        LightmappedGlassGeometry();
        glass_scene=false;vertex_count=12;SetCapturedBytes(vertex_count*64);
        void* mapped;Check(vertices->Map(0,nullptr,&mapped), "Map metal receiver");
        for (unsigned i=0;i<6;++i) {
            auto* v=static_cast<Pixel*>(mapped)+i*4;
            v[1][2]=-1;
            v[2]={0,0,fog,weight};
            v[3]={.5f,.5f,0,2};
        }
        vertices->Unmap(0,nullptr);
        GlassBackdrop(5,0x50);
    }

    void MetalMipGeometry() {
        MetalGeometry(.25f,1.f);
        void* mapped;Check(vertices->Map(0,nullptr,&mapped), "Map metal mip coordinates");
        for(unsigned i=0;i<6;++i) {
            auto* v=static_cast<Pixel*>(mapped)+i*4;
            v[1]={.5f,.5f,0,1};
            v[3]={v[0][0]*16,v[0][1]*16,0,2};
        }
        vertices->Unmap(0,nullptr);
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        auto desc=alpha->GetDesc();desc.Width=desc.Height=4;desc.MipLevels=3;
        alpha.Reset();
        Check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&alpha)), "Create metal mip texture");
        auto upload=Buffer(2048,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        Check(upload->Map(0,nullptr,&mapped), "Map metal mip colors");
        const uint8_t colors[3][4]={{255,128,255,255},{0,255,0,255},{0,0,255,255}};
        const unsigned offsets[3]={0,1024,1536};
        for(unsigned mip=0;mip<3;++mip) for(unsigned y=0;y<(4u>>mip);++y) for(unsigned x=0;x<(4u>>mip);++x)
            std::memcpy(static_cast<uint8_t*>(mapped)+offsets[mip]+y*256+x*4,colors[mip],4);
        upload->Unmap(0,nullptr);
        Begin();
        for(unsigned mip=0;mip<3;++mip) {
            D3D12_TEXTURE_COPY_LOCATION dst{},src{};
            dst.pResource=alpha.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;dst.SubresourceIndex=mip;
            src.pResource=upload.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.PlacedFootprint.Offset=offsets[mip];src.PlacedFootprint.Footprint={DXGI_FORMAT_R8G8B8A8_UNORM,4u>>mip,4u>>mip,1,256};
            list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        }
        Barrier(alpha.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);Submit();
    }

    void ReflectedMipGeometry(float wall_z, bool lightmapped) {
        MetalMipGeometry();
        auto mip_texture = alpha;
        LightmappedGlassGeometry();
        alpha = mip_texture;
        void* mapped;
        Check(vertices->Map(0,nullptr,&mapped), "Map reflected mip geometry");
        for(unsigned i=6;i<12;++i) {
            auto* v=static_cast<Pixel*>(mapped)+i*4;
            v[0][2]=Depth(wall_z)*wall_z; v[0][3]=wall_z;
            v[1]={lightmapped ? .5f : v[0][0]*.5f, lightmapped ? .5f : v[0][1]*.5f,0,1};
            v[2]={1,1,1,1};
            v[3]=lightmapped ? Pixel{v[0][0]*.5f,v[0][1]*.5f,0,1} : Pixel{0,0,-1,0};
        }
        vertices->Unmap(0,nullptr);
    }

    void ReactiveMask(uint8_t value) {
        reactive.Reset(); reactive_output.Reset();
        auto desc=alpha->GetDesc();desc.Width=desc.Height=kSize;desc.MipLevels=1;
        desc.Format=DXGI_FORMAT_R8_UNORM;desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        Check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&reactive)), "Create reactive input");
        Check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&reactive_output)), "Create reactive output");
        auto upload=Buffer(kSize*256,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        void* mapped;Check(upload->Map(0,nullptr,&mapped), "Map reactive seed");
        std::memset(mapped,value,kSize*256);upload->Unmap(0,nullptr);
        Begin();
        D3D12_TEXTURE_COPY_LOCATION dst{},src{};dst.pResource=reactive.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource=upload.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Footprint={DXGI_FORMAT_R8_UNORM,kSize,kSize,1,256};
        list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        Barrier(reactive.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);Submit();
    }

    std::vector<uint8_t> ReadReactive() {
        auto readback=Buffer(kSize*256,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
        Begin();Barrier(reactive_output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dst{},src{};src.pResource=reactive_output.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource=readback.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Footprint={DXGI_FORMAT_R8_UNORM,kSize,kSize,1,256};
        list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        Barrier(reactive_output.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);Submit();
        void* mapped;Check(readback->Map(0,nullptr,&mapped), "Read reactive output");
        std::vector<uint8_t> result(kSize*kSize);
        for(unsigned y=0;y<kSize;++y) std::memcpy(result.data()+y*kSize,static_cast<uint8_t*>(mapped)+y*256,kSize);
        readback->Unmap(0,nullptr);return result;
    }

    void MissingReflectionMaterial() {
        void* mapped;
        Check(vertices->Map(0,nullptr,&mapped),"Map reflection material IDs");
        for(unsigned i=6;i<12;++i) static_cast<Pixel*>(mapped)[i*3+1][2]=-2;
        vertices->Unmap(0,nullptr);
    }

    void TestRegionStencil(uint8_t stencil) {
        Begin();
        Barrier(depth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        D3D12_RECT region{39, 28, 43, 36};
        list->ClearDepthStencilView(dsv->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_STENCIL,
                                    0, stencil, 1, &region);
        Barrier(depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Submit();
    }

    Image Render(bool ao, bool shadows, bool reflections, uint32_t downsample,
                 const gpu::DxrSettings* custom = nullptr) {
        Begin();
        gpu::DxrFrame frame;
        frame.frame_number = serial;
        frame.clip_vertices = vertices.Get();
        frame.capture_count = counter.Get();
        frame.vertex_count = vertex_count;
        frame.capture_stride = capture_stride;
        if (alpha) {
            frame.alpha_count = 1;
            frame.geometry_ranges = glass_scene ? std::vector<gpu::DxrGeometryRange>{{0,6,false},{6,6,true},{12,6,false,true}} :
                std::vector<gpu::DxrGeometryRange>{{0,6,false},{6,vertex_count-6,true}};
            frame.alpha_textures[0].resource = alpha.Get();
            auto& sv = frame.alpha_textures[0].view;
            sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sv.Texture2D.MipLevels = alpha->GetDesc().MipLevels;
        }
        frame.depth = depth.Get();
        frame.color = color.Get();
        frame.reactive = reactive.Get(); frame.reactive_output = reactive_output.Get();
        frame.color_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        frame.width = frame.height = kSize;
        frame.projection[0] = frame.projection[1] = 1;
        frame.projection[4] = kZNumerator;
        frame.projection[5] = kZOffset;
        std::copy(viewport.begin(), viewport.end(), frame.viewport);
        std::copy(jitter.begin(), jitter.end(), frame.jitter);
        std::copy(fog_color.begin(), fog_color.end(), frame.fog_color);
        auto& settings = frame.settings;
        settings = custom ? *custom : TestSettings();
        settings.ambient_occlusion = ao;
        settings.shadows = shadows;
        settings.reflections = reflections;
        settings.downsample = downsample;
        if (!custom) settings.samples = downsample == 1 ? 8 : 4;
        ID3D12Resource* output = effects.Render(list.Get(), frame);
        Require(output != nullptr, "DXR Render returned no output");
        D3D12_RESOURCE_DESC desc = output->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
        uint64_t bytes;
        device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
        auto readback = Buffer(bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        Barrier(output, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = readback.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = footprint;
        src.pResource = output;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        Barrier(output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Submit();
        D3D12_RANGE range{0, static_cast<SIZE_T>(bytes)};
        void* mapped;
        Check(readback->Map(0, &range, &mapped), "Map readback");
        Image image(kSize * kSize);
        for (uint32_t y = 0; y < kSize; ++y) {
            auto row = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped) + footprint.Offset +
                                                       uint64_t(y) * footprint.Footprint.RowPitch);
            for (uint32_t x = 0; x < kSize; ++x)
                for (uint32_t c = 0; c < 4; ++c) image[y * kSize + x][c] = Half(row[x * 4 + c]);
        }
        readback->Unmap(0, nullptr);
        for (const auto& pixel : image) for (float channel : pixel)
            Require(std::isfinite(channel) && channel >= 0 && channel <= 1.001f, "Invalid output color");
        return image;
    }
};

float Mean(const Image& image, int channel) {
    float value = 0;
    for (uint32_t y = 28; y < 36; ++y)
        for (uint32_t x = 39; x < 43; ++x) value += image[y * kSize + x][channel];
    return value / 32;
}

float RegionMean(const Image& image, int channel, int x0, int y0, int x1, int y1) {
    float value = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) value += image[y * kSize + x][channel];
    return value / ((x1 - x0) * (y1 - y0));
}

uint32_t PenumbraPixels(const Image& image) {
    uint32_t count = 0;
    for (uint32_t y = 20; y < 44; ++y) for (uint32_t x = 30; x < 44; ++x) {
        float visibility = image[y * kSize + x][0] / kBackground[0];
        count += visibility > 0.52f && visibility < 0.98f;
    }
    return count;
}

void CheckDetail(const Image& image) {
    for (uint32_t y = 8; y < 16; ++y) for (uint32_t x = 8; x < 16; ++x) {
        const float* expected = ((x + y) & 1) ? kDetail : kBackground;
        for (int channel = 0; channel < 4; ++channel)
            Require(std::fabs(image[y * kSize + x][channel] - expected[channel]) < 0.003f,
                    "Ray-tracing resolution blurred original scene detail");
    }
}

}  // namespace

int main() {
    try {
        Fixture fixture;
        if (!fixture.Initialize()) return 77;
        for (uint32_t scale : {1u, 2u}) {
            fixture.SetCapturedBytes(0);
            Image baseline = fixture.Render(true, true, true, scale);
            Require(std::fabs(Mean(baseline, 0) - kBackground[0]) < 0.003f, "Empty geometry changes scene color");
            CheckDetail(baseline);
            fixture.SetCapturedBytes(12 * sizeof(Pixel));
            std::array<Image, 8> images;
            for (uint32_t mask = 1; mask < 8; ++mask) {
                images[mask] = fixture.Render(mask & 1, mask & 2, mask & 4, scale);
                CheckDetail(images[mask]);
            }
            gpu::DxrSettings ao_settings = TestSettings();
            ao_settings.samples = 16;
            Image reference_ao = fixture.Render(true, false, false, scale, &ao_settings);
            float errors[2] = {};
            for (int preset = 0; preset < 2; ++preset) {
                ao_settings.samples = preset == 0 ? 2 : 4;
                Image sampled = fixture.Render(true, false, false, scale, &ao_settings);
                for (uint32_t y = 20; y < 44; ++y) for (uint32_t x = 36; x < 48; ++x) {
                    float delta = sampled[y * kSize + x][0] - reference_ao[y * kSize + x][0];
                    errors[preset] += delta * delta;
                }
            }
            std::printf("Scale 1/%u AO squared error: 2 rays %.6f, 4 rays %.6f\n", scale, errors[0], errors[1]);
            Require(errors[1] < errors[0], "Four-ray AO did not improve agreement with the 16-ray reference");
            float base = Mean(baseline, 0), ao_red = Mean(images[1], 0), shadow_red = Mean(images[2], 0);
            float reflected_red = Mean(images[4], 0), combined_red = Mean(images[7], 0);
            std::printf("Scale 1/%u ROI red: baseline %.5f, AO %.5f, shadows %.5f, reflections %.5f, combined %.5f\n",
                        scale, base, ao_red, shadow_red, reflected_red, combined_red);
            Require(ao_red < base - 0.001f, "AO rays did not detect the occluder");
            Require(shadow_red < base - 0.05f, "Shadow rays did not detect the occluder");
            Require(reflected_red > base + 0.015f, "Reflection rays did not return red occluder radiance");
            Require(Mean(images[4], 2) < Mean(baseline, 2) - 0.015f, "Reflection did not replace background blue");
            Require(Mean(images[3], 0) < shadow_red - 0.001f, "AO + shadows did not combine");
            Require(Mean(images[5], 0) < reflected_red - 0.001f, "AO + reflections did not combine");
            Require(Mean(images[6], 0) < reflected_red - 0.05f && Mean(images[6], 0) > shadow_red + 0.01f,
                    "Shadows + reflections did not combine");
            Require(combined_red < Mean(images[6], 0) - 0.001f && combined_red > shadow_red + 0.01f,
                    "Combined pass did not apply all three effects");
            fixture.TestRegionStencil(0xc0);
            Image excluded = fixture.Render(true, true, true, scale);
            for (int channel = 0; channel < 4; ++channel)
                Require(std::fabs(Mean(excluded, channel) - Mean(baseline, channel)) < 0.003f,
                        "Stencil-excluded pixels were modified");
            fixture.TestRegionStencil(0x40);
            fixture.TestRegionStencil(0);
            Image matte = fixture.Render(false, false, true, scale);
            for (uint32_t y = 28; y < 36; ++y) for (uint32_t x = 39; x < 43; ++x)
                for (int channel = 0; channel < 4; ++channel)
                    Require(std::fabs(matte[y * kSize + x][channel] - baseline[y * kSize + x][channel]) < 0.003f,
                            "Reflection leaked across a material boundary onto matte pixels");
            gpu::DxrSettings gi = TestSettings();
            gi.global_illumination = true;
            gi.gi_samples = 8;
            gi.gi_distance = 10;
            gi.gi_strength = 1;
            Image indirect = fixture.Render(false, false, false, scale, &gi);
            gi.gi_samples = 1;
            Image single_gi = fixture.Render(false, false, false, scale, &gi);
            double error = 0;
            for (int y = 20; y < 44; ++y) for (int x = 32; x < 44; ++x) {
                double difference = single_gi[y * 64 + x][0] - indirect[y * 64 + x][0];
                error += difference * difference;
            }
            std::printf("Scale 1/%u one-ray GI RMS against 8-ray reference: %.6f\n", scale, std::sqrt(error / 288));
            gi.gi_samples = 8;
            float bounce_red = Mean(indirect, 0) - Mean(baseline, 0);
            float bounce_green = Mean(indirect, 1) - Mean(baseline, 1);
            std::printf("Scale 1/%u diffuse bounce: red %.5f, green %.5f\n", scale, bounce_red, bounce_green);
            Require(bounce_red > 0.001f && bounce_red > bounce_green + 0.001f,
                    "Diffuse GI did not collect red radiance on matte geometry");
            gi.debug_view = 5;
            fixture.TestRegionStencil(0x80);
            Image excluded_gi = fixture.Render(false, false, false, scale, &gi);
            Require(std::fabs(Mean(excluded_gi, 0)) < 0.0001f,
                    "GI diagnostic retained scene color on excluded surfaces");
            fixture.TestRegionStencil(0);
            gi.debug_view = 0;
            fixture.SetCapturedBytes(0);
            Image empty_gi = fixture.Render(false, false, false, scale, &gi);
            Require(std::fabs(Mean(empty_gi, 0) - Mean(baseline, 0)) < 0.003f,
                    "GI adds radiance without a geometric hit");
            fixture.SetCapturedBytes(12 * sizeof(Pixel));
            gpu::DxrSettings debug = TestSettings();
            debug.debug_view = 9;
            Image matte_mask = fixture.Render(false, false, false, scale, &debug);
            Require(std::fabs(Mean(matte_mask, 0) - Mean(matte_mask, 1)) < 0.001f, "Material debug view marks matte geometry reflective");
            fixture.TestRegionStencil(0x40);
            Image reflective_mask = fixture.Render(false, false, false, scale, &debug);
            Require(Mean(reflective_mask, 1) > 0.99f && Mean(reflective_mask, 0) < 0.01f, "Material debug view omits reflective geometry");
            for (uint32_t view : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u}) {
                debug.debug_view = view;
                debug.gi_samples = 8;
                Image diagnostic = fixture.Render(false, false, false, scale, &debug);
                if (view == 5)
                    Require(Mean(diagnostic, 0) > Mean(diagnostic, 1) + 0.001f,
                            "GI debug-only view did not trace red indirect light");
                if (view == 8)
                    Require(Mean(diagnostic, 0) > 0.01f, "Ray-distance debug-only view contains no ray hits");
                if (view == 6)
                    Require(std::fabs(Mean(diagnostic, 0) - 0.5f) < 0.02f && Mean(diagnostic, 2) < 0.02f,
                            "Normal debug view does not match the front-facing plane");
                if (view == 7)
                    Require(Mean(diagnostic, 0) > 0.55f && Mean(diagnostic, 2) < 0.1f,
                            "Reflection direction debug view does not match the reflected camera ray");
            }
        }
        {
            gpu::DxrSettings debug = TestSettings(); debug.debug_view = 7;
            fixture.jitter = {0.375f, -0.25f};
            for (uint32_t scale : {1u, 2u}) {
                Image shifted = fixture.Render(false, false, false, scale, &debug);
                float x = 2 * (40.5f - fixture.jitter[0]) / kSize - 1;
                float y = 1 - 2 * (32.5f - fixture.jitter[1]) / kSize;
                float length = std::sqrt(x*x + y*y + 1);
                const auto& pixel = shifted[32*kSize + 40];
                Require(std::fabs(pixel[0] - (0.5f + 0.5f*x/length)) < 0.0008f &&
                        std::fabs(pixel[1] - (0.5f + 0.5f*y/length)) < 0.0008f &&
                        std::fabs(pixel[2] - (0.5f - 0.5f/length)) < 0.0008f,
                        "Reflection ray does not remove raster jitter");
            }
            fixture.jitter = {};
        }
        Image base = fixture.Render(false, false, false, 1);
        gpu::DxrSettings light = TestSettings();
        Image hard = fixture.Render(false, true, false, 1, &light);
        light.sun_angular_radius = 0.25f;
        light.shadow_samples = 32;
        Image soft = fixture.Render(false, true, false, 1, &light);
        uint32_t hard_partial = PenumbraPixels(hard), soft_partial = PenumbraPixels(soft);
        std::printf("Shadow penumbra pixels: point sun %u, area sun %u\n", hard_partial, soft_partial);
        Require(soft_partial > hard_partial + 4, "Area sun did not produce a wider penumbra");
        light.sun_angular_radius = 0;
        light.sun_color[0] = 1;
        light.sun_color[1] = 0.85f;
        light.sun_color[2] = 0.6f;
        Image warm_shadow = fixture.Render(false, true, false, 1, &light);
        float red_loss = 1 - Mean(warm_shadow, 0) / Mean(base, 0);
        float green_loss = 1 - Mean(warm_shadow, 1) / Mean(base, 1);
        float blue_loss = 1 - Mean(warm_shadow, 2) / Mean(base, 2);
        std::printf("Warm shadow channel loss: red %.5f, green %.5f, blue %.5f\n", red_loss, green_loss, blue_loss);
        Require(red_loss > green_loss + 0.03f && green_loss > blue_loss + 0.03f,
                "Warm sunlight did not produce cooler shadow tint");

        // Short rays use fewer visibility samples. Unoccluded scattering must
        // keep the same energy instead of changing brightness with the budget.
        fixture.SetCapturedBytes(0);
        gpu::DxrSettings clear_air = TestSettings();
        clear_air.volumetrics = true;
        clear_air.volume_density = 0.2f;
        clear_air.volume_intensity = 0.5f;
        clear_air.volume_distance = 30;
        for (uint32_t scale : {1u, 2u}) {
            clear_air.volume_steps = 2;
            Image coarse = fixture.Render(false, false, false, scale, &clear_air);
            clear_air.volume_steps = 32;
            Image fine = fixture.Render(false, false, false, scale, &clear_air);
            float max_difference = 0;
            for (size_t pixel = 0; pixel < coarse.size(); ++pixel)
                for (int channel = 0; channel < 3; ++channel)
                    max_difference = std::max(max_difference, std::fabs(coarse[pixel][channel] - fine[pixel][channel]));
            std::printf("Scale 1/%u short-ray scattering budget error: %.6f\n", scale, max_difference);
            Require(max_difference < 0.001f, "Short-ray volume sampling changed unoccluded light energy");
            fixture.TestRegionStencil(0xc0);
            Image excluded = fixture.Render(false, false, false, scale, &clear_air);
            float mask_difference = 0;
            for (size_t pixel = 0; pixel < fine.size(); ++pixel)
                for (int channel = 0; channel < 3; ++channel)
                    mask_difference = std::max(mask_difference, std::fabs(fine[pixel][channel] - excluded[pixel][channel]));
            Require(mask_difference < 0.001f, "Surface exclusion punched holes in volumetric light");
            fixture.TestRegionStencil(0x40);
        }
        // A thin foreground surface can fall entirely between sparse volume
        // samples. Its air must not disappear when all coarse depths disagree.
        const D3D12_RECT full_depth{0, 0, 64, 64}, thin_depth{32, 32, 33, 33};
        clear_air.debug_view = 4;
        clear_air.volumetrics = false; // debug view must request its own resolve
        fixture.DepthPatch(1, full_depth);
        Image near_air = fixture.Render(false, false, false, 2, &clear_air);
        fixture.DepthPatch(5, full_depth);
        fixture.DepthPatch(1, thin_depth);
        Image thin_air = fixture.Render(false, false, false, 2, &clear_air);
        float thin_error = std::fabs(thin_air[32 * 64 + 32][0] - near_air[32 * 64 + 32][0]);
        std::printf("Thin-surface volumetric reconstruction error: %.6f\n", thin_error);
        Require(near_air[32 * 64 + 32][0] > 0.0001f && thin_error < 0.0002f,
                "Sparse volume reconstruction erased air in front of a thin surface");
        // Hundreds of unmatched pixels exercise queue packing across multiple
        // dispatch groups; a subsequent uniform frame must reset the work count.
        for (int y = 8; y < 56; y += 2)
            for (int x = 8; x < 56; x += 2)
                fixture.DepthPatch(1, D3D12_RECT{x, y, x + 1, y + 1});
        Image packed_air = fixture.Render(false, false, false, 2, &clear_air);
        float packed_error = 0;
        for (int y = 8; y < 56; y += 2)
            for (int x = 8; x < 56; x += 2)
                packed_error = std::max(packed_error, std::fabs(packed_air[y * 64 + x][0] - near_air[y * 64 + x][0]));
        std::printf("Packed volume work-list error: %.6f\n", packed_error);
        Require(packed_error < 0.0003f, "Compacted volume dispatch lost or duplicated work");
        fixture.DepthPatch(1, full_depth);
        Image empty_queue = fixture.Render(false, false, false, 2, &clear_air);
        for (size_t i = 0; i < near_air.size(); ++i)
            Require(std::fabs(empty_queue[i][0] - near_air[i][0]) < 0.0001f,
                    "Volume work-list retained pixels from a previous frame");
        fixture.DepthPatch(5, full_depth);
        fixture.DepthPatch(1, thin_depth);
        fixture.DepthPatch(9, full_depth);
        Image far_air = fixture.Render(false, false, false, 2, &clear_air);
        fixture.DepthPatch(5, full_depth);
        fixture.DepthPatch(9, thin_depth);
        Image far_gap = fixture.Render(false, false, false, 2, &clear_air);
        Require(std::fabs(far_gap[32 * 64 + 32][0] - far_air[32 * 64 + 32][0]) < 0.0003f,
                "Volume prefix was extrapolated beyond its captured endpoint");
        fixture.DepthPatch(1, thin_depth);
        // A clipped viewport can remove the coarse ray covering its edge.
        // All remaining prefixes stop short of this distant edge pixel.
        fixture.viewport = {2, 0, 62, 64};
        fixture.DepthPatch(5, full_depth);
        fixture.DepthPatch(9, D3D12_RECT{2, 32, 3, 33});
        Image viewport_gap = fixture.Render(false, false, false, 2, &clear_air);
        float vx = (2.5f - 2) / 62 * 2 - 1, vy = 1 - 32.5f / 64 * 2;
        float ray_length = std::sqrt(vx * vx + vy * vy + 1);
        float cosine = (0.6f * vx - 0.8f) / ray_length;
        float expected_edge = (1 - std::exp(-0.2f * 9 * ray_length)) * 0.5f * 0.84f /
                              (12.5663706f * std::pow(1.16f - 0.8f * cosine, 1.5f));
        Require(std::fabs(viewport_gap[32 * 64 + 2][0] - expected_edge) < 0.00005f,
                "Exact volume fallback failed at a clipped viewport edge");
        fixture.viewport = {0, 0, kSize, kSize};
        fixture.DepthPatch(5, full_depth);
        fixture.DepthPatch(1, thin_depth);
        clear_air.debug_view = 10;
        Image coverage = fixture.Render(false, false, false, 2, &clear_air);
        Require(coverage[32 * 64 + 32][0] > 0.99f && coverage[32 * 64 + 32][1] < 0.01f,
                "Coverage debug did not identify the unmatched thin surface");
        Require(coverage[20 * 64 + 20][1] > 0.99f && coverage[20 * 64 + 20][0] < 0.01f,
                "Coverage debug rejected the uniform background");
        fixture.DepthPatch(5, full_depth);
        fixture.SetCapturedBytes(12 * sizeof(Pixel));

        gpu::DxrSettings volume = TestSettings();
        volume.volumetrics = true;
        volume.volume_steps = 32;
        volume.volume_downsample = 2; // Quality surface rays with a separate half-resolution volume grid
        volume.volume_density = 0.2f;
        volume.volume_intensity = 4;
        volume.volume_distance = 8;
        volume.light_direction[0] = 1;
        volume.light_direction[1] = volume.light_direction[2] = 0;
        volume.sun_color[0] = 1;
        volume.sun_color[1] = 0.85f;
        volume.sun_color[2] = 0.6f;
        // With one march cell, the old middle-half offset never samples this
        // opening near the camera. Average a patch to test interval coverage,
        // without requiring any particular pixel's random sample to hit it.
        gpu::DxrSettings edge_volume = volume;
        edge_volume.volume_steps = 1;
        edge_volume.debug_view = 4;
        for (uint32_t scale : {1u, 2u}) {
            fixture.WindowGeometry(false);
            Image closed = fixture.Render(false, false, false, scale, &edge_volume);
            fixture.WindowGeometry(true, 0.01f, 0.8f);
            Image open = fixture.Render(false, false, false, scale, &edge_volume);
            float increase = 0;
            for (unsigned y = 24; y < 40; ++y) for (unsigned x = 24; x < 40; ++x)
                increase += open[y * kSize + x][0] - closed[y * kSize + x][0];
            increase /= 256;
            std::printf("Edge-cell volume opening (scale %u): %.6f\n", scale, increase);
            Require(increase > 0.002f, "Volume sampling missed a light gap near the march-cell edge");
        }
        // Keep descriptor counts fixed while the SO counter removes/restores a wall.
        // Conversion turns missing vertices into degenerates; refits must revive them.
        fixture.WindowGeometry(false);
        gpu::DxrSettings counter_volume = volume;
        counter_volume.debug_view = 4;
        for (unsigned cycle=0;cycle<3;++cycle) {
            fixture.SetCapturedBytes(12 * sizeof(Pixel));
            Image blocked = fixture.Render(false,false,false,1,&counter_volume);
            fixture.SetCapturedBytes(6 * sizeof(Pixel));
            Image revealed = fixture.Render(false,false,false,1,&counter_volume);
            fixture.SetCapturedBytes(12 * sizeof(Pixel));
            Image restored = fixture.Render(false,false,false,1,&counter_volume);
            float dark = RegionMean(blocked,0,28,28,36,36);
            float light = RegionMean(revealed,0,28,28,36,36);
            float dark_again = RegionMean(restored,0,28,28,36,36);
            Require(dark < .001f && light > .05f && dark_again < .001f,
                    "Changing captured count left stale degenerate/active geometry in the AS");
        }
        for (uint32_t scale : {1u, 2u}) {
            fixture.WindowGeometry(false);
            Image closed = fixture.Render(false, false, false, scale, &volume);
            if (scale == 2) {
                fixture.DepthPatch(1, thin_depth);
                gpu::DxrSettings isolated = volume;
                isolated.debug_view = 4;
                Image thin_closed = fixture.Render(false, false, false, scale, &isolated);
                Require(std::fabs(thin_closed[32 * 64 + 32][0]) < 0.0001f,
                        "Thin-surface volume fallback leaked through a closed wall");
            }
            fixture.WindowGeometry(true);
            Image unlit = fixture.Render(false, false, false, scale);
            Image open = fixture.Render(false, false, false, scale, &volume);
            if (scale == 2) {
                fixture.DepthPatch(1, thin_depth);
                gpu::DxrSettings isolated = volume;
                isolated.debug_view = 4;
                Image before_window = fixture.Render(false, false, false, scale, &isolated);
                Require(std::fabs(before_window[32 * 64 + 32][0]) < 0.0001f,
                        "Volume prefix included light beyond the foreground surface");
                fixture.DepthPatch(5, thin_depth);
            }
            auto center = [&](const Image& image, int channel) { return RegionMean(image, channel, 28, 28, 36, 36); };
            float red = center(open, 0) - center(unlit, 0);
            float green = center(open, 1) - center(unlit, 1);
            float blue = center(open, 2) - center(unlit, 2);
            float blocked = center(closed, 0) - center(unlit, 0);
            float above = RegionMean(open, 0, 28, 8, 36, 16) - RegionMean(unlit, 0, 28, 8, 36, 16);
            std::printf("Scale 1/%u window scattering: RGB %.5f %.5f %.5f, closed %.5f, above %.5f\n",
                        scale, red, green, blue, blocked, above);
            Require(red > 0.002f && red > blocked + 0.002f && red > above + 0.002f,
                    "Window opening did not control ray-traced light shafts");
            Require(std::fabs(blocked) < 0.003f, "Closed wall leaked volumetric sunlight");
            Require(red > green + 0.0002f && green > blue + 0.0002f, "Light shaft did not retain warm sunlight color");
            gpu::DxrSettings stronger = volume;
            const gpu::DxrSettings defaults;
            stronger.volume_density = defaults.volume_density;
            stronger.volume_intensity = defaults.volume_intensity;
            stronger.volume_distance = defaults.volume_distance;
            Image brighter = fixture.Render(false, false, false, scale, &stronger);
            gpu::DxrSettings previous = stronger;
            previous.volume_density = 0.035f;
            previous.volume_intensity = 1.1f;
            previous.volume_distance = 30;
            Image dim = fixture.Render(false, false, false, scale, &previous);
            float old_shaft = center(dim, 0) - center(unlit, 0);
            float new_shaft = center(brighter, 0) - center(unlit, 0);
            std::printf("Scale 1/%u default shaft brightness: %.5f -> %.5f\n", scale, old_shaft, new_shaft);
            Require(new_shaft > 0.001f && new_shaft < 0.1f,
                    "Volumetric defaults produced invisible or excessive scattering");
            fixture.WindowGeometry(false);
            Image brighter_closed = fixture.Render(false, false, false, scale, &stronger);
            Require(std::fabs(center(brighter_closed, 0) - center(unlit, 0)) < 0.003f,
                    "Stronger volumetrics leaked through the closed wall");
            fixture.WindowGeometry(true);
            stronger.volume_intensity = 0;
            Image no_volume = fixture.Render(false, false, false, scale, &stronger);
            Require(std::fabs(center(no_volume, 0) - center(unlit, 0)) < 0.001f,
                    "Zero brightness did not remove volumetric scattering");
            volume.global_illumination = true;
            fixture.Render(true, true, true, scale, &volume);  // all five effects must also produce finite output
            volume.global_illumination = false;
        }
        for (uint32_t scale : {1u, 2u}) {
            fixture.AlphaWall(true);
            Image opaque = fixture.Render(false, false, false, scale, &volume);
            fixture.AlphaWall(false);
            Image transparent = fixture.Render(false, false, false, scale, &volume);
            Image baseline = fixture.Render(false, false, false, scale);
            fixture.AlphaWall(2);
            Image cutout = fixture.Render(false, false, false, scale, &volume);
            float through_hole = RegionMean(cutout, 0, 28, 28, 36, 36) - RegionMean(baseline, 0, 28, 28, 36, 36);
            float blocked = RegionMean(opaque, 0, 28, 28, 36, 36) - RegionMean(baseline, 0, 28, 28, 36, 36);
            float passing = RegionMean(transparent, 0, 28, 28, 36, 36) - RegionMean(baseline, 0, 28, 28, 36, 36);
            std::printf("Scale 1/%u alpha wall scattering: opaque %.5f transparent %.5f\n", scale, blocked, passing);
            std::printf("Alpha-cutout hole scattering: %.5f\n", through_hole);
            Require(through_hole > blocked + 0.002f && through_hole < passing - 0.01f,
                    "Interpolated UVs did not preserve the hole in the alpha texture");
            Require(std::fabs(blocked) < 0.003f && passing > blocked + 0.02f,
                    "Ray hits ignored the foliage texture alpha");
        }
        fixture.MaterialGeometry();
        auto material_settings=TestSettings();
        material_settings.debug_view=3;
        for(uint32_t scale:{1u,2u}) {
            Image material=fixture.Render(false,false,true,scale,&material_settings);
            const float cyan[4]={0,1,1,1};fixture.ClearScreenColor(cyan);
            Image changed=fixture.Render(false,false,true,scale,&material_settings);
            float red=RegionMean(material,0,28,28,36,36), green=RegionMean(material,1,28,28,36,36);
            std::printf("Scale 1/%u off-screen material reflection: red %.5f green %.5f\n",scale,red,green);
            Require(std::fabs(red-0.2f)<0.01f && std::fabs(green-0.8f*128/255)<0.01f,
                    "Off-screen reflection did not use hit texture times vertex lighting");
            Require(std::fabs(RegionMean(changed,1,28,28,36,36)-green)<0.001f,
                    "Material reflection changed with unrelated screen color");
        }
        fixture.GlassGeometry();
        for(uint32_t scale:{1u,2u}) {
            Image baseline=fixture.Render(false,false,false,scale);
            Image glass=fixture.Render(false,false,true,scale);
            float green=RegionMean(glass,1,28,28,36,36);
            float expected=(RegionMean(baseline,1,28,28,36,36)+0.8f*128/255)*0.5f;
            printf("Scale 1/%u glass green %.5f expected %.5f\n",scale,green,expected);
            Require(std::fabs(green-expected)<0.005f,"Glass did not reflect from its own plane with authored opacity");
            Require(std::fabs(RegionMean(glass,0,2,2,8,8)-RegionMean(baseline,0,2,2,8,8))<0.001f,
                    "Glass reflection leaked beyond receiver geometry");
        }
        for(uint32_t scale:{1u,2u}) {
            fixture.GlassGeometry();
            Image glass=fixture.Render(false,false,true,scale);
            fixture.GlassBackdrop(5,0x80);
            Image foliage=fixture.Render(false,false,true,scale);
            Require(std::fabs(RegionMean(foliage,1,28,28,36,36)-RegionMean(glass,1,28,28,36,36))<0.001f,
                    "Excluded foliage behind glass suppressed its reflection");
            for(unsigned debug:{7u,8u,9u}) {
                gpu::DxrSettings settings=TestSettings();settings.debug_view=debug;
                Image view=fixture.Render(false,false,false,scale,&settings);
                float r=RegionMean(view,0,28,28,36,36),g=RegionMean(view,1,28,28,36,36),b=RegionMean(view,2,28,28,36,36);
                if(debug==7) Require(std::fabs(r-.5f)<.02f && std::fabs(g-.5f)<.02f && b<.02f,
                    "Glass reflection debug direction used the opaque background");
                if(debug==8) Require(r>.01f && std::fabs(r-g)<.001f && std::fabs(g-b)<.001f,
                    "Glass reflection debug distance did not report the hit");
                if(debug==9) Require(r<.001f && g>.99f && b>.99f,
                    "Glass material mask did not identify the pane");
                if(debug==7 || debug==8)
                    for(unsigned channel=0;channel<3;++channel)
                        Require(RegionMean(view,channel,2,2,8,8)<.001f,
                            "Reflection debug view includes scene color on excluded non-receivers");
            }
            fixture.GlassBackdrop(1.5f,0x80);
            Image foreground=fixture.Render(false,false,true,scale);
            Image foreground_base=fixture.Render(false,false,false,scale);
            Require(std::fabs(RegionMean(foreground,1,28,28,36,36)-RegionMean(foreground_base,1,28,28,36,36))<.001f,
                    "Glass reflection leaked over nearer excluded geometry");
            fixture.GlassBackdrop(5,0);
            fixture.MissingReflectionMaterial();
            Image missing=fixture.Render(false,false,true,scale);
            Image missing_base=fixture.Render(false,false,false,scale);
            Require(std::fabs(RegionMean(missing,1,28,28,36,36)-RegionMean(missing_base,1,28,28,36,36)*.5f)<.001f,
                    "Missing wall material leaked the environment fallback through a ray hit");
        }
        for (uint32_t scale : {1u, 2u}) {
            fixture.GlassGeometry();
            gpu::DxrSettings coverage = TestSettings();
            coverage.debug_view = 11;
            auto expect = [&](float red, float green, float blue, const char* message) {
                Image view = fixture.Render(false, false, false, scale, &coverage);
                Require(std::fabs(RegionMean(view, 0, 28, 28, 36, 36) - red) < .001f &&
                        std::fabs(RegionMean(view, 1, 28, 28, 36, 36) - green) < .001f &&
                        std::fabs(RegionMean(view, 2, 28, 28, 36, 36) - blue) < .001f, message);
                Require(RegionMean(view, 0, 2, 2, 8, 8) < .001f &&
                        RegionMean(view, 1, 2, 2, 8, 8) < .001f,
                        "Glass coverage includes scene color outside the pane");
            };
            expect(0, 1, 0, "Glass coverage omitted a shaded reflection hit");
            fixture.MissingReflectionMaterial();
            expect(1, 0, 1, "Glass coverage confused missing material with a ray miss");
            coverage.reflection_distance = .1f;
            expect(1, 1, 0, "Glass coverage omitted the environment fallback");
        }
        for (uint32_t scale : {1u, 2u}) {
            fixture.LightmappedGlassGeometry();
            Image base=fixture.Render(false,false,false,scale);
            Image reflected=fixture.Render(false,false,true,scale);
            for (unsigned channel=0;channel<3;++channel) {
                float radiance=channel==1 ? 1.f-128.f/255.f : 0.f;
                float expected=(RegionMean(base,channel,28,28,36,36)+radiance)*.5f;
                Require(std::fabs(RegionMean(reflected,channel,28,28,36,36)-expected)<.002f,
                        "Glass reflection lost subtractive lightmap shading or applied vertex tint twice");
            }
            fixture.LightmappedGlassGeometry(true);
            gpu::DxrSettings coverage=TestSettings(); coverage.debug_view=11;
            Image missing=fixture.Render(false,false,false,scale,&coverage);
            Require(RegionMean(missing,0,28,28,36,36)>.999f &&
                    RegionMean(missing,1,28,28,36,36)<.001f &&
                    RegionMean(missing,2,28,28,36,36)>.999f,
                    "Missing lightmap was incorrectly marked as a shaded hit");
        }
        fixture.fog_color={.2f,.1f,.3f};
        for(uint32_t scale:{1u,2u}) for(float weight:{0.f,.25f,1.f}) {
            fixture.MetalGeometry(weight,.5f);
            Image metal=fixture.Render(false,false,true,scale);
            const float diffuse=1.f-128.f/255.f;
            float expected[3]={.1f,(.1f+diffuse*(1+weight))*.5f,.15f};
            if(weight==0) {
                Image unreflected=fixture.Render(false,false,false,scale);
                for(unsigned channel=0;channel<3;++channel) expected[channel]=RegionMean(unreflected,channel,28,28,36,36);
            }
            for(unsigned channel=0;channel<3;++channel)
                Require(std::fabs(RegionMean(metal,channel,28,28,36,36)-expected[channel])<.003f,
                        "Metal reflection failed to preserve authored weight, lightmap or fog");
            gpu::DxrSettings miss=TestSettings();miss.reflection_distance=.1f;
            Image absent=fixture.Render(false,false,true,scale,&miss);
            Image native=fixture.Render(false,false,false,scale);
            for(unsigned channel=0;channel<3;++channel)
                Require(std::fabs(RegionMean(absent,channel,28,28,36,36)-RegionMean(native,channel,28,28,36,36))<.001f,
                        "Uncaptured metal reflection erased native material shading");
            fixture.GlassBackdrop(5,0);
            Image matte=fixture.Render(false,false,true,scale);
            for(unsigned channel=0;channel<3;++channel)
                Require(std::fabs(RegionMean(matte,channel,28,28,36,36)-RegionMean(native,channel,28,28,36,36))<.001f,
                        "Authored metal reflection leaked onto matte stencil pixels");
        }
        for(uint32_t scale:{1u,2u}) {
            fixture.MetalMipGeometry();
            Image mip=fixture.Render(false,false,true,scale);
            const float expected[3]={1.f,128.f/255.f+(1.f-128.f/255.f)*.25f,0};
            for(unsigned channel=0;channel<3;++channel)
                Require(std::fabs(RegionMean(mip,channel,28,28,36,36)-expected[channel])<.003f,
                        "Metal receiver failed to use independent base/lightmap texture footprints");
        }
        for(uint32_t scale:{1u,2u}) for(bool lightmapped:{false,true}) for(float wall_z:{-2.f,-62.f}) {
            fixture.ReflectedMipGeometry(wall_z,lightmapped);
            gpu::DxrSettings settings=TestSettings();settings.debug_view=3;settings.reflection_distance=100;
            Image reflected=fixture.Render(false,false,true,scale,&settings);
            float expected[3]={wall_z < -10 ? 0.f : 1.f,wall_z < -10 ? 0.f : 128.f/255.f,1.f};
            if(lightmapped) {expected[0]=wall_z < -10 ? 1.f : 0.f;expected[1]=wall_z < -10 ? 128.f/255.f : 0.f;expected[2]=0;}
            for(unsigned channel=0;channel<3;++channel)
                Require(std::fabs(RegionMean(reflected,channel,28,28,36,36)-expected[channel])<.005f,
                        "Reflected texture footprint does not track path length and independent UV sets");
        }
        for(uint32_t scale:{1u,2u}) {
            fixture.GlassGeometry();
            auto baseline=fixture.Render(false,false,false,scale);
            for(uint8_t seed:{uint8_t(0),uint8_t(200)}) {
                fixture.ReactiveMask(seed);
                auto glass=fixture.Render(false,false,true,scale);
                auto mask=fixture.ReadReactive();
                unsigned center=32*kSize+32;
                float difference=0;
                for(unsigned c=0;c<3;++c) difference=std::max(difference,std::fabs(glass[center][c]-baseline[center][c]));
                Require(difference>.05f,"Glass reactive test has insufficient reflection contrast");
                float expected=std::max(float(seed),difference*255);
                Require(std::fabs(float(mask[center])-expected)<2,"Glass reactive mask lost opacity-weighted reflection contrast or existing mask");
                Require(mask[2*kSize+2]==seed,"Glass reactive mask modified non-receivers");
                gpu::DxrSettings debug=TestSettings();debug.debug_view=11;
                fixture.Render(false,false,false,scale,&debug);
                mask=fixture.ReadReactive();
                Require(std::all_of(mask.begin(),mask.end(),[=](uint8_t v){return v==seed;}),"Debug colors contaminated reactive mask");
                fixture.reactive.Reset();fixture.reactive_output.Reset();
            }
        }
        fixture.fog_color={};
        std::puts("PASS: resolution, toggles, detail, material masks, GI, debug-only views, soft shadows, window light shafts");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
