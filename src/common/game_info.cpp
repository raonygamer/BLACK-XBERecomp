#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "mods/lifecycle/ModManager.hpp"
#include "common/controller.h"
#include "audio/output.h"
#include "common/menu.h"
#include "common/debug.h"
#include "common/monitor.h"
#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "core/log.h"

namespace game {

namespace {

constexpr uint32_t kHostApplyDisplay = WM_APP + 1;  // main.cpp's kApplyDisplay
constexpr intptr_t kKeyWasDown = 1 << 30;  // WM_KEYDOWN lParam: a held key's repeat

// the panel shows the system arrow, the game's menus their own cursor, play none
HCURSOR WindowCursor() {
    if (app::MenuOpen() || debug::panel) return LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
    if (input::CursorShown()) return static_cast<HCURSOR>(app::CursorImage());
    return nullptr;
}

// the panel's keys and the mouse; F3 and the display mode stay with the host
bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    using namespace app;
    switch (msg) {
        case WM_DESTROY: mods::Shutdown(); break;
        case WM_CREATE:
            UpdateSplashMonitor();
            UpdateWindowMonitor(hwnd);
            break;
        case kHostApplyDisplay:
            UpdateWindowMonitor(hwnd);
            break;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (mods::Service("debug.controls.1") && !(lp & kKeyWasDown) && !Capturing() && (wp == VK_F6 || wp == VK_F7)) {
                if (wp == VK_F6) debug::ToggleFlight();
                else debug::TogglePanel();
                *result = 0;
                return true;
            }
            if (wp == VK_ESCAPE && debug::panel) {
                debug::TogglePanel();
                *result = 0;
                return true;
            }
            if (!(lp & kKeyWasDown) && input::PanelKey(int(wp))) {
                ToggleMenu();
                *result = 0;
                return true;
            }
            if (!(lp & kKeyWasDown) && !MenuOpen() && input::HudKey(int(wp))) {
                g_hide_hud = !g_hide_hud;
                *result = 0;
                return true;
            }
            if (!(lp & kKeyWasDown) && !MenuOpen() && input::TexturesKey(int(wp))) {
                ToggleTextureReplacement();
                *result = 0;
                return true;
            }
            if (msg == WM_KEYDOWN && wp == VK_ESCAPE && MenuOpen() && !Capturing()) ToggleMenu();
            break;
        case WM_SYSCOMMAND:
            // a bound Alt must not open the window menu
            if ((wp & 0xFFF0) == SC_KEYMENU) {
                *result = 0;
                return true;
            }
            break;
        case WM_CHAR:
            input::OnChar(unsigned(wp));
            break;
        case WM_INPUT:
            input::OnRawInput(reinterpret_cast<void*>(lp));
            break;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) input::ReleaseCursor();
            break;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(WindowCursor());
                *result = TRUE;
                return true;
            }
            break;
    }
    return false;
}

// A pad that has not reported yet can read its triggers half pressed (Proton, Steam Deck): fire held.
// A trigger counts once seen released.
void UpdateTriggerRest(int port, input::Pad& pad) {
    constexpr uint8_t kReleased = 0x20;
    constexpr int kLeftTrigger = 6;
    static std::atomic<uint8_t> rested[4];  // bit 0 left trigger, bit 1 right
    static std::atomic<bool> logged;
    if (port < 0 || port > 3) return;
    if (!pad.connected) {
        rested[port] = 0;
        return;
    }
    for (int t = 0; t < 2; t++) {
        uint8_t& value = pad.analog[kLeftTrigger + t];
        uint8_t bit = uint8_t(1u << t);
        if (value <= kReleased) rested[port] |= bit;
        if (rested[port] & bit) continue;
        if (!logged.exchange(true)) LOGR("input: controller %d trigger pressed before a release, ignored", port + 1);
        value = 0;
    }
}

// port 0 has the keyboard; the game sees no input while the panel is open
constexpr float kStickMax = 32767.0f;

// The game drops a stick axis inside its own dead zone: the axis is moved so that zone starts where the chosen
// one does, the identity at the game's own
int16_t MoveDeadZone(int16_t value, float zone) {
    float v = std::min(std::fabs(float(value)) / kStickMax, 1.0f);
    if (v <= zone) return 0;
    float out = (kGameDeadZone + (v - zone) / (1.0f - zone) * (1.0f - kGameDeadZone)) * kStickMax;
    return int16_t(std::lround(value < 0 ? -out : out));
}

