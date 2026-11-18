#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdio>
#include <vector>
#include "d3d/fsr.h"
#include "d3d/temporal_inputs.h"
#include "dispatch_test.h"
int wmain(int argc, wchar_t** argv) {
    if(argc!=2){puts("Usage: fsr_probe path-to-amd_fidelityfx_upscaler_dx12.dll");return 2;}
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    HRESULT hr=D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&device));
    if(FAILED(hr)){printf("D3D12 device failed: %08lx\n",hr);return 3;}
    gpu::FsrUpscaler upscaler;
    if(!upscaler.Load(device.Get(),argv[1])){printf("%s\n",upscaler.Error().c_str());return 4;}
    if(upscaler.Configure(UINT64_MAX,256,144,512,288)){puts("Accepted unavailable provider");return 5;}
    bool passed=true;
    for(const auto& version:upscaler.Versions()) {
        printf("Provider %016llx %s\n",(unsigned long long)version.id,version.name.c_str());
        if(!upscaler.Configure(version.id,256,144,512,288)) {
            printf("%s\n",upscaler.Error().c_str());passed=false;continue;
        }
        gpu::FsrJitter first, repeated, next;
        if (!upscaler.Jitter(0, first) || !upscaler.Jitter(first.phases, repeated) ||
            !upscaler.Jitter(1, next) || first.x != repeated.x || first.y != repeated.y ||
            (first.x == next.x && first.y == next.y)) {
            printf("Invalid jitter sequence: %s\n", upscaler.Error().c_str()); passed = false;
        } else printf("Jitter: %u phases, first (%.6f, %.6f)\n", first.phases, first.x, first.y);
        try { passed=fsr_test::Dispatch(device.Get(),upscaler,version.id)&&passed; }
        catch(const std::exception& error){printf("Dispatch exception: %s\n",error.what());passed=false;}
        // Dispatch fixture waits for its queue before returning.
        upscaler.ResetContext();
    }
    return passed?0:6;
}
