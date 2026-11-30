# FSR runtime smoke test

Use the official AMD FSR SDK with its signed DX12 upscaler DLL. The SDK is an external dependency and is not redistributed here.

```sh
cmake -S tests/fsr -B out/build/fsr-probe \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/xwin.cmake" \
  -DXWIN_ROOT="$HOME/.local/share/xwin" \
  -DFSR_SDK=/path/to/FidelityFX-SDK
cmake --build out/build/fsr-probe --parallel 2
```

Run `fsr_probe.exe` with the full Windows path to `amd_fidelityfx_upscaler_dx12.dll`, on Windows or through Proton's `runinprefix`. Use native VKD3D DLL overrides under Proton as for the DXR test. No window or sound is created.

The test links the production `blackout-graphics/src/fsr/FSRUpscaler.cpp` backend. It rejects unavailable provider IDs, oversized dispatch inputs and invalid camera data, then enumerates provider versions, creates an explicit context for each, and dispatches five 256x144 frames (six when 4x MSAA is supported) to a 512x288 output. Color is constant; depth and motion now pass through the production GPU temporal-input shader. Readback checks stationary/jittered motion, signed translation, an offset viewport, invalid history, sky translation removal and normalized depth, and 4x-MSAA depth input where supported. A synthetic stencil patch checks zero camera motion and full composition masking on first-person pixels, while adjacent AO-excluded foliage retains world motion and zero composition masking. The composition mask is also supplied to each provider dispatch. The generated textures are then dispatched through FSR. Output readback checks finite RGB and color preservation. History resets on the first frame. Dispatches are limited to 15 per second. A failure returns a nonzero exit code.

This deliberately narrow smoke test checks availability, resource plumbing, GPU execution and a static history case. It does not establish temporal quality with camera/object motion, proper jitter integration, UI separation, frame generation, or successful game integration.

The test also queries each provider's jitter sequence, checks its period and changing offsets, and feeds the queried offsets to both temporal input generation and FSR dispatch. The constant-color fixture does not rasterize scene geometry, so it does not establish correct game raster jitter coverage.
