#pragma once

#include <SDL3/SDL_init.h>

namespace blackout::platform
{
    // Each platform object initializes the SDL subsystems it uses and quits them as it goes;
    // the last one out shuts SDL down. Platform-internal: nothing outside it includes SDL.
    inline void quitSubsystem(SDL_InitFlags subsystem)
    {
        SDL_QuitSubSystem(subsystem);
        if (SDL_WasInit(0) == 0)
        {
            SDL_Quit();
        }
    }
}
