#pragma once
#include <array>
#include <cstdint>

namespace blackout {
struct TriggerGauge {
    float Travel;
    float Actuation;
    bool Pressed;
    bool Kickback;
    std::array<float, 10> Resistance;
};
struct ControlCanvas {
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
};
struct ControlHUD { void (*Draw)(const ControlCanvas&); };
inline constexpr char ControlHUDService[] = "hud.controls.2";
}