void ApplyDeadZone(input::Pad& pad, float zone) {
    if (zone <= 0.0f || zone == kGameDeadZone) return;
    for (int16_t* axis : {&pad.lx, &pad.ly, &pad.rx, &pad.ry}) *axis = MoveDeadZone(*axis, zone);
}

void Pad(int port, input::Pad& pad) {
    UpdateTriggerRest(port, pad);
    controller::ReadMenuButtons(port, pad);
    const auto physical = pad;
    bool gameplay = !input::InMenu();
    controller::ApplyTriggerPoints(port, pad, gameplay);
    input::SeenPad(physical);
    if (pad.connected && gameplay) controller::Remap(pad);
    if (port == 0) pad.connected = true;
    if (Opt().invert_controller_x) pad.rx = int16_t(-1 - pad.rx);  // not plain negation: -32768 has no positive
    ApplyDeadZone(pad, Opt().controller_dead_zone);
    if (app::MenuOpen() || debug::BlocksInput()) pad = input::Pad{.connected = pad.connected};
    else if (port == 0) input::Keyboard(pad);
}

// the vibration at the rumble intensity, none while the keyboard and mouse are in use
void Rumble(int port, uint16_t& left, uint16_t& right) {
    uint32_t percent = std::clamp(Opt().rumble_intensity, 10u, 200u);
    if (port == 0 && input::KeyboardActive()) percent = 0;
    left = uint16_t(std::min(left * percent / 100, 0xFFFFu));  // past 100% the motors saturate
    right = uint16_t(std::min(right * percent / 100, 0xFFFFu));
}

// the Windows display language when the game has it, else English
std::string SystemLanguage() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_FRENCH: return "fra";
        case LANG_GERMAN: return "deu";
        case LANG_ITALIAN: return "ita";
        case LANG_SPANISH: return "esp";
        default: return "int";
    }
}

float ReadFloat(const toml::table& t, const char* key, float fallback) {
    return float(t[key].value_or(double(fallback)));
}

float ReadBoundedFloat(const toml::table& t, const char* key, float fallback, float lo, float hi) {
    float value = ReadFloat(t, key, fallback);
    return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
}

bool g_settings_read = false;  // Load ran: there was a settings file

