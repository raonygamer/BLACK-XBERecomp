#pragma once
#include <cstdint>

namespace blackout {
// Coordinates are relative to a native HUD frame 480 units high.
// The host keeps the canvas valid for the duration of Draw.
struct CaptionCanvas {
    void* Context;
    float Width;
    std::uint32_t ScalePercent;
    bool Emphasis, Background;
    float (*Measure)(void*, const char*, float);
    void (*Text)(void*, const char*, float, float, float, float, float);
    void (*Rectangle)(void*, float, float, float, float, float, float);
};
struct CaptionRenderer {
    bool (*Prepare)(bool includeEnemies);
    void (*Draw)(const CaptionCanvas&);
};
inline constexpr char CaptionService[] = "hud.caption-layout.1";
}
