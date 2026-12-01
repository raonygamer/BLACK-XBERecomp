#pragma once
#include <array>
#include <cstdint>

namespace blackout
{
    struct TriggerGauge
    {
        float Travel{};
        float Actuation{ -1 };
        bool Pressed{};
        bool Kickback{};
        std::array<float, 10> Resistance{};
    };
    struct ControlCanvas
    {
        float Left, Top, Width, Height;
        int LeftTrigger, RightTrigger;
        bool Keyboard;
        TriggerGauge Gauges[2];
        const char* (*Key)(int action);
        bool (*Icon)(int action, bool keyboard, float x, float y, float size);
        float (*TextWidth)(const char* label, float size);
        void (*Text)(const char* label, float x, float y, float size, std::uint32_t colour);
        void (*Rectangle)(float, float, float, float, std::uint32_t);
        void (*Triangle)(float, float, float, float, float, float, std::uint32_t);
        void (*Line)(float, float, float, float, std::uint32_t, float);

        const char* key(int action) const
        {
            return Key(action);
        }
        bool icon(int action, bool keyboard, float x, float y, float size) const
        {
            return Icon(action, keyboard, x, y, size);
        }
        float textWidth(const char* label, float size) const
        {
            return TextWidth(label, size);
        }
        void text(const char* label, float x, float y, float size, std::uint32_t colour) const
        {
            Text(label, x, y, size, colour);
        }
        void rectangle(float left, float top, float right, float bottom, std::uint32_t colour) const
        {
            Rectangle(left, top, right, bottom, colour);
        }
        void triangle(float x1, float y1, float x2, float y2, float x3, float y3, std::uint32_t colour) const
        {
            Triangle(x1, y1, x2, y2, x3, y3, colour);
        }
        void line(float x1, float y1, float x2, float y2, std::uint32_t colour, float thickness) const
        {
            Line(x1, y1, x2, y2, colour, thickness);
        }
    };
    struct ControlHUD
    {
        void (*Draw)(const ControlCanvas&);

        void draw(const ControlCanvas& canvas) const
        {
            Draw(canvas);
        }
    };
    inline constexpr char ControlHUDService[] = "hud.controls.2";
}
