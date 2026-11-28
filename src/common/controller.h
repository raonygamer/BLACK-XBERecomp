#pragma once
#include <cstdint>
#include <string>
#include "core/input.h"
#include "common/weapon_triggers.h"

namespace controller {
inline constexpr char kDefault[] = "0123456789abcdef";
struct Prompt { const char* label; const char* icon; };
Prompt Button(int action);
Prompt PhysicalButton(int physical);
void ReadMenuButtons(int port, const input::Pad& physical);
bool SkipHeld(int port);
void ApplyTriggerPoints(int port, input::Pad& physical, bool gameplay);
float AimPressure(); // -1 when aim uses a digital button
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
void Update(bool effects);
}
