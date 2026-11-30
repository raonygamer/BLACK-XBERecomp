# Black - XBE Recomp
An unofficial native PC port of the original Xbox version of Black, with extended graphics options, keyboard and mouse support, and other enhancements.

This port was created using the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp) tool.

> [!NOTE]
> This project does not include any game assets. You must provide the files from your own legally acquired copy of the game to install or build.

## Installation
- Put your game files in the `assets` folder. This can be an ISO, or the extracted data files, of the USA or Europe release.
- Run `BLACK.exe`. The first start compiles the game's code for your PC, this only happens once.
- Recomp settings can be adjusted in the in-game options menu while the game is running, or through the Settings overlay, which is opened with F10 by default.
<img width="1920" height="1080" alt="{5852D359-24A0-48C8-9319-07C3A619E355}" src="https://github.com/user-attachments/assets/e0156eb8-c1b5-49d9-ab93-3abb46bf5f47" />


## Native mods

Blackout discovers mods under `mods/<folder>/` beside `BLACK.exe`. Use IMPORT in the native MODS menu to install a single `.bmod` or a `.bpack` containing several `.bmod` files. Each `.bmod` is a ZIP with `mod.json` and `mod.dll` at its root, alongside any assets. Restart the game to discover imported packages or apply changes to official mods. Official packages are enabled by default on a fresh install. To build the official mods, clone their repositories beside this checkout or set `BLACKOUT_PACKAGES_DIR` to their parent directory. The game also builds on its own.

The package repositories are `blackout-core`, `blackout-ui`, `blackout-graphics`, `blackout-input`, `blackout-interface`, `blackout-gameplay`, and `blackout-development`. Blackout UI requires Blackout Core. The [mod author guide](docs/native-mods.md) covers the manifest, dependency ranges and native hook API.

## Features
### Display
- **Monitor** - Picks the monitor the game shows on, for Fullscreen and Borderless (and where Windowed opens). Lists every connected monitor by its Windows number and desktop resolution.
- **Display Mode** - Switch between Fullscreen, Borderless and Windowed.
- **Resolution** - Lists every mode your monitor reports and defaults to your desktop resolution, replacing the original 640x480 resolution.
- **Render Resolution** - Renders the game at 20% to 200% of the output resolution, allowing supersampling or downscaling independent of the window size.
- **Field of View** - Sets the horizontal field of view during gameplay from 45 to 140 degrees, with 70 being the game's default.
- **Viewmodel Field of View** - Adjusts the first-person weapon and arms field of view.
- **Max Frame Rate** - Caps the frame rate to your monitor's refresh rate or a custom value, or removes the cap entirely, replacing the Xbox's 30 FPS limiter.
- **V-Sync** - Reduces screen tearing.
- **HDR Output** - Enables HDR10 output on displays with Windows HDR turned on, detected automatically. Highlights extend up to the display's peak brightness.
- **FPS Counter** - Displays the frame rate on screen.
- **FMV Scale** - Choose between Fill, which zooms the 4:3 FMVs to fill widescreen displays, and 4:3, which keeps them at their original aspect ratio.
- **Colour Blind Mode** - Adjusts the colours for Protanopia, Deuteranopia or Tritanopia.

### Graphics
- **Multisample Antialiasing (MSAA)** - Enables 2x, 4x or 8x MSAA to smooth jagged edges while preserving a sharp image.
- **Subpixel Morphological Antialiasing (SMAA)** - Enables SMAA to smooth jagged edges across the whole frame with a softer image. SMAA also smooths alpha-tested edges such as fences and foliage, and can be combined with MSAA.
- **Anisotropic Filtering** - Forces the selected anisotropic filtering level on all textures.
- **Draw Distance** - Increases the level of detail and draw distances past the game's values: 2x, 4x, 8x, 12x or 16x.
- **Ambient Occlusion** - Adds screen space ambient occlusion, creating soft contact shadows where surfaces meet. Choose between SSAO and GTAO.
- **Reload Blur** - Toggles the blur effect while reloading.

### Textures
- **Texture Replacement** - Replaces the game's textures with the `.dds` or `.png` images in the `textures\replacement` folder beside the exe.
- **Texture Dumping** - Saves every texture the game uses into the `textures\dumps` folder beside the exe.
- **Dump Format** - Choose between PNG or DDS, which keeps the original compression and mipmaps.

