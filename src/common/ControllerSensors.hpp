#pragma once
#include <SDL3/SDL_events.h>

namespace controller
{
    class ControllerSensors
    {
    public:
        static void update();
        static void receive(const SDL_Event& event);
    };
}
