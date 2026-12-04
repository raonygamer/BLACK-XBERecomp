# Blackout Legacy

> [!IMPORTANT]
> This is the original Blackout, built on Xbox XBE Recomp. It is incomplete, and it probably will never be completed: [Blackout](https://github.com/raonygamer/blackout) now does what it set out to do, faster, by translating the game at run time with [bJIT](https://github.com/raonygamer/bJIT) on the [bKRNL](https://github.com/raonygamer/bKRNL) Xbox kernel, natively on Windows and Linux. This repository stays for reference; the static recompiler and the modding Runtime are on its `xbev3` branch.

Blackout is an unofficial PC recompilation of the original Xbox version of **BLACK** (2006). It uses Xbox XBE Recomp to translate the game code and Direct3D 12 for rendering. The build produces a Windows x64 executable. Linux players can run it through Proton. [Xbox XBE Recomp](https://github.com/TGP482/XboxXBE-Recomp)

## Playing

1. Put the USA or European Xbox game files in `assets/` beside `BLACK.exe`. The launcher accepts a disc image or extracted data. Supply your own copy of the game.
2. Keep the distribution’s `mods/bundled/` folder beside the executable. Launch `BLACK.exe`. Distributions with the compiler can prepare the game DLL on first launch.
3. Open **Options → General** for language and profile settings. **Display** contains Monitor, Camera and, when installed, Graphics. **Interface** contains menu animations, Text and, with the Subtitles mod installed, subtitles. Controller settings are under **Input**. **MOD SETTINGS** holds a tab for each installed mod that keeps its settings there.

4. Use **Options → Mods → Import** to install a versioned `.bmod` or a `.bpack`. The Mods page identifies the selected package and shows when a restart is required.

Shared settings are saved to `data/mods/blackout-runtime/settings.json`. Starting with Runtime 2.10 and bootstrap ABI 4, existing installations import their settings from `black.toml`. Individual mods can also keep their own `preferences.json` under their data folder.

## Source and packages

The host translates and executes the Xbox game and provides its Direct3D renderer. Its Win32 window handles startup, dispatches input to the active Runtime, and displays the compiler or missing-provider dialog when needed. The baseline distribution includes one module, Runtime, pinned at `packages/blackout-runtime/`. Runtime provides the native Mods page, input, audio, display configuration, simulation timing, localization, UI, fonts and cinematic playback. Mod authors use its C++23 SDK. [Blackout Runtime](https://github.com/raonygamer/blackout-runtime) · [Modding guide](https://github.com/raonygamer/blackout-legacy/blob/main/docs/modding/README.md)

Graphics, Gameplay, Development, Subtitles and Enhanced FMVs are independently installable. Blackout Mods can build each one separately or combine them into a versioned pack. Building the host requires only the baseline Runtime and your retail game input. [Blackout Mods](https://github.com/raonygamer/blackout-mods)

Runtime reconstructs the two scalable menu fonts from the bitmap atlases on the player’s US game disc. Options → Interface → Text → Scalable Fonts switches back to the original bitmaps. Mods can register additional TTF or OTF faces through the public font service.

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
git clone --recurse-submodules https://github.com/raonygamer/blackout-legacy.git
cd blackout-legacy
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

For a standalone Proton installation from a local build, keep both binaries, your game assets and the installed `mods/bundled/` directory together. To distribute a first-launch build, use the `blackout-release` target. It writes `BLACK-XBERecomp.zip` at the repository root and packages the host, compiler, SDK and bundled Runtime. Players supply the retail game data. A Windows distribution still uses the runtime DLLs listed in `release.bat`,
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

## License

Original Blackout contributions in this repository are licensed under the GNU General Public License version 3 (GPL-3.0-only). Third-party code and assets retain their respective licenses. [License](LICENSE)
