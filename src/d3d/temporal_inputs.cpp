#include "d3d/temporal_inputs.h"
#ifdef BLACK_ENABLE_FSR
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace gpu {
using Microsoft::WRL::ComPtr;
namespace {
const char kShader[] = R"(
cbuffer Params : register(b0) {
    row_major float4x4 reprojection;
    row_major float4x4 sky_reprojection;
    float4 viewport;
    uint4 dimensions; // width, height, samples, history valid
    float4 settings; // depth min/max, jitter XY in pixels
    uint4 classification; // first-person stencil bit, stencil input present
};
Texture2D<float> depth_image : register(t0);
Texture2DMS<float> depth_ms : register(t1);
Texture2D<uint2> stencil_image : register(t2);
Texture2DMS<uint2> stencil_ms : register(t3);
RWTexture2D<float> out_composition : register(u2);
RWTexture2D<float> out_depth : register(u0);
RWTexture2D<float2> out_motion : register(u1);
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint2 px=id.xy;
    if(any(px>=dimensions.xy)) return;
    float d;
    uint nearest=0;
    if(dimensions.z>1) {
        d=depth_ms.Load(px,0);
        for(uint i=1;i<dimensions.z;++i) {
            float sample_depth=depth_ms.Load(px,i);
            if(sample_depth<d) { d=sample_depth; nearest=i; }
        }
    } else d=depth_image.Load(int3(px,0));
    d=saturate((d-settings.x)/(settings.y-settings.x));
    out_depth[px]=d;
    out_motion[px]=0;
    out_composition[px]=0;
    if(classification.y!=0) {
        uint stencil=dimensions.z>1 ? stencil_ms.Load(px,nearest).g : stencil_image.Load(int3(px,0)).g;
        if((stencil & classification.x)!=0) {
            // Camera-attached geometry does not follow the world's camera motion.
            // Limit history reuse until animation/deformation vectors are captured.
            out_composition[px]=1;
            return;
        }
    }
    float2 pixel=float2(px)+.5;
    if(dimensions.w==0 || any(pixel<viewport.xy) || any(pixel>=viewport.xy+viewport.zw)) return;
    float2 uv=(pixel-viewport.xy-settings.zw)/viewport.zw;
    float4 clip=float4(uv*float2(2,-2)+float2(-1,1),d,1);
    float4 old=d>=1-1e-6 ? mul(clip,sky_reprojection) : mul(clip,reprojection);
    if(!all(isfinite(old)) || old.w<=1e-8) return;
    float2 old_uv=(old.xy/old.w)*float2(.5,-.5)+.5;
    float2 motion=(old_uv-uv)*viewport.zw;
    if(all(isfinite(motion))) out_motion[px]=clamp(motion,-65504,65504);
}
)";
struct Constants {
    float reprojection[16], sky_reprojection[16], viewport[4];
    uint32_t dimensions[4];
    float settings[4];
    uint32_t classification[4];
};
void Barrier(ID3D12GraphicsCommandList* commands,ID3D12Resource* resource,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to) {
    if(from==to) return;
    D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};commands->ResourceBarrier(1,&b);
}
}
struct TemporalInputPass::Impl {
    struct Frame {
        ComPtr<ID3D12Resource> depth,motion,composition;
        ComPtr<ID3D12DescriptorHeap> heap;
        uint32_t width=0,height=0;
        uint64_t used=UINT64_MAX;
        D3D12_RESOURCE_STATES state=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    };
    std::array<Frame,kFrames> frames;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    UINT descriptor_size=0;
    bool Prepare(Frame& f,uint32_t w,uint32_t h) {
        if(!f.heap) {
            D3D12_DESCRIPTOR_HEAP_DESC d{};d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            d.NumDescriptors=7;d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if(FAILED(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&f.heap)))) return false;
        }
        if(f.width==w && f.height==h) return true;
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width=w;d.Height=h;d.DepthOrArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> depth,motion,composition;
        d.Format=DXGI_FORMAT_R32_FLOAT;
        if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&depth))))return false;
        d.Format=DXGI_FORMAT_R16G16_FLOAT;
        if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&motion))))return false;
        d.Format=DXGI_FORMAT_R8_UNORM;
        if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&composition))))return false;
        f.composition=std::move(composition);
        f.depth=std::move(depth);f.motion=std::move(motion);f.width=w;f.height=h;f.state=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        return true;
    }
};
TemporalInputPass::TemporalInputPass():impl_(std::make_unique<Impl>()){}
TemporalInputPass::~TemporalInputPass()=default;
bool TemporalInputPass::Initialize(ID3D12Device* device) {
    if(!device)return false;
    auto& p=*impl_;p.device=device;
    ComPtr<ID3DBlob> shader,errors,signature;
    if(FAILED(D3DCompile(kShader,sizeof(kShader)-1,"temporal camera inputs",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&shader,&errors)))return false;
    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0]={D3D12_DESCRIPTOR_RANGE_TYPE_SRV,4,0,0,0};ranges[1]={D3D12_DESCRIPTOR_RANGE_TYPE_UAV,3,0,0,0};
    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;params[0].Constants={0,0,sizeof(Constants)/4};
    for(unsigned i=0;i<2;++i){params[i+1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[i+1].DescriptorTable={1,&ranges[i]};}
    D3D12_ROOT_SIGNATURE_DESC root{};root.NumParameters=3;root.pParameters=params;
    if(FAILED(D3D12SerializeRootSignature(&root,D3D_ROOT_SIGNATURE_VERSION_1,&signature,&errors)) ||
       FAILED(device->CreateRootSignature(0,signature->GetBufferPointer(),signature->GetBufferSize(),IID_PPV_ARGS(&p.root))))return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};desc.pRootSignature=p.root.Get();desc.CS={shader->GetBufferPointer(),shader->GetBufferSize()};
    if(FAILED(device->CreateComputePipelineState(&desc,IID_PPV_ARGS(&p.pipeline))))return false;
    p.descriptor_size=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    return true;
}
TemporalInputs TemporalInputPass::Render(ID3D12GraphicsCommandList* commands,const TemporalInputFrame& in) {
    auto& p=*impl_;
    if(!commands || !p.pipeline || in.slot>=kFrames || !in.depth || !in.width || !in.height ||
       !(in.max_depth>in.min_depth) || !std::isfinite(in.max_depth) || !std::isfinite(in.min_depth) ||
       !std::isfinite(in.jitter_x) || !std::isfinite(in.jitter_y) ||
       !std::all_of(in.viewport.begin(),in.viewport.end(),[](float v){return std::isfinite(v);}) ||
       in.viewport[0]<0 || in.viewport[1]<0 || in.viewport[2]<=0 || in.viewport[3]<=0 ||
       in.viewport[0]+in.viewport[2]>in.width || in.viewport[1]+in.viewport[3]>in.height)return {};
    auto desc=in.depth->GetDesc();
    if(desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.Width!=in.width || desc.Height!=in.height || desc.DepthOrArraySize!=1)return {};
    if(in.stencil) {
        auto sd=in.stencil->GetDesc();
        if(sd.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || sd.Width!=in.width || sd.Height!=in.height ||
           sd.DepthOrArraySize!=1 || sd.SampleDesc.Count!=desc.SampleDesc.Count)return {};
    }
    auto& f=p.frames[in.slot];
    if(f.used==in.frame || !p.Prepare(f,in.width,in.height))return {};
    auto cpu=f.heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};view.Format=in.depth_view;view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;
    p.device->CreateShaderResourceView(desc.SampleDesc.Count==1?in.depth:nullptr,&view,cpu);cpu.ptr+=p.descriptor_size;
    view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DMS;
    p.device->CreateShaderResourceView(desc.SampleDesc.Count>1?in.depth:nullptr,&view,cpu);cpu.ptr+=p.descriptor_size;
    view.Format=in.stencil_view;
    view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;
    view.Texture2D.PlaneSlice=(in.stencil_view==DXGI_FORMAT_X24_TYPELESS_G8_UINT || in.stencil_view==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT) ? 1 : 0;
    p.device->CreateShaderResourceView(desc.SampleDesc.Count==1?in.stencil:nullptr,&view,cpu);cpu.ptr+=p.descriptor_size;
    view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DMS;
    p.device->CreateShaderResourceView(desc.SampleDesc.Count>1?in.stencil:nullptr,&view,cpu);cpu.ptr+=p.descriptor_size;
    ID3D12Resource* outputs[]={f.depth.Get(),f.motion.Get(),f.composition.Get()};
    for(auto* output:outputs){
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};uav.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;uav.Format=output->GetDesc().Format;
        p.device->CreateUnorderedAccessView(output,nullptr,&uav,cpu);cpu.ptr+=p.descriptor_size;
        Barrier(commands,output,f.state,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    Constants c{};
    std::copy(in.reprojection.begin(),in.reprojection.end(),c.reprojection);
    std::copy(in.sky_reprojection.begin(),in.sky_reprojection.end(),c.sky_reprojection);
    std::copy(in.viewport.begin(),in.viewport.end(),c.viewport);
    c.dimensions[0]=in.width;c.dimensions[1]=in.height;c.dimensions[2]=desc.SampleDesc.Count;c.dimensions[3]=in.history_valid;
    c.settings[0]=in.min_depth;c.settings[1]=in.max_depth;c.settings[2]=in.jitter_x;c.settings[3]=in.jitter_y;
    c.classification[0]=in.first_person_mask;c.classification[1]=in.stencil!=nullptr;
    ID3D12DescriptorHeap* heaps[]={f.heap.Get()};commands->SetDescriptorHeaps(1,heaps);
    commands->SetComputeRootSignature(p.root.Get());commands->SetPipelineState(p.pipeline.Get());
    commands->SetComputeRoot32BitConstants(0,sizeof(c)/4,&c,0);
    auto gpu=f.heap->GetGPUDescriptorHandleForHeapStart();commands->SetComputeRootDescriptorTable(1,gpu);
    gpu.ptr+=p.descriptor_size*4;commands->SetComputeRootDescriptorTable(2,gpu);
    commands->Dispatch((in.width+7)/8,(in.height+7)/8,1);
    for(auto* output:outputs)Barrier(commands,output,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    f.state=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;f.used=in.frame;
    return {f.depth.Get(),f.motion.Get(),f.composition.Get()};
}
}
#endif
