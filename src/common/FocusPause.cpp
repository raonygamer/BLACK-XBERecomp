// pause on focus loss: the game thread waits while the window is in the background or minimized
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/app.h"
#include "audio/Output.hpp"
#include "common/Options.hpp"
#include "core/log.h"

namespace game
{

    namespace
    {

        constexpr DWORD s_PollMs = 20;

    } // namespace

    bool shouldPauseForFocus()
    {
        auto policy = mods::service<mods::FocusAudio>("window.background-pause.1");
        return policy && policy->shouldMute(app::Window());
    }

    void waitWhileUnfocused()
    {
        if (!shouldPauseForFocus())
            return;
        LOGI("focus lost: paused");
        FocusPaused = true;
        audio::setPaused(true);
        while (shouldPauseForFocus()) Sleep(s_PollMs);
        audio::setPaused(false);
        FocusPauses++;
        FocusPaused = false;
        LOGI("focus back: resumed");
    }

} // namespace game
