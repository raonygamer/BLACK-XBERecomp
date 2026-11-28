#pragma once
#include <iterator>

namespace controller {
enum class AimMode { Linear, Detent, Constant, Off };
enum class FireMode { Kick, Vibration, Resistance, Off };
struct TriggerProfile {
    int aim, fire, recoil, duration;  // strengths in percent, duration in percent of the shot interval
    int aim_point, fire_point;  // percent of physical travel
    AimMode aim_mode = AimMode::Linear;
    FireMode fire_mode = FireMode::Kick;
    bool follow_resistance = true;
};
struct Weapon {
    const char* key;
    const char* label;
    TriggerProfile defaults;
};
inline constexpr int kWA2000 = 2;
// Registry order used by the weapon constructor at 0x1C9FAF.
inline constexpr Weapon weapons[] = {
    {"dc3_elite", "DC3 ELITE", {12, 30, 55, 35, 12, 30}},
    {"spas12", "SPAS 12", {22, 62, 95, 14, 22, 55}},
    {"wa2000", "WA2000", {85, 48, 90, 7, 10, 45, AimMode::Detent}},
    {"uzi", "UZI", {9, 18, 45, 55, 10, 25}},
    {"g36c", "G36C", {14, 30, 58, 48, 16, 35}},
    {"ak47", "AK 47", {18, 42, 72, 48, 18, 42}},
    {"rpg", "RPG", {28, 70, 100, 9, 25, 65}},
    {"m203", "M203", {21, 48, 82, 42, 20, 50}},
    {"mac10_elite", "MAC10 ELITE", {8, 15, 48, 50, 10, 24}},
    {"p90", "P90", {10, 20, 42, 55, 12, 28}},
    {"m249", "M249", {26, 50, 80, 60, 22, 50}},
    {"magnum", "MAGNUM", {17, 60, 92, 30, 18, 52}},
    {"m16", "M16", {14, 32, 56, 45, 16, 35}},
    {"remington870", "REMINGTON 870", {24, 65, 100, 12, 24, 58}},
    {"glock", "GLOCK", {9, 24, 44, 28, 10, 28}},
    {"mp5", "MP5", {10, 22, 48, 50, 12, 30}},
    {"m16a2", "M16 A2", {15, 36, 63, 45, 16, 38}},
};
inline constexpr int weapon_count = int(std::size(weapons));
TriggerProfile Profile(int weapon);
void SetProfile(int weapon, TriggerProfile profile);
void ResetProfiles();
}
