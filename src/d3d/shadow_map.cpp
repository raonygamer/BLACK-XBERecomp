#include "d3d/shadow_map.h"
#include "core/log.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

using Microsoft::WRL::ComPtr;
namespace gpu {
namespace {
constexpr unsigned kDescriptors = 2 + kDxrAlphaTextures;
const char* kShadowShader = R"(
cbuffer C : register(b0) { float4 projection; float4 depth_info; float4 rows[3]; uint4 info; };
StructuredBuffer<float4> positions : register(t0);
ByteAddressBuffer actual_bytes : register(t1);
Texture2D<float4> coverage_texture : register(t2);
SamplerState coverage_sampler : register(s0);
struct V { float4 p:SV_Position; float2 uv:TEXCOORD0; nointerpolation int material:TEXCOORD1; float opacity:TEXCOORD2; };
V shadow_vs(uint id:SV_VertexID) {
    V o=(V)0; o.p=float4(2,2,2,1); o.material=-1;
    uint actual=min(info.x,actual_bytes.Load(0)/(info.y*16));
    uint base=id-id%3;
    if(base+2>=actual) return o;
    float3 corners[3];
    // Reject the entire primitive: one invalid corner must not connect the
    // other two vertices to the fallback clip position and cast a giant wedge.
    [unroll] for(uint corner=0;corner<3;++corner) {
        float4 clip=positions[(base+corner)*info.y];
        if(!all(isfinite(clip)) || abs(clip.w)<1e-8) return o;
        float3 ndc=clip.xyz/clip.w;
        float z=depth_info.x/(ndc.z-depth_info.y);
        corners[corner]=float3((ndc.xy-projection.zw)*projection.xy*z,z);
        if(!all(isfinite(corners[corner])) || any(abs(corners[corner])>100000)) return o;
    }
    float3 p=corners[id%3];
    float4 world=float4(p,1);
    o.p=float4(dot(rows[0],world),dot(rows[1],world),dot(rows[2],world),1);
    float4 meta=positions[id*info.y+1];o.uv=meta.xy;o.material=(int)round(meta.z);o.opacity=meta.w;
    return o;
}
void shadow_ps(V i) {
    if(i.material>=0 && i.material<int(info.z))
        clip(coverage_texture.SampleLevel(coverage_sampler,i.uv,0).a*i.opacity-float(info.w)/100);
}
)";
void Barrier(ID3D12GraphicsCommandList* cl,ID3D12Resource* r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b) {
    if(a==b)return;
    D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,b};cl->ResourceBarrier(1,&barrier);
}
float Dot(const float* a,const float* b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
void Cross(const float* a,const float* b,float* out){out[0]=a[1]*b[2]-a[2]*b[1];out[1]=a[2]*b[0]-a[0]*b[2];out[2]=a[0]*b[1]-a[1]*b[0];}
bool Normalize(float* v){float n=std::sqrt(Dot(v,v));if(!std::isfinite(n)||n<1e-6f)return false;for(int i=0;i<3;++i)v[i]/=n;return true;}
}
struct ShadowMap::Impl {
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> opaque,cutout;
    ComPtr<ID3D12DescriptorHeap> heap,dsv;
    std::array<ComPtr<ID3D12Resource>,3> maps;
    std::array<D3D12_RESOURCE_STATES,3> states{};
    unsigned increment=0,depth_increment=0;
    bool failed=false;
    bool Init(ID3D12Device* device) {
        if(root)return true;if(failed)return false;
        failed=true;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,0,0,0};
        D3D12_DESCRIPTOR_RANGE coverage{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,2,0,0};
        D3D12_ROOT_PARAMETER parameters[3]{};
        parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants={0,0,24};
        parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[1].DescriptorTable={1,&range};
        parameters[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[2].DescriptorTable={1,&coverage};
        parameters[2].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC sampler{};sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;sampler.MaxLOD=D3D12_FLOAT32_MAX;
        sampler.MaxAnisotropy=1;sampler.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rd{3,parameters,1,&sampler,D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob,error,vs,ps;
        if(FAILED(D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error)) ||
           FAILED(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root))))return false;
        auto compile=[&](const char* entry,const char* target,ComPtr<ID3DBlob>& shader){
            HRESULT hr=D3DCompile(kShadowShader,std::strlen(kShadowShader),"shadow_map",nullptr,nullptr,entry,target,
                D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&shader,&error);
            if(FAILED(hr))LOGE("Shadow map shader %s: %s",entry,error?static_cast<const char*>(error->GetBufferPointer()):"compile failed");
            return SUCCEEDED(hr);
        };
        if(!compile("shadow_vs","vs_5_0",vs)||!compile("shadow_ps","ps_5_0",ps)){root.Reset();return false;}
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline{};pipeline.pRootSignature=root.Get();
        pipeline.VS={vs->GetBufferPointer(),vs->GetBufferSize()};pipeline.SampleMask=UINT_MAX;
        pipeline.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;pipeline.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        pipeline.RasterizerState.DepthClipEnable=TRUE;pipeline.RasterizerState.DepthBias=100;
        pipeline.RasterizerState.SlopeScaledDepthBias=1.25f;
        pipeline.DepthStencilState.DepthEnable=TRUE;pipeline.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        pipeline.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;
        pipeline.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pipeline.DSVFormat=DXGI_FORMAT_D32_FLOAT;pipeline.SampleDesc.Count=1;
        if(FAILED(device->CreateGraphicsPipelineState(&pipeline,IID_PPV_ARGS(&opaque)))){root.Reset();return false;}
        pipeline.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        if(FAILED(device->CreateGraphicsPipelineState(&pipeline,IID_PPV_ARGS(&cutout)))){root.Reset();return false;}
        D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=kDescriptors*3;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if(FAILED(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&heap)))){root.Reset();return false;}
        hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;hd.NumDescriptors=6;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if(FAILED(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&dsv)))){root.Reset();return false;}
        increment=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        depth_increment=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        failed=false;return true;
    }
};
ShadowMap::ShadowMap():impl_(std::make_unique<Impl>()){}
ShadowMap::~ShadowMap()=default;
ID3D12Resource* ShadowMap::Render(ID3D12Device* device,ID3D12GraphicsCommandList* cl,
    const DxrFrame& in,const float view[16],float output[24], unsigned resolution, float distance, unsigned coverage) {
    auto& p=*impl_;if(!in.clip_vertices||!in.capture_count||!in.vertex_count||in.capture_stride<32||!p.Init(device))return nullptr;
    const unsigned slot=in.slot%3;
    const unsigned size=std::clamp(resolution,512u,4096u);
    if(p.maps[slot] && p.maps[slot]->GetDesc().Width!=size) p.maps[slot].Reset();
    if(!p.maps[slot]) {
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;desc.Width=size;desc.Height=size;
        desc.DepthOrArraySize=2;desc.MipLevels=1;desc.Format=DXGI_FORMAT_R32_TYPELESS;desc.SampleDesc.Count=1;
        desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE clear{};clear.Format=DXGI_FORMAT_D32_FLOAT;clear.DepthStencil.Depth=1;
        if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,&clear,IID_PPV_ARGS(&p.maps[slot]))))return nullptr;
        p.states[slot]=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    }
    float light[3]{},camera[3]{};
    for(int i=0;i<3;++i){for(int j=0;j<3;++j)light[i]+=view[i*4+j]*in.settings.light_direction[j];camera[i]=-Dot(view+i*4,view+12);}
    if(!Normalize(light))return nullptr;
    float seed[3]={0,1,0};if(std::abs(light[1])>.95f){seed[0]=1;seed[1]=0;}
    float right[3],up[3];Cross(seed,light,right);Normalize(right);Cross(light,right,up);
    float axes[3][3]={};for(int i=0;i<3;++i){axes[0][i]=right[i];axes[1][i]=up[i];axes[2][i]=-light[i];}
    struct Constants{float projection[4],depth[4],rows[12];uint32_t info[4];} c{};
    std::copy_n(in.projection,4,c.projection);c.depth[0]=in.projection[4];c.depth[1]=in.projection[5];
    c.info[0]=in.vertex_count;c.info[1]=in.capture_stride/16;c.info[2]=in.alpha_count;c.info[3]=std::clamp(coverage,5u,90u);
    auto cpu=p.heap->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=size_t(slot)*kDescriptors*p.increment;
    auto at=[&](unsigned i){auto h=cpu;h.ptr+=size_t(i)*p.increment;return h;};
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};srv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Buffer.NumElements=in.vertex_count*(in.capture_stride/16);srv.Buffer.StructureByteStride=16;
    device->CreateShaderResourceView(in.clip_vertices,&srv,at(0));
    srv.Format=DXGI_FORMAT_R32_TYPELESS;srv.Buffer.NumElements=2;srv.Buffer.StructureByteStride=0;srv.Buffer.Flags=D3D12_BUFFER_SRV_FLAG_RAW;
    device->CreateShaderResourceView(in.capture_count,&srv,at(1));
    for(unsigned i=0;i<kDxrAlphaTextures;++i){
        if(i<in.alpha_count&&in.alpha_textures[i].resource)device->CreateShaderResourceView(in.alpha_textures[i].resource,&in.alpha_textures[i].view,at(2+i));
        else{D3D12_SHADER_RESOURCE_VIEW_DESC null{};null.Format=DXGI_FORMAT_R8G8B8A8_UNORM;null.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;null.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;null.Texture2D.MipLevels=1;device->CreateShaderResourceView(nullptr,&null,at(2+i));}
    }
    Barrier(cl,p.maps[slot].Get(),p.states[slot],D3D12_RESOURCE_STATE_DEPTH_WRITE);
    ID3D12DescriptorHeap* heaps[]={p.heap.Get()};cl->SetDescriptorHeaps(1,heaps);cl->SetGraphicsRootSignature(p.root.Get());
    auto gpu=p.heap->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=size_t(slot)*kDescriptors*p.increment;cl->SetGraphicsRootDescriptorTable(1,gpu);
    D3D12_VIEWPORT viewport{0,0,float(size),float(size),0,1};D3D12_RECT rect{0,0,int(size),int(size)};
    cl->RSSetViewports(1,&viewport);cl->RSSetScissorRects(1,&rect);cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for(unsigned cascade=0;cascade<2;++cascade){
        float extent=std::clamp(distance,24.f,192.f)*(cascade?1.f:.25f),focus=cascade?0.f:extent*(2.f/3.f),center[3];
        for(int i=0;i<3;++i)center[i]=camera[i]+view[i*4+2]*focus;
        for(int row=0;row<3;++row){
            float scale=row==2?1.f/400.f:1.f/extent;
            float center_axis=Dot(axes[row],center);
            if(row<2){float texel=2*extent/size;center_axis=std::floor(center_axis/texel+.5f)*texel;}
            for(int j=0;j<3;++j)c.rows[row*4+j]=(axes[row][0]*view[j]+axes[row][1]*view[4+j]+axes[row][2]*view[8+j])*scale;
            c.rows[row*4+3]=(Dot(axes[row],camera)-center_axis)*scale+(row==2?.5f:0);
        }
        std::copy_n(c.rows,12,output+cascade*12);
        cl->SetGraphicsRoot32BitConstants(0,24,&c,0);
        auto dsv=p.dsv->GetCPUDescriptorHandleForHeapStart();dsv.ptr+=size_t(slot*2+cascade)*p.depth_increment;
        D3D12_DEPTH_STENCIL_VIEW_DESC dd{};dd.Format=DXGI_FORMAT_D32_FLOAT;dd.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2DARRAY;dd.Texture2DArray.ArraySize=1;dd.Texture2DArray.FirstArraySlice=cascade;
        device->CreateDepthStencilView(p.maps[slot].Get(),&dd,dsv);cl->OMSetRenderTargets(0,nullptr,FALSE,&dsv);cl->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,1,0,0,nullptr);
        for(const auto& range:in.geometry_ranges) {
            if(range.glass)continue;
            auto texture=gpu;
            texture.ptr+=size_t(2+std::max(0,range.material))*p.increment;
            cl->SetGraphicsRootDescriptorTable(2,texture);
            cl->SetPipelineState(range.alpha?p.cutout.Get():p.opaque.Get());
            cl->DrawInstanced(range.count,1,range.first,0);
        }
    }
    cl->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
    Barrier(cl,p.maps[slot].Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    p.states[slot]=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;return p.maps[slot].Get();
}
}
