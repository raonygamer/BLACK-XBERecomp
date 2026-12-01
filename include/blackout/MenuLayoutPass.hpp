#pragma once
#include <blackout/MenuFrame.hpp>
namespace blackout
{
    // A layout pass after native input scripts and before the display list is sampled.
    struct MenuLayoutPass
    {
        bool (*Pending)();
        void (*Commit)(const MenuFrame&);
        bool pending() const
        {
            return Pending();
        }
        void commit(const MenuFrame& frame) const
        {
            Commit(frame);
        }
    };
    inline constexpr char MenuLayoutPassService[] = "menu.layout.pass.1";
}
