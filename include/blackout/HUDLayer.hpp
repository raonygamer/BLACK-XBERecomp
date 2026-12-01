#pragma once
#include <cstdint>

namespace blackout
{
    // Coordinates are relative to a native HUD frame 480 units high.
    // The host keeps the canvas valid for the duration of Draw.
    struct HUDCanvas
    {
        void* Context;
        float Width;
        float (*Measure)(void*, const char*, float);
        void (*Text)(void*, const char*, float, float, float, float, float);
        void (*Rectangle)(void*, float, float, float, float, float, float);

        void (*PlainText)(void*, const char*, float, float, float, float, float);
        void plainText(const char* label, float x, float y, float size, float tint, float alpha) const
        {
            PlainText(Context, label, x, y, size, tint, alpha);
        }
        float measure(const char* label, float size) const
        {
            return Measure(Context, label, size);
        }
        void text(const char* label, float x, float y, float size, float tint, float alpha) const
        {
            Text(Context, label, x, y, size, tint, alpha);
        }
        void rectangle(float x, float y, float width, float height, float tint, float alpha) const
        {
            Rectangle(Context, x, y, width, height, tint, alpha);
        }
    };
    struct HUDLayer
    {
        bool (*Visible)();
        void (*Draw)(const HUDCanvas&);
        bool visible() const
        {
            return Visible();
        }
        void draw(const HUDCanvas& canvas) const
        {
            Draw(canvas);
        }
    };
    // Register under this prefix followed by the module ID. Drawing is ordered by service name.
    inline constexpr char HUDLayerPrefix[] = "hud.layer.";
}
