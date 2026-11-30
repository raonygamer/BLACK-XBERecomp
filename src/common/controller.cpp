#include "common/controller.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>

namespace controller {
namespace {
std::mutex binding_mutex;
std::string bindings = kDefault;
enum Family { Generic, Xbox, PlayStation, DualSense, Nintendo };
std::atomic<Family> family{Generic};
constexpr Prompt xbox[] = {
    {"A","button-a"},{"B","button-b"},{"X","button-x"},{"Y","button-y"},
    {"RB","RB"},{"LB","LB"},{"LT","LT"},{"RT","RT"},
    {"UP","xbox-dpad-u"},{"DOWN","xbox-dpad-d"},{"LEFT","xbox-dpad-l"},{"RIGHT","xbox-dpad-r"},
    {"START","start"},{"BACK","select"},{"LS","analog-l-cl"},{"RS","analog-r-cl"}
};
constexpr Prompt sony[] = {
    {"CROSS","button-cross"},{"CIRCLE","button-circle"},{"SQUARE","button-square"},{"TRIANGLE","button-triangle"},
    {"R1","R1"},{"L1","L1"},{"L2","L2"},{"R2","R2"}
};
constexpr Prompt nintendo[] = {
    {"B","button-b"},{"A","button-a"},{"Y","button-y"},{"X","button-x"},
    {"R","R"},{"L","L"},{"ZL","ZL"},{"ZR","ZR"}
};
int Physical(char c) { return int(std::find(kDefault,kDefault+16,c)-kDefault); }
uint64_t Now() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
std::mutex effect_mutex;
constexpr auto Defaults() {
    std::array<TriggerProfile, weapon_count> profiles{};
    for (int i = 0; i < weapon_count; ++i) profiles[i] = weapons[i].defaults;
    return profiles;
}
auto profiles = Defaults();
int equipped = -1;
TriggerGauges input_gauges;
uint64_t equipped_until = 0, shot_sequence = 0;
uint32_t kick_ms = 0;
void SelectWeapon(int weapon) {
    if (weapon != equipped) kick_ms = 0;
    equipped = weapon;
    equipped_until = Now() + 200;
}
std::atomic<bool> raw_skip[4]{};
std::atomic<AimTrigger> aim_sample{AimTrigger{}};
std::atomic<int> active_port{0};
std::atomic<SDL_JoystickID> active_id{0};
std::atomic<SDL_JoystickID> feedback_device{0};
// DualSense positional feedback has ten travel zones and eight force levels.
void Resistance(uint8_t* out, int strength, int point, AimMode mode) {
    if (!strength || mode == AimMode::Off) return;
    // Start the wall in the travel zone preceding the selected activation point.
    int start = std::clamp((point - 1) / 10, 0, 9);
    uint16_t zones = 0;
    uint32_t forces = 0;
    for (int i = 0; i < 10; ++i) {
        bool midpoint = mode == AimMode::Detent && i == 4;
        if (i < start && !midpoint) continue;
        int percent = strength;
        if (mode == AimMode::Linear) percent = percent * (i - start + 1) / (10 - start);
        if (mode == AimMode::Detent && !midpoint) percent /= 6;
        int level = std::max(1, (percent * 8 + 50) / 100);
        zones |= uint16_t(1 << i);
        forces |= uint32_t(level - 1) << (3 * i);
    }
    if (!zones) return;
    out[0] = 0x21;
    out[1] = uint8_t(zones);
    out[2] = uint8_t(zones >> 8);
    for (int i = 0; i < 4; ++i) out[3+i] = uint8_t(forces >> (8*i));
}
void FireEffect(uint8_t* out, const TriggerProfile& profile, bool firing, bool held_past_break) {
    if (profile.fire_mode == FireMode::Off) return;
    auto force = [](int percent) { return uint8_t((percent * 255 + 50) / 100); };
    if (firing && profile.recoil && profile.fire_mode == FireMode::Vibration) {
        out[0] = 0x06;
        out[1] = 15;
        out[2] = 63;
        out[3] = force(profile.recoil);
    } else if (firing && profile.recoil && profile.fire_mode == FireMode::Kick) {
        // Move the resistance wall forward for this shot, then release it.
        out[0] = 0x01;
        out[1] = 0;
        out[2] = force(profile.recoil);
    } else if (profile.fire && !(held_past_break && profile.fire_mode == FireMode::Kick && profile.recoil && profile.duration)) {
        // The wall is felt on the pull. Once it breaks, leave the motor unloaded between kicks.
        Resistance(out, profile.fire, profile.fire_point, AimMode::Constant);
    }
}
bool SDLCALL DeviceInput(void*, SDL_Event* event) {
    if (event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) active_id = event->gbutton.which;
    if (event->type == SDL_EVENT_GAMEPAD_AXIS_MOTION && std::abs(int(event->gaxis.value)) > 16384)
        active_id = event->gaxis.which;
    return true;
}
SDL_Gamepad* ActiveGamepad() {
    if (auto id = active_id.load()) {
        if (auto* pad = SDL_GetGamepadFromID(id)) return pad;
    }
    return SDL_GetGamepadFromPlayerIndex(0);
}
}

std::string Layout() {
    std::lock_guard lock(binding_mutex);
    return bindings;
}
void Load(const std::string& layout) {
    auto sorted = layout;
    std::sort(sorted.begin(), sorted.end());
    std::lock_guard lock(binding_mutex);
    bindings = sorted == kDefault ? layout : kDefault;
}
int Capture::Poll(bool cancel) {
    SDL_LockJoysticks();
    auto* pad = ActiveGamepad();
    constexpr SDL_GamepadButton buttons[] = {
        SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
        SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
        SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_INVALID,
        SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
        SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_BACK,
        SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK
    };
    int pressed = -1;
    if (pad) {
        for (int i = 0; i < 16; ++i) {
            bool down = i == 6 || i == 7
                ? SDL_GetGamepadAxis(pad, i == 6 ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8192
                : SDL_GetGamepadButton(pad, buttons[i]);
            if (down) { pressed = i; break; }
        }
    }
    SDL_UnlockJoysticks();
    if (cancel) finishing = true;
    if (pressed < 0) {
        armed = true;
        done = finishing;
    } else if (armed && !finishing) {
        finishing = true;
        return pressed;
    }
    return -1;
}

void Bind(int action, int physical) {
    std::lock_guard lock(binding_mutex);
    if (action < 0 || action >= 16 || physical < 0 || physical >= 16) return;
    std::swap(bindings[action], bindings[bindings.find(kDefault[physical])]);
}
void Remap(input::Pad& pad) {
    std::lock_guard lock(binding_mutex);
    if (bindings == kDefault) return;
    const auto physical = pad;
    pad.buttons = 0;
    for (int i = 0; i < 16; ++i) {
        int source = Physical(bindings[i]);
        uint8_t pressure = source < 8 ? physical.analog[source] : ((physical.buttons >> (source-8)) & 1) * 255;
        if (i < 8) pad.analog[i] = pressure;
        else if (pressure >= 32) pad.buttons |= 1u << (i-8);
    }
}
void ReadMenuButtons(int port, const input::Pad& physical) {
    if (port >= 0 && port < 4)
        raw_skip[port] = physical.connected && (physical.analog[0] > 32 || (physical.buttons & 0x10));
}
bool SkipHeld(int port) { return raw_skip[port].load(); }
void ApplyTriggerPoints(int port, input::Pad& pad, bool gameplay) {
    if (port < 0 || port >= 4) return;
    bool active = pad.buttons || std::any_of(std::begin(pad.analog), std::end(pad.analog),
        [](uint8_t value) { return value != 0; });
    if (pad.connected && active) active_port = port;

    int feedback = 0;
    if (gameplay && pad.connected && family == DualSense) {
        SDL_LockJoysticks();
        auto* device = SDL_GetGamepadFromPlayerIndex(port);
        if (device && device == ActiveGamepad() && SDL_GetGamepadID(device) == feedback_device.load())
            feedback = int(SDL_GetNumberProperty(SDL_GetJoystickProperties(SDL_GetGamepadJoystick(device)),
                                                  "black.dualsense.trigger_feedback", 0));
        SDL_UnlockJoysticks();
    }
    auto layout = Layout();
    std::lock_guard lock(effect_mutex);
    struct Gates {
        int weapon = -1;
        int aim_origin = 0;
        char sources[2]{};
        bool pressed[2]{};
    };
    static Gates ports[4];
    auto& gates = ports[port];
    int weapon = gameplay && pad.connected ? equipped : -1;
    if (weapon != gates.weapon) {
        gates = {};
        gates.weapon = weapon;
    }
    TriggerGauges gauges{};
    for (int i = 0; i < 2; ++i) gauges[i].travel = pad.analog[6+i] / 255.f;
    AimTrigger sample;
    for (int action = 0; action < 2; ++action) {
        char source = layout[action ? 7 : 15];
        if (gates.sources[action] != source) gates.pressed[action] = false;
        gates.sources[action] = source;
        if (!pad.connected || (source != '6' && source != '7')) continue;
        int axis = source - '0';
        int raw = pad.analog[axis];
        bool down = raw > 0;
        float zoom = raw / 255.f;
        if (weapon >= 0 && weapon < weapon_count) {
            const auto& profile = profiles[weapon];
            int point = action ? profile.fire_point : profile.aim_point;
            int threshold = std::max(1, (point * 255 + 99) / 100);
            int bit = axis == 6 ? 1 : 2;
            bool use_load = profile.follow_resistance && (feedback & bit) &&
                (action ? profile.fire && profile.fire_mode != FireMode::Off
                        : profile.aim && profile.aim_mode != AimMode::Off);
            // Once pressed, recoil can move the wall. Only finger travel rearms it.
            down = gates.pressed[action] ? raw >= std::max(1, threshold - 5)
                                         : raw >= threshold && (!use_load || (feedback & (bit << 2)));
            if (!action && down) {
                // A delayed motor-load report can move the effective break past the configured point.
                // Latch it for the entire pull so later load fluctuations cannot move zoom.
                if (!gates.pressed[action]) gates.aim_origin = use_load ? raw : threshold;
                const int origin = gates.aim_origin;
                if (raw == 255) zoom = 1;
                else if (raw <= origin) zoom = 0;
                else if (weapon == kWA2000 && origin < 128 && raw < 128)
                    zoom = 0.5f * (raw - origin) / (128 - origin);
                else if (weapon == kWA2000 && origin < 128)
                    zoom = 0.5f + 0.5f * (raw - 128) / 127;
                else zoom = float(raw - origin) / (255 - origin);
            }
            gauges[axis - 6].actuation = (!action && down ? gates.aim_origin : threshold) / 255.f;
            gauges[axis - 6].pressed = down;
            pad.analog[axis] = down ? 255 : 0;
        }
        gates.pressed[action] = down;
        if (!action) sample = {down ? zoom : 0.f, down};
    }
    if (active_port == port) {
        aim_sample = sample;
        input_gauges = gauges;
    }
}
AimTrigger ReadAimTrigger() { return aim_sample.load(); }
Prompt Button(int action) { return PhysicalButton(Physical(Layout()[action])); }
Prompt PhysicalButton(int i) {
    Family type = family.load();
    if (type == Nintendo) {
        if (i < 8) return nintendo[i];
        if (i == 12) return {"+","button-plus"};
        if (i == 13) return {"-","button-minus"};
    }
    if (type == DualSense || type == PlayStation) {
        if (i < 8) return sony[i];
        if (i == 14) return {"L3","analog-l-cl"};
        if (i == 15) return {"R3","analog-r-cl"};
        if (i == 12) return {"OPTIONS",type == DualSense ? "button-options-ps5" : "button-options-ps"};
        if (i == 13) return type == DualSense ? Prompt{"CREATE","button-share-ps5"} : Prompt{"SHARE","button-share-ps"};
    }
    return xbox[i];
}
const char* DeviceIcon() {
    constexpr const char* icons[] = {"gamepad","gamepad-xbox360","gamepad-ds4","gamepad-dualsense","switch"};
    return icons[family.load()];
}
TriggerProfile Profile(int weapon) {
    std::lock_guard lock(effect_mutex);
    return profiles.at(weapon);
}
void SetProfile(int weapon, TriggerProfile profile) {
    std::lock_guard lock(effect_mutex);
    profiles.at(weapon) = profile;
}
void ResetProfiles() {
    std::lock_guard lock(effect_mutex);
    profiles = Defaults();
}
void Equipped(int weapon) {
    std::lock_guard lock(effect_mutex);
    SelectWeapon(weapon);
}
void Shot(int weapon, float interval) {
    if (!std::isfinite(interval) || interval <= 0 || weapon < 0 || weapon >= weapon_count) return;
    std::lock_guard lock(effect_mutex);
    SelectWeapon(weapon);
    ++shot_sequence;
    const auto& profile = profiles[weapon];
    float duration = interval * profile.duration * 10.f;
    if (profile.fire_mode == FireMode::Kick && profile.duration > 0) {
        // Give short kicks time to move a held trigger, leaving half a shot cycle for recovery.
        duration = std::max(duration, std::min(45.f, interval * 500.f));
    }
    kick_ms = uint32_t(std::clamp(duration, 0.f, 2000.f));
}
TriggerGauges Update(bool effects) {
    static const bool watching = SDL_AddEventWatch(DeviceInput, nullptr);
    (void)watching;
    SDL_LockJoysticks();
    auto* pad = ActiveGamepad();
    Family type = Generic;
    switch (pad ? SDL_GetGamepadType(pad) : SDL_GAMEPAD_TYPE_UNKNOWN) {
        case SDL_GAMEPAD_TYPE_PS5: type = DualSense; break;
        case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: type = PlayStation; break;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
            type = Nintendo; break;
        case SDL_GAMEPAD_TYPE_XBOX360: case SDL_GAMEPAD_TYPE_XBOXONE: type = Xbox; break;
        default: break;
    }
    family = type;
    using Report = std::array<uint8_t,47>;
    static Report previous{};
    static SDL_JoystickID last_id = 0;
    auto id = type == DualSense ? SDL_GetGamepadID(pad) : 0;
    static uint64_t retry_after = 0, kick_until = 0, recover_until = 0, delivered_shot = 0;
    if (id != last_id) {
        if (auto* old = last_id ? SDL_GetGamepadFromID(last_id) : nullptr) {
            Report clear{};
            clear[0] = 0x0c;
            clear[10] = clear[21] = 0x05;
            SDL_SendGamepadEffect(old, clear.data(), int(clear.size()));
        }
        previous = {};
        recover_until = 0;
        retry_after = 0;
        kick_until = 0;
    }
    if (!effects || id != last_id) feedback_device = 0;
    if (id) {
        Report report{};
        report[0] = 0x0c;
        report[10] = report[21] = 0x05;
        uint64_t now = Now();
        TriggerProfile profile{};
        uint64_t shot;
        uint32_t duration;
        std::array<bool, 2> pressed;
        {
            std::lock_guard lock(effect_mutex);
            shot = shot_sequence;
            duration = kick_ms;
            pressed = {input_gauges[0].pressed, input_gauges[1].pressed};
            if (equipped >= 0 && equipped < weapon_count && now < equipped_until)
                profile = profiles[equipped];
        }
        bool release_first = false;
        bool start_pulse = false;
        bool releasing_kick = false;
        bool pulse_active = false;
        if (effects) {
            auto layout = Layout();
            char aim = layout[15], fire = layout[7];
            if (aim == '6' || aim == '7') Resistance(report.data() + (aim == '7' ? 10 : 21), profile.aim, profile.aim_point, profile.aim_mode);
            if (fire == '6' || fire == '7') {
                int offset = fire == '7' ? 10 : 21;
                bool pending = shot != delivered_shot && duration && profile.duration && profile.recoil;
                // Repeating the same constant-force report leaves the motor pushing continuously.
                release_first = pending && profile.fire_mode == FireMode::Kick && (previous[offset] == 0x01 || now < recover_until);
                start_pulse = pending && !release_first;
                bool firing = duration && !release_first && (start_pulse || now < kick_until);
                FireEffect(report.data() + offset, profile, firing, pressed[fire - '6']);
                pulse_active = report[offset] == 0x01 || report[offset] == 0x06;
                releasing_kick = previous[offset] == 0x01 && !pulse_active;
            }
        }
        if ((report != previous || (shot != delivered_shot && !release_first)) && now >= retry_after) {
            if (SDL_SendGamepadEffect(pad, report.data(), int(report.size()))) {
                if (!release_first) delivered_shot = shot;
                if (start_pulse && pulse_active) kick_until = now + duration;
                else if (!pulse_active) kick_until = 0;
                if (releasing_kick) recover_until = now + 20;
                previous = report;
                feedback_device = effects ? id : 0;
            } else
                retry_after = now + 250;
        }
    }
    last_id = id;
    SDL_UnlockJoysticks();
    std::lock_guard lock(effect_mutex);
    auto gauges = input_gauges;
    if (effects && id) {
        for (int i = 0; i < 2; ++i) {
            const uint8_t* effect = previous.data() + (i ? 10 : 21);
            gauges[i].kickback = effect[0] == 0x01 || effect[0] == 0x06;
            unsigned zones = effect[1] | unsigned(effect[2]) << 8;
            uint32_t levels = effect[3] | uint32_t(effect[4]) << 8 | uint32_t(effect[5]) << 16 | uint32_t(effect[6]) << 24;
            for (int z = 0; z < 10; ++z) {
                if (effect[0] == 0x21 && (zones & (1 << z)))
                    gauges[i].resistance[z] = (1 + ((levels >> (3*z)) & 7)) / 8.f;
                if (gauges[i].kickback)
                    gauges[i].resistance[z] = effect[effect[0] == 0x01 ? 2 : 3] / 255.f;
            }
        }
    }
    return gauges;
}
}
