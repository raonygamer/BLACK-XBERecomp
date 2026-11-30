#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdio>
#include <vector>
#include "d3d/FSRUpscaler.hpp"
#include "d3d/temporal_inputs.h"
#include "dispatch_test.h"
int wmain(int argc, wchar_t** argv) {
    if(argc!=2){puts("Usage: fsr_probe path-to-amd_fidelityfx_upscaler_dx12.dll");return 2;}
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    HRESULT hr=D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&device));
    if(FAILED(hr)){printf("D3D12 device failed: %08lx\n",hr);return 3;}
    gpu::FSRUpscaler upscaler;
    if(!upscaler.load(device.Get(),argv[1])){printf("%s\n",upscaler.error().c_str());return 4;}
    if(upscaler.configure(UINT64_MAX,256,144,512,288)){puts("Accepted unavailable provider");return 5;}
    bool passed=true;
    for(const auto& version:upscaler.versions()) {
        printf("Provider %016llx %s\n",(unsigned long long)version.ID,version.Name.c_str());
        if(!upscaler.configure(version.ID,256,144,512,288)) {
            printf("%s\n",upscaler.error().c_str());passed=false;continue;
        }
        gpu::FSRJitter first, repeated, next;
        if (!upscaler.jitter(0, first) || !upscaler.jitter(first.Phases, repeated) ||
            !upscaler.jitter(1, next) || first.X != repeated.X || first.Y != repeated.Y ||
            (first.X == next.X && first.Y == next.Y)) {
            printf("Invalid jitter sequence: %s\n", upscaler.error().c_str()); passed = false;
        } else printf("Jitter: %u phases, first (%.6f, %.6f)\n", first.Phases, first.X, first.Y);
        try { passed=fsr_test::Dispatch(device.Get(),upscaler,version.ID)&&passed; }
        catch(const std::exception& error){printf("Dispatch exception: %s\n",error.what());passed=false;}
        // Dispatch fixture waits for its queue before returning.
        upscaler.resetContext();
    }
    return passed?0:6;
}
