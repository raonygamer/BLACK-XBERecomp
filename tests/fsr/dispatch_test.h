#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace fsr_test {
using Microsoft::WRL::ComPtr;
inline void Check(HRESULT hr) { if(FAILED(hr)) throw std::runtime_error("D3D12 operation failed"); }
inline float Half(uint16_t h) {
    float value = (h & 0x3ff) / 1024.f;
    unsigned exp = (h >> 10) & 31;
    value = exp == 31 ? INFINITY : (exp ? std::ldexp(1 + value, int(exp)-15) : std::ldexp(value,-14));
    return h & 0x8000 ? -value : value;
}
inline bool Dispatch(ID3D12Device* device, gpu::FsrUpscaler& upscaler, uint64_t version) {
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC q{};Check(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)));
    ComPtr<ID3D12CommandAllocator> allocator;Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
    ComPtr<ID3D12GraphicsCommandList> list;Check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&list)));
    ComPtr<ID3D12Fence> fence;Check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
    HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!event)throw std::runtime_error("CreateEvent failed");
    struct CloseEvent {HANDLE value;~CloseEvent(){CloseHandle(value);}} close{event};
    ComPtr<ID3D12Resource> color,depth,motion,output,readback,depth_ms,opaque,reactive,reactive_readback;
    auto texture=[&](ComPtr<ID3D12Resource>& out,DXGI_FORMAT format,unsigned width,unsigned height,bool uav,unsigned samples=1){
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=width;desc.Height=height;desc.DepthOrArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.SampleDesc.Count=samples;desc.Format=format;desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if(uav)desc.Flags|=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        Check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&out)));
    };
    texture(color,DXGI_FORMAT_R16G16B16A16_FLOAT,256,144,false);
    texture(depth,DXGI_FORMAT_R32_FLOAT,256,144,false);
    texture(motion,DXGI_FORMAT_R16G16_FLOAT,256,144,false);
    texture(output,DXGI_FORMAT_R16G16B16A16_FLOAT,512,288,true);
    texture(opaque,DXGI_FORMAT_R16G16B16A16_FLOAT,256,144,false);
    texture(reactive,DXGI_FORMAT_R8_UNORM,256,144,true);
    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS ms{};ms.Format=DXGI_FORMAT_R32_FLOAT;ms.SampleCount=4;
    bool ms_supported=SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,&ms,sizeof(ms))) && ms.NumQualityLevels;
    if(ms_supported)texture(depth_ms,DXGI_FORMAT_R32_FLOAT,256,144,false,4);
    ComPtr<ID3D12DescriptorHeap> rtvs;D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=6;
    Check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rtvs)));
    auto handle=rtvs->GetCPUDescriptorHandleForHeapStart();unsigned stride=device->GetDescriptorHandleIncrementSize(hd.Type);
    const float values[4][4]={{0.25f,0.5f,0.75f,1},{0.5f,0,0,0},{0,0,0,0},{-1,-1,-1,-1}};
    ID3D12Resource* textures[]={color.Get(),depth.Get(),motion.Get(),output.Get()};
    auto barrier=[&](ID3D12Resource* resource,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after){
        D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};list->ResourceBarrier(1,&b);
    };
    for(unsigned i=0;i<4;++i){
        device->CreateRenderTargetView(textures[i],nullptr,handle);list->ClearRenderTargetView(handle,values[i],0,nullptr);
        barrier(textures[i],D3D12_RESOURCE_STATE_RENDER_TARGET,i==3?D3D12_RESOURCE_STATE_UNORDERED_ACCESS:D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        handle.ptr+=stride;
    }
    if(ms_supported){
        device->CreateRenderTargetView(depth_ms.Get(),nullptr,handle);list->ClearRenderTargetView(handle,values[1],0,nullptr);
        barrier(depth_ms.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};uint64_t bytes=0;auto desc=output->GetDesc();
    device->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&bytes);
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;buffer.Width=bytes;buffer.Height=buffer.DepthOrArraySize=buffer.MipLevels=buffer.SampleDesc.Count=1;buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)));
    gpu::TemporalInputPass temporal_pass;
    if(!temporal_pass.Initialize(device)){puts("Temporal input shader initialization failed");return false;}
    ComPtr<ID3D12Resource> motion_readback,depth_readback,composition_readback,stencil,stencil_upload;
    texture(stencil,DXGI_FORMAT_R8G8_UINT,256,144,false);
    auto upload_desc=buffer;upload_desc.Width=512*144;
    D3D12_HEAP_PROPERTIES upload_heap{D3D12_HEAP_TYPE_UPLOAD};
    Check(device->CreateCommittedResource(&upload_heap,D3D12_HEAP_FLAG_NONE,&upload_desc,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&stencil_upload)));
    void* stencil_data=nullptr;Check(stencil_upload->Map(0,nullptr,&stencil_data));
    std::memset(stencil_data,0,512*144);
    for(unsigned y=0;y<144;++y)for(unsigned x=0;x<256;++x)
        static_cast<uint8_t*>(stencil_data)[y*512+x*2+1]=(x>=112 && x<144 && y>=56 && y<88)?0x20:0x80;
    stencil_upload->Unmap(0,nullptr);
    barrier(stencil.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION stencil_dst{},stencil_src{};
    stencil_dst.pResource=stencil.Get();stencil_dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    stencil_src.pResource=stencil_upload.Get();stencil_src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    stencil_src.PlacedFootprint.Footprint={DXGI_FORMAT_R8G8_UINT,256,144,1,512};
    list->CopyTextureRegion(&stencil_dst,0,0,0,&stencil_src,nullptr);
    barrier(stencil.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    auto read_texture=[&](ID3D12Resource* texture,ComPtr<ID3D12Resource>& target,D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp){
        auto td=texture->GetDesc();uint64_t size=0;
        device->GetCopyableFootprints(&td,0,1,0,&fp,nullptr,nullptr,&size);
        auto bd=buffer;bd.Width=size;
        Check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&bd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&target)));
        barrier(texture,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};src.pResource=texture;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource=target.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=fp;
        list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        barrier(texture,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    };
    auto opaque_rtv = rtvs->GetCPUDescriptorHandleForHeapStart(); opaque_rtv.ptr += 5*stride;
    device->CreateRenderTargetView(opaque.Get(), nullptr, opaque_rtv);
    for(unsigned frame=0;frame<(ms_supported?6u:5u);++frame){
        if(frame){Check(allocator->Reset());Check(list->Reset(allocator.Get(),nullptr));barrier(output.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);}
        if(frame) {
            barrier(opaque.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            barrier(reactive.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        } else barrier(reactive.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ClearRenderTargetView(opaque_rtv,values[0],0,nullptr);
        if(frame%2==0) {
            const float changed[]={.75f,.5f,.75f,1};
            const D3D12_RECT patch{112,56,144,88};
            list->ClearRenderTargetView(opaque_rtv,changed,1,&patch);
        }
        barrier(opaque.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if(frame==0) upscaler.ResetContext(); // Mask generation precedes context creation in the game.
        if(frame==0 && upscaler.GenerateReactive(list.Get(),opaque.Get(),color.Get(),opaque.Get(),256,144)) {
            puts("Accepted aliased reactive output"); return false;
        }
        if(frame==0 && (upscaler.GenerateReactive(list.Get(),opaque.Get(),color.Get(),reactive.Get(),256,144,3) ||
                        upscaler.GenerateReactive(list.Get(),opaque.Get(),color.Get(),reactive.Get(),1024,144))) {
            puts("Accepted invalid reactive size or slot"); return false;
        }
        if(!upscaler.GenerateReactive(list.Get(),opaque.Get(),color.Get(),reactive.Get(),256,144,frame%3)) {
            printf("Reactive generation failed: %s\n",upscaler.Error().c_str()); return false;
        }
        barrier(reactive.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT reactive_fp{};
        read_texture(reactive.Get(),reactive_readback,reactive_fp);
        if(frame==0 && !upscaler.Configure(version,256,144,512,288)) return false;
        gpu::TemporalInputFrame temporal;
        temporal.frame=frame;temporal.depth=depth.Get();temporal.depth_view=DXGI_FORMAT_R32_FLOAT;
        if(frame==5)temporal.depth=depth_ms.Get();
        if(frame==1){temporal.stencil=stencil.Get();temporal.stencil_view=DXGI_FORMAT_R8G8_UINT;temporal.first_person_mask=0x20;}
        temporal.width=256;temporal.height=144;temporal.viewport={0,0,256,144};
        temporal.history_valid=frame!=3;temporal.min_depth=.2f;temporal.max_depth=1;
        for(unsigned i=0;i<4;++i)temporal.reprojection[i*5]=temporal.sky_reprojection[i*5]=1;
        gpu::FsrJitter jitter;
        if(!upscaler.Jitter(frame,jitter)){printf("Jitter query failed: %s\n",upscaler.Error().c_str());return false;}
        temporal.jitter_x=jitter.x;temporal.jitter_y=jitter.y;
        if(frame>0){temporal.reprojection[12]=.125f;temporal.reprojection[13]=.25f;}
        if(frame==2)temporal.viewport={16,8,224,128};
        if(frame==4){
            barrier(depth.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            auto depth_rtv=rtvs->GetCPUDescriptorHandleForHeapStart();depth_rtv.ptr+=stride;
            const float sky[4]={1,1,1,1};list->ClearRenderTargetView(depth_rtv,sky,0,nullptr);
            barrier(depth.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        auto generated=temporal_pass.Render(list.Get(),temporal);
        if(!generated.depth||!generated.motion){puts("Temporal input generation failed");return false;}
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT motion_fp{},depth_fp{},composition_fp{};
        read_texture(generated.composition,composition_readback,composition_fp);
        read_texture(generated.motion,motion_readback,motion_fp);read_texture(generated.depth,depth_readback,depth_fp);
        gpu::FsrFrame dispatch;
        dispatch.jitter_x=jitter.x;dispatch.jitter_y=jitter.y;
        dispatch.color=color.Get();dispatch.depth=generated.depth;dispatch.motion=generated.motion;dispatch.output=output.Get();dispatch.composition=generated.composition;dispatch.reactive=reactive.Get();
        dispatch.width=256;dispatch.height=144;dispatch.output_width=512;dispatch.output_height=288;
        dispatch.milliseconds=1000.f/15;dispatch.reset=frame==0;
        dispatch.sharpness=frame%3==0 ? 0.f : frame%3==1 ? .5f : 1.f;
        dispatch.near_plane=0.1f;dispatch.far_plane=100;dispatch.vertical_fov=1;
        if(frame==0) {
            auto invalid=dispatch;invalid.width=1024;
            if(upscaler.Dispatch(list.Get(),invalid)){puts("Accepted oversized FSR input");return false;}
            invalid=dispatch;invalid.sharpness=NAN;
            if(upscaler.Dispatch(list.Get(),invalid)){puts("Accepted non-finite FSR sharpness");return false;}
            invalid=dispatch;invalid.vertical_fov=NAN;
            if(upscaler.Dispatch(list.Get(),invalid)){puts("Accepted invalid FSR camera");return false;}
        }
        if(!upscaler.Dispatch(list.Get(),dispatch)){printf("Dispatch failed: %s\n",upscaler.Error().c_str());return false;}
        barrier(output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=output.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=readback.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=footprint;
        list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);Check(list->Close());
        ID3D12CommandList* commands[]={list.Get()};queue->ExecuteCommandLists(1,commands);Check(queue->Signal(fence.Get(),frame+1));
        Check(fence->SetEventOnCompletion(frame+1,event));
        if(WaitForSingleObject(event,30000)!=WAIT_OBJECT_0)throw std::runtime_error("FSR GPU timed out");
        Check(device->GetDeviceRemovedReason());
        void* mapped=nullptr;D3D12_RANGE range{0,size_t(bytes)};Check(readback->Map(0,&range,&mapped));
        float worst=0;bool finite=true;
        for(unsigned y=16;y<272;++y)for(unsigned x=16;x<496;++x){
            auto pixel=reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped)+footprint.Offset+y*footprint.Footprint.RowPitch+x*8);
            for(int channel=0;channel<3;++channel){float value=Half(pixel[channel]);finite &= std::isfinite(value);worst=std::max(worst,std::abs(value-values[0][channel]));}
        }
        D3D12_RANGE no_write{};readback->Unmap(0,&no_write);
        void* motion_map=nullptr;Check(motion_readback->Map(0,nullptr,&motion_map));
        auto mv=reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(motion_map)+motion_fp.Offset+72*motion_fp.Footprint.RowPitch+128*4);
        float expected_x=(frame==1||frame==5)?16.f:frame==2?14.f:0.f;
        float expected_y=(frame==1||frame==5)?-18.f:frame==2?-16.f:0.f;
        float mx=Half(mv[0]),my=Half(mv[1]);
        if(frame==1)expected_x=expected_y=0;
        bool motion_ok=std::abs(mx-expected_x)<.02f && std::abs(my-expected_y)<.02f;
        if(frame==2){auto outside=reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(motion_map)+motion_fp.Offset);motion_ok &= Half(outside[0])==0 && Half(outside[1])==0;}
        if(frame==1){
            auto world=reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(motion_map)+motion_fp.Offset+8*motion_fp.Footprint.RowPitch+8*4);
            motion_ok &= std::abs(Half(world[0])-16.f)<.02f && std::abs(Half(world[1])+18.f)<.02f;
        }
        motion_readback->Unmap(0,&no_write);
        void* composition_map=nullptr;Check(composition_readback->Map(0,nullptr,&composition_map));
        auto mask=static_cast<const uint8_t*>(composition_map)+composition_fp.Offset;
        motion_ok &= mask[72*composition_fp.Footprint.RowPitch+128]==(frame==1?255:0);
        motion_ok &= mask[8*composition_fp.Footprint.RowPitch+8]==0;
        composition_readback->Unmap(0,&no_write);
        void* reactive_map=nullptr;Check(reactive_readback->Map(0,nullptr,&reactive_map));
        const auto* reaction=static_cast<const uint8_t*>(reactive_map)+reactive_fp.Offset;
        unsigned center=reaction[72*reactive_fp.Footprint.RowPitch+128];
        unsigned outside=reaction[8*reactive_fp.Footprint.RowPitch+8];
        unsigned expected=frame%2==0?128:0;
        motion_ok &= std::abs(int(center)-int(expected))<=1 && outside==0;
        printf("Reactive frame %u: center=%u expected=%u outside=%u\n",frame,center,expected,outside);
        reactive_readback->Unmap(0,&no_write);
        void* depth_map=nullptr;Check(depth_readback->Map(0,nullptr,&depth_map));
        float normalized=*reinterpret_cast<const float*>(static_cast<const uint8_t*>(depth_map)+depth_fp.Offset+72*depth_fp.Footprint.RowPitch+128*4);
        depth_readback->Unmap(0,&no_write);
        printf("Temporal frame %u: motion %.3f %.3f, normalized depth %.5f\n",frame,mx,my,normalized);
        if(!motion_ok || std::abs(normalized-(frame==4?1.f:.375f))>1e-5f){puts("Temporal readback mismatch");return false;}
        printf("Frame %u output: finite=%u max RGB error=%.5f\n",frame,unsigned(finite),worst);
        if(!finite||worst>0.08f)return false;
        Sleep(67); // Keep the isolated test below 15 dispatches per second.
    }
    return true;
}
}