// what the options list cannot hold
void Load(const void* table) {
    const toml::table& t = *static_cast<const toml::table*>(table);
    Options& o = Opt();
    g_settings_read = true;
    g_pause_on_focus_loss = t["pause_on_focus_loss"].value_or(true);
    app::Get().custom_textures = t["custom_textures"].value_or(kCustomTexturesDefault);
    o.monitor = t["monitor"].value_or(o.monitor);
    o.fsr_provider = t["fsr_provider"].value_or(o.fsr_provider);
    o.raytracing_sun_azimuth = ReadBoundedFloat(t, "raytracing_sun_azimuth", o.raytracing_sun_azimuth, -180, 180);
    o.raytracing_sun_elevation = ReadBoundedFloat(t, "raytracing_sun_elevation", o.raytracing_sun_elevation, 0, 90);
    o.raytracing_sun_angular_radius =
        ReadBoundedFloat(t, "raytracing_sun_angular_radius", o.raytracing_sun_angular_radius, 0, 10);
    o.raytracing_volume_intensity = ReadBoundedFloat(t, "raytracing_volume_intensity", o.raytracing_volume_intensity, 0, 16);
    o.raytracing_volume_density = ReadBoundedFloat(t, "raytracing_volume_density", o.raytracing_volume_density, 0, 0.2f);
    o.raytracing_volume_distance = ReadBoundedFloat(t, "raytracing_volume_distance", o.raytracing_volume_distance, 5, 200);
    o.mouse_sensitivity = ReadFloat(t, "mouse_sensitivity", o.mouse_sensitivity);
    // absent in files from before the split: the one sensitivity they had
    o.mouse_vertical_sensitivity = ReadFloat(t, "mouse_vertical_sensitivity", o.mouse_sensitivity);
    o.aim_horizontal_sensitivity = ReadFloat(t, "aim_horizontal_sensitivity", o.aim_horizontal_sensitivity);
    o.aim_vertical_sensitivity = ReadFloat(t, "aim_vertical_sensitivity", o.aim_vertical_sensitivity);
    o.controller_sensitivity = ReadFloat(t, "controller_sensitivity", o.controller_sensitivity);
    o.controller_vertical_sensitivity = ReadFloat(t, "controller_vertical_sensitivity", o.controller_sensitivity);
    o.controller_aim_horizontal_sensitivity =
        ReadFloat(t, "controller_aim_horizontal_sensitivity", o.controller_aim_horizontal_sensitivity);
    o.controller_aim_vertical_sensitivity =
        ReadFloat(t, "controller_aim_vertical_sensitivity", o.controller_aim_vertical_sensitivity);
    o.controller_dead_zone = ReadFloat(t, "controller_dead_zone", o.controller_dead_zone);
    controller::Load(t["controller_layout"].value_or(std::string(controller::kDefault)));
    o.adaptive_triggers = t["adaptive_triggers"].value_or(true);
    for (int i = 0; i < controller::weapon_count; ++i) {
        const auto& weapon = controller::weapons[i];
        auto settings = t["weapon_triggers"][weapon.key];
        auto percent = [&](const char* key, int fallback) {
            return std::clamp(settings[key].value_or(fallback), 0, 100);
        };
        auto defaults = weapon.defaults;
        constexpr int original_fire_points[] = {30,55,45,25,35,42,65,50,24,28,50,52,35,58,28,30,38};
        static_assert(std::size(original_fire_points) == controller::weapon_count);
        int fire_point = percent("fire_point", defaults.fire_point);
        if (t["weapon_trigger_revision"].value_or(0) < 1 && fire_point == original_fire_points[i])
            fire_point = defaults.fire_point;
        controller::SetProfile(i, {percent("aim", defaults.aim), percent("fire", defaults.fire),
            percent("recoil", defaults.recoil), percent("duration", defaults.duration),
            percent("aim_point", defaults.aim_point), fire_point,
            controller::AimMode(std::clamp(settings["aim_mode"].value_or(int(defaults.aim_mode)), 0, 3)),
            controller::FireMode(std::clamp(settings["fire_mode"].value_or(int(defaults.fire_mode)), 0, 3)),
            settings["follow_resistance"].value_or(defaults.follow_resistance)});
    }
    o.gyro.sensitivity = float(t["gyro_sensitivity"].value_or(double(o.gyro.sensitivity)));
    std::string language = t["language"].value_or(o.language);
    bool known = std::find(std::begin(kLanguages), std::end(kLanguages), language) != std::end(kLanguages);
    if (known || language == "auto") o.language = language;
    if (const toml::table* keys = t["keys"].as_table())
        for (auto&& [id, value] : *keys)
            if (auto v = value.value<std::string>()) o.keys[std::string(id.str())] = *v;
}

// after the settings load, before boot
void Init() {
    if (!g_settings_read) {
        app::Get().custom_textures = kCustomTexturesDefault;
        app::Get().fps_cap = app::kFpsCapRefresh;
    }
    BootLanguage();  // latched before the panel can change the setting
    input::LoadBindings();
    audio::SetOutputMode(Opt().audio_output);
}

