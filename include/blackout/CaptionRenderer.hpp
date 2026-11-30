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

    float measure(const char* label, float size) const {
        return Measure(Context, label, size);
    }
    void text(const char* label, float x, float y, float size, float tint, float alpha) const {
        Text(Context, label, x, y, size, tint, alpha);
    }
    void rectangle(float x, float y, float width, float height, float tint, float alpha) const {
        Rectangle(Context, x, y, width, height, tint, alpha);
    }
};
struct CaptionRenderer {
    bool (*Prepare)(bool includeEnemies);
    void (*Draw)(const CaptionCanvas&);

    bool prepare(bool includeEnemies) const {
        return Prepare(includeEnemies);
    }
    void draw(const CaptionCanvas& canvas) const {
        Draw(canvas);
    }
};
inline constexpr char CaptionService[] = "hud.caption-layout.1";
}
