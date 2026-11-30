#pragma once
#include <array>
#include <cstdint>
#include <string>
#include "core/input.h"
#include "common/input/TriggerProfile.hpp"

namespace controller {
inline constexpr char kDefault[] = "0123456789abcdef";
struct Prompt { const char* label; const char* icon; };
Prompt Button(int action);
Prompt PhysicalButton(int physical);
void ReadMenuButtons(int port, const input::Pad& physical);
bool SkipHeld(int port);
bool ModToggleHeld();
bool ModImportHeld();
bool ModRestartHeld();
void ApplyTriggerPoints(int port, input::Pad& physical, bool gameplay);
struct AimTrigger {
    float zoom = -1;  // -1 for a digital binding, otherwise travel after actuation
    bool pressed = false;
};
AimTrigger ReadAimTrigger();
const char* DeviceIcon();
std::string Layout();
void Load(const std::string& layout);
void Bind(int action, int physical);
struct Capture {
    bool armed = false;
    bool finishing = false;
    bool done = false;
    // Returns a single physical button once. Waits for release before returning control to the menu.
    int Poll(bool cancel);
};
void Remap(input::Pad& pad);
void Equipped(int weapon);
void Shot(int weapon, float interval);
struct TriggerGauge {
    float travel = 0;
    float actuation = -1;  // only aim and fire have weapon-specific gates
    bool pressed = false;
    bool kickback = false;
    std::array<float, 10> resistance{};
};
using TriggerGauges = std::array<TriggerGauge, 2>;  // left, right
TriggerGauges Update(bool effects);
}