### Input
- **Mouse and Keyboard** - Full keyboard and mouse support with raw input, adjustable horizontal and vertical sensitivity, inverted look and rebindable controls.
- **Controller** - Controller with SDL3 support and additional features.
- **Gyro Aiming** - Adds gyro aiming for controllers with motion sensors, such as the DualSense, DualShock 4 and Switch Pro Controller, with adjustable sensitivity. Works together with the right stick.

### General
- **Skip Intro** - Skips the intro logos.
- **Pause On Focus Loss** - Pauses the game and its sound while the window is in the background or minimized.

### Miscellaneous
- **Custom Menu Cursor** - Place a `cursor.png` (or `cursor.dds`) beside the exe to replace the Windows arrow in the game's menus.

## System Requirements
### Minimum
- **OS**
  - Windows 10 64-bit
- **CPU** with 2 cores and support for SSE4.2 and POPCNT
  - Intel Nehalem (Intel Core 1st Generation)
  - AMD Bulldozer (AMD FX series)
- **GPU** with support for Direct3D 12
  - NVIDIA GeForce GT 630 (Kepler)
  - AMD Radeon HD 7750
  - Intel HD Graphics 510 (Skylake)
- **Memory**
  - 4 GB
- **Storage**
  - 3 GB for the game files, the compiled game code and saves