void Save(void* table) {
    toml::table& t = *static_cast<toml::table*>(table);
    const Options& o = Opt();
    t.insert("monitor", o.monitor);
    t.insert("pause_on_focus_loss", g_pause_on_focus_loss.load());
    t.insert("fsr_provider", o.fsr_provider);
    t.insert("raytracing_sun_azimuth", double(o.raytracing_sun_azimuth));
    t.insert("raytracing_sun_elevation", double(o.raytracing_sun_elevation));
    t.insert("raytracing_sun_angular_radius", double(o.raytracing_sun_angular_radius));
    t.insert("raytracing_volume_intensity", double(o.raytracing_volume_intensity));
    t.insert("raytracing_volume_density", double(o.raytracing_volume_density));
    t.insert("raytracing_volume_distance", double(o.raytracing_volume_distance));
    t.insert("mouse_sensitivity", double(o.mouse_sensitivity));
    t.insert("mouse_vertical_sensitivity", double(o.mouse_vertical_sensitivity));
    t.insert("aim_horizontal_sensitivity", double(o.aim_horizontal_sensitivity));
    t.insert("aim_vertical_sensitivity", double(o.aim_vertical_sensitivity));
    t.insert("controller_sensitivity", double(o.controller_sensitivity));
    t.insert("controller_vertical_sensitivity", double(o.controller_vertical_sensitivity));
    t.insert("controller_aim_horizontal_sensitivity", double(o.controller_aim_horizontal_sensitivity));
    t.insert("controller_aim_vertical_sensitivity", double(o.controller_aim_vertical_sensitivity));
    t.insert("controller_dead_zone", double(o.controller_dead_zone));
    t.insert("controller_layout", controller::Layout());
    t.insert("adaptive_triggers", o.adaptive_triggers);
    toml::table profiles;
    for (int i = 0; i < controller::weapon_count; ++i) {
        auto p = controller::Profile(i);
        profiles.insert(controller::weapons[i].key, toml::table{
            {"aim", p.aim}, {"fire", p.fire}, {"recoil", p.recoil}, {"duration", p.duration},
            {"aim_point", p.aim_point}, {"fire_point", p.fire_point}, {"follow_resistance", p.follow_resistance},
            {"aim_mode", int(p.aim_mode)}, {"fire_mode", int(p.fire_mode)}});
    }
    t.insert("weapon_trigger_revision", 1);
    t.insert("weapon_triggers", std::move(profiles));
    t.insert("gyro_sensitivity", double(o.gyro.sensitivity));
    t.insert("language", o.language);
    toml::table keys;
    for (const auto& [id, value] : o.keys) keys.insert(id, value);
    t.insert("keys", keys);
}

}  // namespace

Options& Opt() {
    static Options o;
    return o;
}

std::string ResolveLanguage(const std::string& setting) { return setting == "auto" ? SystemLanguage() : setting; }

const std::string& BootLanguage() {
    static const std::string language = ResolveLanguage(Opt().language);
    return language;
}

}  // namespace game

