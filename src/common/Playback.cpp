#include "common/Playback.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/PlaybackState.hpp>

namespace platform
{
    bool playbackSuspended()
    {
        const auto state = mods::service<blackout::PlaybackState>(blackout::PlaybackStateService);
        return state && state->suspended();
    }
}
