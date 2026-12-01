#pragma once

namespace game
{
    // window thread: the game window onto the setting's monitor, before the host's display apply
    void UpdateWindowMonitor(void* hwnd);
    // the host's splash, already up when the game window is created, centred on the setting's monitor
    void UpdateSplashMonitor();

} // namespace game