const app::GameInfo app::kGame = {
    .title = L"Black - XBE Recomp",
    .short_title = L"Black",
    .name = L"Black",
    .log = "black",
    .settings = "black.toml",
    .splash = L"BlackLogo",
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with GlobData.bin and the "
               L"chars, data, export, language, levels, sound and videos folders beside it.",
    .images = {{"default.xbe", "Black"}},
    .options = {{"skip_intros", &game::Opt().skip_intros, nullptr},
                {"fps_counter", &game::Opt().fps_counter, nullptr},
                {"subtitles", &game::Opt().subtitles, nullptr},
                {"subtitle_background", &game::Opt().subtitle_background, nullptr},
                {"subtitle_emphasis", &game::Opt().subtitle_emphasis, nullptr},
                {"subtitle_enemies", &game::Opt().subtitle_enemies, nullptr},
                {"subtitle_scale", nullptr, &game::Opt().subtitle_scale},
                {"reload_blur", &game::Opt().reload_blur, nullptr},
                {"fmv_scale", nullptr, &game::Opt().fmv_scale},
                {"colour_blind", nullptr, &game::Opt().colour_blind},
                {"hdr_output", &game::Opt().hdr_output, nullptr},
                {"invert_mouse", &game::Opt().invert_mouse, nullptr},
                {"invert_mouse_x", &game::Opt().invert_mouse_x, nullptr},
                {"invert_controller_x", &game::Opt().invert_controller_x, nullptr},
                {"hold_aim", &game::Opt().hold_aim, nullptr},
                {"walk_speed", nullptr, &game::Opt().walk_speed},
                {"fov", nullptr, &game::Opt().fov},
                {"fsr_render_percent", nullptr, &game::Opt().fsr_render_percent},
                {"fsr_sharpness", nullptr, &game::Opt().fsr_sharpness},
                {"fsr_quality", nullptr, &game::Opt().fsr_quality},
                {"msaa", nullptr, &game::Opt().msaa},
                {"smaa", &game::Opt().smaa, nullptr},
                {"draw_distance", nullptr, &game::Opt().draw_distance},
                {"ambient_occlusion", nullptr, &game::Opt().ambient_occlusion},
                {"shader_preset", nullptr, &game::Opt().shader_preset},
                {"shader_saturation", nullptr, &game::Opt().shader_saturation},
                {"shader_shadows", nullptr, &game::Opt().shader_shadows},
                {"shader_reflections", nullptr, &game::Opt().shader_reflections},
                {"shader_bounce", nullptr, &game::Opt().shader_bounce},
                {"shader_local_lights", nullptr, &game::Opt().shader_local_lights},
                {"shader_local_fog", nullptr, &game::Opt().shader_local_fog},
                {"shader_shafts", nullptr, &game::Opt().shader_shafts},
                {"shader_shadow_resolution", nullptr, &game::Opt().shader_shadow_resolution},
                {"shader_shadow_softness", nullptr, &game::Opt().shader_shadow_softness},
                {"shader_shadow_distance", nullptr, &game::Opt().shader_shadow_distance},
                {"shader_shadow_coverage", nullptr, &game::Opt().shader_shadow_coverage},
                {"shader_volume_smoothing", nullptr, &game::Opt().shader_volume_smoothing},
                {"shader_volume_steps", nullptr, &game::Opt().shader_volume_steps},
                {"shader_volume_density", nullptr, &game::Opt().shader_volume_density},
                {"shader_volume_distance", nullptr, &game::Opt().shader_volume_distance},
                {"shader_reflection_steps", nullptr, &game::Opt().shader_reflection_steps},
                {"shader_reflection_distance", nullptr, &game::Opt().shader_reflection_distance},
                {"shader_bounce_radius", nullptr, &game::Opt().shader_bounce_radius},
                {"shader_bounce_samples", nullptr, &game::Opt().shader_bounce_samples},
                {"water_waves", nullptr, &game::Opt().water_waves},
                {"water_speed", nullptr, &game::Opt().water_speed},
                {"water_scale", nullptr, &game::Opt().water_scale},
                {"water_reflections", nullptr, &game::Opt().water_reflections},
                {"particle_fade", nullptr, &game::Opt().particle_fade},
                {"particle_opacity", nullptr, &game::Opt().particle_opacity},
                {"ao_strength", nullptr, &game::Opt().ao_strength},
                {"ao_radius", nullptr, &game::Opt().ao_radius},
                {"raytraced_ao", &game::Opt().raytraced_ao, nullptr},
                {"raytraced_reflections", &game::Opt().raytraced_reflections, nullptr},
                {"raytraced_shadows", &game::Opt().raytraced_shadows, nullptr},
                {"raytraced_volumetrics", &game::Opt().raytraced_volumetrics, nullptr},
                {"raytraced_gi", &game::Opt().raytraced_gi, nullptr},
                {"raytracing_quality", nullptr, &game::Opt().raytracing_quality},
                {"raytracing_sun_color", nullptr, &game::Opt().raytracing_sun_color},
                {"raytracing_debug", nullptr, &game::Opt().raytracing_debug},
                {"viewmodel_fov", nullptr, &game::Opt().viewmodel_fov},
                {"audio_output", nullptr, &game::Opt().audio_output},
                {"controller_hold_aim", &game::Opt().controller_hold_aim, nullptr},
                {"aim_assist", &game::Opt().aim_assist, nullptr},
                {"rumble_intensity", nullptr, &game::Opt().rumble_intensity},
                {"gyro_aiming", &game::Opt().gyro.enabled, nullptr},
                {"gyro_axis", nullptr, &game::Opt().gyro.axis},
                {"gyro_button", nullptr, &game::Opt().gyro.button},
                {"gyro_button_mode", nullptr, &game::Opt().gyro.button_mode},
                {"gyro_recenter_button", nullptr, &game::Opt().gyro.recenter_button},
                {"black_ops_m16a2", &game::Opt().black_ops_m16a2, nullptr},
                {"menu_animations", &game::Opt().menu_animations, nullptr}},
    .load = game::Load,
    .save = game::Save,
    .init = game::Init,
    .loaded = mods::Load,
    .window = input::StartMouse,
    .message = game::Message,
    .ui = app::DrawUi,
    .pad = game::Pad,
    .rumble = game::Rumble,
};
