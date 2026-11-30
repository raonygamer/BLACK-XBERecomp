#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <vector>
#include <string>

#include "common/gyro.h"
#include "mods/lifecycle/ModManager.hpp"
#include "mods/services/Providers.hpp"

// the game's own settings, in the settings file through app::kGame.options
namespace game {

// the languages, saved by these codes: English, French, German, Italian, Spanish
inline constexpr const char* kLanguages[] = {"int", "fra", "deu", "ita", "esp"};

inline constexpr float kGameDeadZone = 0.2f;  // each stick axis: pad+0xCC, set at 0xC2857
inline constexpr bool kCustomTexturesDefault = false;  // texture replacement, on in the SDK's settings

inline constexpr uint32_t kNativePreset = 3;

struct Options {
    std::string monitor;  // its device name, \\.\DISPLAY2; empty the primary
    bool skip_intros = false;  // logos at boot and the film after pressing start
    bool fps_counter = false;
    bool subtitles = true;
    bool subtitle_background = false;
    bool subtitle_emphasis = true;
    bool subtitle_enemies = true;
    uint32_t subtitle_scale = 100;
    uint32_t fmv_scale = 0;  // 4:3 films on a wider screen: 0 fill it, top and bottom cut; 1 kept 4:3
    uint32_t colour_blind = 0;  // 0 off, 1 protanopia, 2 deuteranopia, 3 tritanopia
    bool hdr_output = true;  // HDR10 on a display with Windows HDR on
    bool reload_blur = true;
    uint32_t ambient_occlusion = 0;  // screen space, from the scene's depth: 0 off, 1 SSAO, 2 GTAO
    uint32_t shader_preset = 0;  // 1: shaders, RT off; 2: shaders with optional RT effects; 3: native Xbox shading
    bool EnhancedShaders() const { auto policy = mods::Service<mods::ShaderPolicy>("graphics.raster.1"); return policy && policy->enhanced(shader_preset); }
    bool nativeShaders() const { auto policy = mods::Service<mods::ShaderPolicy>("graphics.raster.1"); return policy && policy->native(shader_preset); }
    bool AllowsRayTracing() const { return bool(mods::Service("graphics.raytracing.1")) && (!mods::Service("graphics.raster.1") || shader_preset == 0 || shader_preset == 2); }
    uint32_t shader_saturation = 100;
    uint32_t shader_shadows = 100;
    uint32_t shader_reflections = 100;
    uint32_t shader_bounce = 100;
    uint32_t shader_local_lights = 100;
    uint32_t shader_local_fog = 100;
    uint32_t shader_shafts = 100;  // shader effect strength: 0 disables the pass's work
    uint32_t shader_shadow_resolution = 2048;
    uint32_t shader_shadow_softness = 2;
    uint32_t shader_shadow_distance = 96;
    uint32_t shader_shadow_coverage = 35;
    uint32_t shader_volume_smoothing = 1;
    uint32_t shader_volume_steps = 32;
    uint32_t shader_volume_density = 100;
    uint32_t shader_volume_distance = 100;
    uint32_t shader_reflection_steps = 24;
    uint32_t shader_reflection_distance = 8;
    uint32_t shader_bounce_radius = 3;
    uint32_t shader_bounce_samples = 8;
    uint32_t water_waves = 100;
    uint32_t water_speed = 100;
    uint32_t water_scale = 100;
    uint32_t water_reflections = 100;
    uint32_t particle_fade = 100; // intersection fade in centimeters; zero disables
    uint32_t particle_opacity = 75; // supported alpha smoke/fog particle opacity
    uint32_t ao_strength = 100;
    uint32_t ao_radius = 100;
    bool raytraced_ao = false;  // experimental DXR effects, independently switchable
    bool raytraced_reflections = false;
    bool raytraced_shadows = false;
    bool raytraced_volumetrics = false;
    bool raytraced_gi = false;
    uint32_t raytracing_quality = 0;  // 0 half resolution / 4 AO rays, 1 half / 6 rays, 2 native / 8 rays
    uint32_t raytracing_sun_color = 1;  // 0 neutral, 1 scene (warm sun / cool moon)
    float raytracing_sun_azimuth = -141.34f;  // world-space direction, degrees
    float raytracing_sun_elevation = 51.325f;
    float raytracing_sun_angular_radius = 3.0f;  // degrees; 0 gives a hard shadow
    float raytracing_volume_intensity = 3.0f;
    float raytracing_volume_density = 0.012f;
    float raytracing_volume_distance = 80.0f;
    uint32_t raytracing_debug = 0;  // 0 composite, 1 AO, 2 shadow, 3 reflection, 4 volume, 5 GI,
                                  // 6 normals, 7 reflection ray direction, 8 hit distance, 9 reflective material, 10 volume reconstruction coverage, 11 glass hit coverage
    std::string fsr_provider;  // exact DLL provider name; empty selects its first provider
    uint32_t fsr_render_percent = 0; // 0 follows preset; otherwise 25–100% per axis
    uint32_t fsr_sharpness = 33; // 0–100, zero disables sharpening
    uint32_t fsr_quality = 0;  // 0 off, 1 quality, 2 balanced, 3 performance
    uint32_t msaa = 0;  // samples a pixel of the scene, 0 off
    uint32_t draw_distance = 1;  // times the game's LOD and draw distances
    float mouse_sensitivity = 1.0f;  // horizontal
    float mouse_vertical_sensitivity = 1.0f;
    float aim_horizontal_sensitivity = 1.0f;  // while the view is zoomed in: aiming and scopes, in place of the mouse's
    float aim_vertical_sensitivity = 1.0f;
    bool invert_mouse = false;  // the Y axis
    bool invert_mouse_x = false;
    bool hold_aim = true;  // scopes too, keyboard and mouse
    uint32_t fov = 70;  // horizontal degrees on a 4:3 frame, 70 is the game's
    uint32_t viewmodel_fov = 70;  // the gun and arms, the same measure
    uint32_t walk_speed = 50;  // percent of running, while the walk key is held
    uint32_t audio_output = 0;  // audio::kOutputAuto, kOutputStereo, kOutputSurround or kOutputMono
    std::string language = "auto";  // "auto" (the Windows display language) or one of kLanguages
    bool smaa = false;  // over the finished frame, HUD included; combines with msaa
    bool aim_assist = true;  // the game's pull to targets on a controller, never on the keyboard and mouse
    bool controller_hold_aim = false;  // scopes too; off is the game's own, held to aim and scopes toggled
    float controller_sensitivity = 1.0f;  // horizontal, times the game's right stick look speeds
    float controller_vertical_sensitivity = 1.0f;
    float controller_aim_horizontal_sensitivity = 1.0f;  // while the view is zoomed in, in place of the stick's
    float controller_aim_vertical_sensitivity = 1.0f;
    bool invert_controller_x = false;  // the Y axis is the game's own invert look
    float controller_dead_zone = 0.0f;  // 0 the game's own kGameDeadZone
    uint32_t rumble_intensity = 100;  // percent of the game's vibration
    bool adaptive_triggers = true;
    gyro::Settings gyro;  // the controller's gyro turns the view, beside the right stick
    bool black_ops_m16a2 = true;
    bool menu_animations = true;  // off: menu pages and the pause menu change without sliding in and out
    std::map<std::string, std::string> keys;  // action id to key names, absent is the default
};
Options& Opt();
// one of kLanguages for a language setting: "auto" is the Windows display language, English when the game lacks it
std::string ResolveLanguage(const std::string& setting);
// the language setting as this run started, resolved: the language the game boots in
const std::string& BootLanguage();
bool HasLanguages();  // language.cpp
inline std::atomic<float> g_fps{0};  // from the host, for the game's own counter
inline std::atomic<bool> g_hdr_display{false};  // the window's display has Windows HDR on, from the renderer
inline std::atomic<bool> g_raytracing_available{false};  // DXR device and shaders initialized by the renderer
inline std::atomic<bool> g_fsr_available{false};
inline std::atomic<bool> g_fsr_active{false};
inline std::mutex g_fsr_providers_mutex;
inline std::vector<std::string> g_fsr_providers;
inline std::vector<std::string> FsrProviders() {
    std::lock_guard lock(g_fsr_providers_mutex);
    return g_fsr_providers;
}
inline void PublishFsrProviders(std::vector<std::string> names) {
    std::lock_guard lock(g_fsr_providers_mutex);
    g_fsr_providers = std::move(names);
}
// A presentation frame can fall between two guest HUD draws.
inline std::atomic<std::chrono::steady_clock::time_point> g_player_hud_until{};
inline std::atomic<bool> g_hide_hud{false};  // the toggle HUD key: the gameplay HUD is not drawn
inline std::atomic<bool> g_focus_paused{false};  // the game thread waits for the window's focus
inline std::atomic<uint32_t> g_focus_pauses{0};  // focus pauses ended so far
inline std::atomic<bool> g_pause_on_focus_loss{true};
bool ShouldPauseForFocus();
void WaitWhileUnfocused();  // focus_pause.cpp: game thread, before the present

}  // namespace game
