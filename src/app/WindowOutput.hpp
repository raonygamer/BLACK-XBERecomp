#pragma once
#include "app/app.h"
#include <blackout/Presentation.hpp>

namespace app
{
    class WindowOutput
    {
    public:
        static void request(const blackout::WindowPlacement& placement);
        static void message(void* window, std::uint32_t message);
        static Mode dimensions();
        static float aspect();

    private:
        struct State;
        static State s_State;
    };
}
