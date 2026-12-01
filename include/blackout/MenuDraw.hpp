#pragma once
#include <cstdint>
namespace blackout
{
    // Values sampled at the outermost native display-list draw on the game thread.
    struct MenuDraw
    {
        std::uint32_t Root, FirstMovie, Tick, Interval, Remainder;
        bool (*IsAnchor)(std::uint32_t);
        bool isAnchor(std::uint32_t clip) const
        {
            return IsAnchor(clip);
        }
    };
    struct MenuDrawProvider
    {
        void (*Begin)(const MenuDraw&);
        void (*End)();
        void begin(const MenuDraw& draw) const
        {
            Begin(draw);
        }
        void end() const
        {
            End();
        }
    };
    inline constexpr char MenuDrawService[] = "menu.draw.1";
}
