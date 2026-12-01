// pause on focus loss: the game thread waits while the window is in the background or minimized
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/app.h"
#include "audio/output.h"
#include "common/options.h"
#include "core/log.h"

namespace game
{

    namespace
    {

        constexpr DWORD kPollMs = 20;

    } // namespace

    bool ShouldPauseForFocus()
    {
        auto policy = mods::Service<mods::FocusAudio>("window.background-pause.1");
        return policy && policy->shouldMute(app::Window());
    }

    void WaitWhileUnfocused()
    {
        if (!ShouldPauseForFocus())
            return;
        LOGI("focus lost: paused");
        g_focus_paused = true;
        audio::SetPaused(true);
        while (ShouldPauseForFocus()) Sleep(kPollMs);
        audio::SetPaused(false);
        g_focus_pauses++;
        g_focus_paused = false;
        LOGI("focus back: resumed");
    }

} // namespace game
