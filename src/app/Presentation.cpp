#include "app/Presentation.hpp"
#include "app/app.h"
#include "common/Options.hpp"
namespace app
{
    const blackout::Presentation& presentation()
    {
        static constexpr blackout::Presentation s_Operations{
            [](const blackout::WindowPlacement& window)
        {
            std::lock_guard lock(UiLock());
            game::opt().Monitor = window.Monitor ? window.Monitor : "";
            Get().display_mode = static_cast<DisplayMode>(window.Mode);
            Get().width = window.Width;
            Get().height = window.Height;
            ApplyDisplay();
        },
            [](std::uint32_t scale, std::uint32_t limit, bool vsync, bool hdr)
        {
            std::lock_guard lock(UiLock());
            Get().render_percent = scale;
            Get().fps_cap = limit;
            Get().vsync = vsync;
            game::opt().HDROutput = hdr;
        },
            []
        {
            return game::HDRDisplay.load();
        }
        };
        return s_Operations;
    }
}
