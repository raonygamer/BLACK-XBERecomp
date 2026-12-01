#include "app/Presentation.hpp"
#include "app/app.h"
#include "common/options.h"
namespace app
{
    const blackout::Presentation& Presentation()
    {
        static constexpr blackout::Presentation operations{
            [](const blackout::WindowPlacement& window)
        {
            std::lock_guard lock(UiLock());
            game::Opt().monitor = window.Monitor ? window.Monitor : "";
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
            game::Opt().hdr_output = hdr;
        },
            []
        {
            return game::g_hdr_display.load();
        }
        };
        return operations;
    }
}
