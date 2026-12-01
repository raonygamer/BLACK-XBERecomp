#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "mods/lifecycle/ModManager.hpp"
#include "mods/services/Providers.hpp"

// the game's own settings, in the settings file through app::kGame.options
namespace game
{

    struct Options
    {
        std::string monitor;    // its device name, \\.\DISPLAY2; empty the primary
        bool hdr_output = true; // HDR10 on a display with Windows HDR on
    };
    Options& Opt();
    inline std::atomic<float> g_fps{ 0 };            // from the host, for the game's own counter
    inline std::atomic<bool> g_hdr_display{ false }; // the window's display has Windows HDR on, from the renderer
    // A presentation frame can fall between two guest HUD draws.
    inline std::atomic<std::chrono::steady_clock::time_point> g_player_hud_until{};
    inline std::atomic<bool> g_hide_hud{ false };     // the toggle HUD key: the gameplay HUD is not drawn
    inline std::atomic<bool> g_focus_paused{ false }; // the game thread waits for the window's focus
    inline std::atomic<uint32_t> g_focus_pauses{ 0 }; // focus pauses ended so far
    bool ShouldPauseForFocus();
    void WaitWhileUnfocused(); // focus_pause.cpp: game thread, before the present

} // namespace game