## Building
### 1. Clone the Repository
Clone this repository using [Git](https://git-scm.com/).
```
git clone https://github.com/TGP482/BLACK-XBERecomp.git
```

### 2. Add the Required Game Files
Place your extracted game data files in the `assets` folder. `default.xbe` from the USA release must be there, with the rest of the game's files beside it.


### 3. Install Dependencies
The output is a Windows x64 executable on either build host. Linux builds use
Clang and the Microsoft headers/libraries supplied by xwin; they can be run
through Proton. Wine/Proton is not needed to compile.

#### Windows
Install [Visual Studio 2022](https://visualstudio.microsoft.com/downloads/) and select the following **Workloads** and **Individual components**:
- Desktop development with C++
- C++ Clang tools for Windows
- C++ CMake tools for Windows

> [!TIP]
> `build.bat` offers to install the Clang and CMake components for you if they're missing.

#### Linux
Install Git, CMake 3.25 or newer, Make, a native C/C++ compiler, and LLVM with
`clang-cl`, `lld-link`, `llvm-lib`, `llvm-rc`, and `llvm-mt` on `PATH`.
Install [xwin](https://github.com/Jake-Shadle/xwin) using Cargo or a release binary,
then download the Windows x64 SDK and CRT (the command accepts Microsoft's license):

```sh
cargo install xwin --locked
xwin --accept-license --cache-dir "$HOME/.cache/xwin" splat --output "$HOME/.local/share/xwin"
export XWIN_ROOT="$HOME/.local/share/xwin"
```

### 4. Build the Project
#### Windows
- Run `build.bat`. The first build recompiles the entire game and can take 30 to 90 minutes on weaker systems.
- When it finishes, run `out\build\release\BLACK.exe`.

#### Linux
With the USA game files extracted into `assets` as described above:

```sh
cmake --preset linux-release
cmake --build --preset linux-release --parallel 2
```

Increase `--parallel` if memory permits. The build compiles a native Linux
`xbe_recomp` to generate C++, then uses `clang-cl` and `lld-link` to produce
`out/build/linux-release/BLACK.exe` and `Black.dll`. Add `BLACK.exe` to Steam as
a non-Steam game and select Proton in its Compatibility settings. Keep `Black.dll`
beside the executable; the runtime finds the repository's `assets` directory.
Proton's built-in `d3dcompiler_47` is supported: the renderer converts the SDK's
FXC-specific infinity literals to bit-exact HLSL `asfloat` expressions before
compilation. No Microsoft shader compiler DLL is needed under Proton. If your
prefix already overrides that DLL, select the built-in compiler in Steam's launch options:

```sh
WINEDLLOVERRIDES="d3dcompiler_47=b" %command%
```

For a standalone Proton folder, copy both binaries and the full `assets` directory.
A Windows distribution still uses the runtime DLLs listed in `release.bat`,
including the x64 Microsoft shader compiler from the Windows SDK's `Redist/D3D/x64`
directory. xwin supplies build headers and libraries, not that runtime DLL.

The Linux preset does not bundle Windows LLVM executables: the game DLL is already
compiled. To make a distribution that can recompile on first launch, configure with
`-DBLACK_BUNDLE_COMPILER=ON -DBLACK_WINDOWS_LLVM_BIN=/path/to/windows/llvm/bin`
and include the compiler folder and runtime DLLs described in `release.bat`.
Do not substitute Linux LLVM binaries in that folder.

Both builds use the pinned XboxXBE-Recomp SDK revision. A local `sdk` directory
or sibling `XboxXBE-Recomp` checkout overrides the download; use revision
`91146ff6e2a218b19c1109dc665d06020472ab57` for those checkouts too. Build orchestration
lives in `cmake/XbeRecomp.cmake` so host tools and target tools stay separate without
patching the SDK. `BLACK_HOST_C_COMPILER` and `BLACK_HOST_CXX_COMPILER` can override
the native compilers used during a cross-build.

### BLACK HD Reimagined textures
The optional PS2 pack works through portingpete's checked Xbox texture map.
Download and extract the pack separately, then install its mapped images:

```sh
python -m pip install "Pillow>=11.2"
python tools/install_hd_textures.py --pack /path/to/BLACK_HD_Reimagined_Texture_Pack --game out/build/linux-release
```

`--game` is the folder containing `BLACK.exe`. This works on Windows and Linux.
The installer copies images by default; `--symlink` avoids the extra disk space
where symlinks are supported, but the extracted pack must remain in place.
Single-level DXT5 files receive a complete mip chain in the installed copy,
including in symlink mode. The source pack and original top-level bytes stay unchanged.
To repair an existing installation, run `python tools/texture_mipmaps.py /path/to/game/textures/replacement`.
Enable **Texture Replacement** in the graphics menu, or set `custom_textures = true`
in `black.toml` while the game is closed. Restart after installing the pack.

The adapter checks the original Xbox texture bytes, dimensions and format against
[portingpete's mapping](https://github.com/portingpete/Black-2006-Recomp/blob/2c0e82d5c3bb2e60d54dc236e48f7d15118db06c/textures/black-hd-reimagined.map).
It covers 1,161 game textures using 1,007 pack files. Unmatched textures stay original;
normal native replacements take priority. No visual guessing runs during gameplay.
PS2 half-range alpha is detected from averaged mip data and expanded before
upload, following the reference port, so cutout tree textures retain their tops.
The map and its MIT notice are in `textures/`; the HD images belong to
**HD REIMAGINED** and are not distributed with this repository. The pack's ReShade
preset is separate and is not installed by this script.

### Experimental DXR
DXR is optional and off by default at build time. Install a build-host
[DirectX Shader Compiler (DXC)](https://github.com/microsoft/DirectXShaderCompiler/releases),
then enable it:

```sh
cmake --preset linux-release -DBLACK_ENABLE_DXR=ON -DBLACK_DXC=/path/to/dxc
cmake --build --preset linux-release --parallel 2
```

On Windows, use the `release` preset and a Windows `dxc.exe` path instead.
DXC compiles the compute shaders into the executable. No DXC DLL is needed at
runtime, and raster shaders still work with Proton's built-in `d3dcompiler_47`.
The GPU and driver must expose DXR 1.1 and Shader Model 6.5. Unsupported devices
keep the raster renderer; the ray-tracing settings are disabled.

The graphics menu has independent toggles under **Ray Tracing (Experimental)**.
They share a BLAS/TLAS built from the frame's captured opaque triangles and are
off by default:

- **Ambient occlusion:** hemisphere rays with depth- and normal-aware filtering.
- **Shadows:** multiple rays toward a finite-size sun for soft edges. Sun direction,
  angular radius and neutral/warm color are adjustable. This test light does not
  reconstruct all game lights or replace its baked lighting. Named Moon/Sun
  placements are read from the map, including the three Treneska moon meshes.
  The closest outdoor unit selects the placement, even while it is off-screen.
  Levels without a recognized celestial mesh use the adjustable test light.
- **Reflections:** geometry intersections with color from the current scene image.
  Only environment-mapped draws are eligible; ordinary diffuse surfaces stay matte.
  This is a conservative material mask, not recovered roughness data.
- **Light shafts:** ray-marched scattering with geometry visibility toward the sun.
  Window openings admit light; opaque walls block it. After a successful RT
  volumetric pass, the authored shaft meshes in the quarter-resolution light
  buffer are suppressed; smoke and particle passes remain. Disabling RT
  volumetrics restores the original shafts. Brightness, density and range can be
  adjusted live in F10. Defaults are 3.0 incoming-light intensity, 0.012 density
  and an 80-unit range; the trace sample budget still follows the quality preset.
- **Global illumination:** one diffuse bounce, with ray hits sampling visible scene
  color. Off-screen or hidden hit colors are rejected, so this is not a complete
  world-space lighting solution.

**Quality** defaults to **Performance**: half width/height, four AO rays, four shadow
rays, one GI ray and twelve volumetric steps per sample. **Quality** keeps half
resolution with six AO rays, eight shadow rays, two GI rays and twenty-four volume
steps. **Native Resolution** uses full resolution with eight AO rays, sixteen shadow
rays, four GI rays and thirty-two volume steps. Only enabled effects incur their
ray costs. Volumetric steps scale with the camera-to-surface distance, up to
the selected budget, so nearby ground does not use the full far-distance count.
Filtering preserves the full-resolution scene textures. At the two half-resolution
presets, volumetrics use another factor of two in each dimension and a wider
5x5 depth-aware reconstruction filter on the populated volume grid; AO and surface shading retain their resolution.

**Debug View** isolates AO, shadow visibility, reflections, light shafts and GI,
and shows surface normals, reflection ray directions, hit distances and the
reflection material mask. Direction views encode XYZ as RGB; they are diagnostics
of the traced rays, not a free-camera view of ray line segments. Hit distance is
normalized by the reflection range (black means no hit). The material mask shows
cyan for captured glass, green for opaque reflective surfaces, gray for matte surfaces and magenta for exclusions. Glass direction and distance refer to the pane rather than the opaque depth behind it. Volume Coverage shows green where coarse fog samples reconstruct the pixel and red where extra depth reconstruction is needed. Glass Hit Coverage shows green for a ray hit with captured material, yellow for a ray miss using the original environment map, and magenta for a hit with missing material data. Black pixels are not glass receivers.

This is an experimental rendering path. Geometry culled by the game is absent.
Depth-writing cutout foliage is captured with UVs and opacity; volumetric rays
sample its texture alpha so gaps stay open. Reflection rays also test cutout alpha.
Surface AO, GI and direct shadows retain their opaque-geometry path to keep foliage traversal costs bounded. General transparent surfaces and
first-person draws are excluded. The effects run after the alpha draw list.
Capture is capped at 524,288 triangles per frame, with 128 reserved alpha textures and
128 opaque material textures. Reflections capture UVs, vertex color and supported
lightmaps to shade hits independently of screen color. Verified glass and metal
shaders have RT receiver paths; other materials can retain native reflections.
Geometry culled by the game is still missing from the ray scene. RT effects do
not yet have a temporal denoiser.

Matching geometry layouts use BLAS refits by default. Layout changes, buffer
replacement and periodic refreshes trigger full rebuilds. Set `BLACK_DXR_REFIT=0`
to force full rebuilds for comparison.
Logs report DXR availability, active effects and the actual GPU capture count.
Set `BLACK_DXR_PROFILE=1` before launch to log GPU time for vertex conversion,
acceleration-structure building, ray tracing and compositing. Timing readback uses
the existing frame fences; it does not wait for the GPU on each measurement.
The standalone [GPU regression test](tests/dxr/README.md) exercises each effect,
their combined output, empty geometry and stencil exclusions without game assets.

### Fast first-mission testing
Set `BLACK_TEST_MISSION=1` to initialize controller 0 through the game's Press
Start handler, skip non-background movies, and enter the first mission through
the normal loader. For Steam/Proton, use this launch option:

```sh
BLACK_TEST_MISSION=1 WINEDLLOVERRIDES="d3dcompiler_47=b" %command%
```

On Windows, set `BLACK_TEST_MISSION=1` in the environment before starting the game.
Set `BLACK_TEST_LEVEL=1` alongside `BLACK_TEST_MISSION=1` to start Treneska Border
Crossing instead. The default is level 0; installed level IDs are 0, 1, 3–8.
The shortcut runs once per launch and does not change the saved intro settings.
Use a separate copy of the executable, game DLL and assets for repeated tests so
the game's normal saves stay separate. To test all five effects together, set these keys
in that copy's `black.toml`:

```toml
ambient_occlusion = 0
raytraced_ao = true
raytraced_reflections = true
raytraced_shadows = true
raytraced_volumetrics = true
raytraced_gi = true
raytracing_debug = 0
raytracing_quality = 0
```

### Debug controls

F6 toggles a free camera during gameplay. Use WASD and the mouse to fly,
Space/Ctrl to move up/down, and Shift to move faster. F6 returns to the player;
the player stays in place while the world continues running.

F7 opens the debug panel. It adjusts flight speed, loads any installed campaign
mission from its start, and spawns the current level's loaded pickups three units
in front of the camera. Pickups are listed by name, with variant IDs for duplicates. Entries without a loaded model or weapon definition are hidden. Spawning
uses the game's recycling policy when the pickup pool fills; it does not increase
the number of simultaneous pickups.
Loading a mission discards the current unsaved run. F10 still opens settings.


### Experimental FSR presentation

Build with `BLACK_ENABLE_FSR=ON` and `BLACK_FSR_SDK` pointing to an official AMD
FSR SDK checkout. Place `amd_fidelityfx_upscaler_dx12.dll` beside `BLACK.exe`.
Open F10 settings to choose Quality, Balanced or Performance and an installed
provider. These modes use resolution ratios of 1.5, 1.7 and 2; the HUD is drawn
at output resolution. FSR Render Scale overrides the preset with 25–100% per-axis
resolution in 5% steps; PRESET restores the selected quality ratio. FSR Sharpness
controls the optional sharpening pass from 0–100% (default 33%; 0 disables it).
These settings are saved as `fsr_render_percent` (0 means preset) and
`fsr_sharpness`. Scale changes reset temporal history. FSR is off by default.

The provider list comes from the DLL. An unavailable saved version keeps native
rendering until another provider is selected. The tested DLL exposes `3.1.6`,
`4.1.1 *` and `2.3.4`; it does not expose 4.1.2. SDK version numbers alone do not
establish which providers or hardware algorithms are available.

Camera motion is supplied for world geometry. First-person pixels use zero
camera motion and a composition mask. A reactive mask covers the main transparent
draw list. Animated-object vectors and later transparent passes are still missing;
color/HDR handling and other levels need broader validation.

For diagnostics, `BLACK_FSR_DLL` overrides the DLL path and `BLACK_FSR_PROVIDER`
overrides the provider by its exact name. `BLACK_FSR_PROFILE=1` logs GPU timings.
The legacy `BLACK_FSR_PRESENT=1` path uses a fixed 4/3 enlargement when the saved
quality setting is off; add `BLACK_FSR_JITTER=1` for jitter in that test mode.
`BLACK_FSR_TEST=1` without presentation retains off-screen validation.

### Raster effects and hybrid rendering

The rendering preset offers **Shaders (RT off)** and **Hybrid (choose RT effects)**.
Hybrid starts with the RT switches off; enable individual effects in F10 settings.
Raster effects include shadow maps, volumetric lighting, local lights, screen-space
reflections and diffuse bounce. Persistent firelights average nearby flame particles
and smooth their position and intensity; short flashes remain immediate.

Shadow maps currently use geometry submitted by the game. Off-screen culling can
remove shadow casters. Extending native culling was rolled back because of its
performance cost, so view-dependent shadows remain a known limitation.

For an optimized build without flight, spawning, level selection or test boot:

```sh
cmake --preset linux-release -DBLACK_ENABLE_LTO=ON -DBLACK_ENABLE_DEBUG_TOOLS=OFF
cmake --build --preset linux-release --parallel 2
```

On Windows, use the `release` preset with the same options. LTO support is checked
at configure time. Normal startup requires no test environment variables. Leave
`BLACK_TEST_MISSION`, `BLACK_TEST_LEVEL` and `XBE_CAPTURE_DIR` unset for normal play.
