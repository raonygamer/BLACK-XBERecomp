# DXR GPU regression test

This standalone test needs no game assets. It runs the actual `DxrEffects` module
on the GPU and reads back its RGBA16F output. The fixture has a flat surface and
a closer red quad, with matching D24S8 depth and color buffers. Its captured
triangles build real BLAS/TLAS acceleration structures.

It checks:

- An empty capture leaves the scene unchanged.
- Ambient occlusion and shadow rays darken the expected region.
- Reflection rays pick up the visible red quad.
- All seven nonempty combinations of the three effects compose correctly.
- Both native resolution (8 AO rays) and half resolution (4 AO rays) produce finite colors.
- Four-ray AO reduces error against a 16-ray reference compared with two rays.
- One-pixel scene detail stays sharp when only ray effects run at half resolution.
- Stencil-excluded pixels keep their original color.
- An area sun produces a wider penumbra than a point sun.
- Warm sunlight leaves cooler shadow tint, while retaining the scene's lighting.
- A real geometric window admits colored volumetric sunlight; sealing it blocks
  the rays, and camera rays above the opening remain unlit.
- Matte pixels stay free of reflections, including half-resolution material boundaries.
- Diffuse GI picks up red bounce light on matte geometry, while an empty BVH adds none.
- Debug views work with effect toggles off; normal, ray direction, hit distance, GI,
  and reflective-material views agree with the fixture.
- Short-ray volume integration retains unobstructed light energy across step budgets.
- All five effects produce finite output together.

On Linux, with xwin and a native DXC installed:

```sh
cmake -S tests/dxr -B out/build/dxr-tests \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/xwin.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DDXC_EXECUTABLE=/path/to/dxc
cmake --build out/build/dxr-tests --parallel 2
```

The SDK is read from `sdk` by default; `-DXBE_SDK_DIR=/path/to/XboxXBE-Recomp`
overrides it. On Windows, use a Visual Studio developer prompt and configure with
`-G Ninja -DCMAKE_CXX_COMPILER=clang++` instead of the xwin toolchain, and point
`DXC_EXECUTABLE` at Windows DXC.

Run `dxr_test.exe` on Windows or through Proton. For an already initialized Proton
test prefix, use `runinprefix` to preserve the console output and exit status:

```sh
STEAM_COMPAT_DATA_PATH=/absolute/path/to/test-prefix \
STEAM_COMPAT_CLIENT_INSTALL_PATH=/absolute/path/to/Steam \
WINEDLLOVERRIDES="d3d12,d3d12core,dxgi=n;d3dcompiler_47=b" \
  "/path/to/Proton/proton" runinprefix "$PWD/out/build/dxr-tests/dxr_test.exe"
```

The native overrides select Proton's VKD3D/DXGI DLLs, including `d3d12core`;
`runinprefix` does not apply the same per-game DLL overrides as `run`.
No Microsoft shader compiler DLL is used: DXC compiles the compute shaders at
build time. An unavailable DXR 1.1 or shader model 6.5 feature returns exit code
77. Test failures return 1 and print the failing check; success returns 0.

This checks the ray-tracing pass itself. It does not validate the game's geometry
capture, skipped/cull-hidden geometry, material accuracy, or frame performance.

Glass regressions cover a pane in front of stencil-excluded foliage, nearer excluded geometry blocking the pane, reflection direction/distance/material debug views with reflection effects disabled, and a hit with missing material data blocking the environment fallback. These run at both full and half trace resolution.

A reflection-direction check applies a known subpixel raster displacement and compares the debug output against the analytical camera ray at full and half trace resolution. Viewport bounds and captured geometry remain unshifted.

Set `BLACK_DXR_FAST_BUILD=1` to exercise the alternative BLAS/TLAS construction policy. Leave it unset for `PREFER_FAST_TRACE`. Both runs must pass the same image/visibility checks; construction speed alone does not establish a total rendering improvement.

The volumetric edge-gap check puts a real opening near the start of a single march cell. It averages a central patch at full and half trace resolution, so it tests visibility coverage without depending on one random sample. Restricting sample offsets to the middle half of each cell fails this check. It does not measure temporal stability or gameplay performance.
