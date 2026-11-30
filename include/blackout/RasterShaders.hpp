#pragma once

namespace blackout {
struct RasterShaders {
    const char* ScreenEffects;
    const char* Volume;
    const char* Reflections;
    const char* Water;
};
inline constexpr char RasterShaderService[] = "graphics.raster-shaders.1";
}
