#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "mods/lifecycle/ModManager.hpp"
#include <blackout/PresentationServices.hpp>

// the game's own settings, in the settings file through app::kGame.options
namespace game
{

    struct Options
    {
        std::string Monitor;   // its device name, \\.\DISPLAY2; empty the primary
        bool HDROutput = true; // HDR10 on a display with Windows HDR on
    };
    Options& opt();
    inline std::atomic<float> FPS{ 0 };           // from the host, for the game's own counter
    inline std::atomic<bool> HDRDisplay{ false }; // the window's display has Windows HDR on, from the renderer
    // A presentation frame can fall between two guest HUD draws.
    inline std::atomic<std::chrono::steady_clock::time_point> PlayerHUDUntil{};
    inline std::atomic<bool> HideHUD{ false };     // the toggle HUD key: the gameplay HUD is not drawn
    inline std::atomic<bool> FocusPaused{ false }; // the game thread waits for the window's focus
    inline std::atomic<uint32_t> FocusPauses{ 0 }; // focus pauses ended so far
    bool shouldPauseForFocus();
    void waitWhileUnfocused(); // focus_pause.cpp: game thread, before the present

} // namespace game
