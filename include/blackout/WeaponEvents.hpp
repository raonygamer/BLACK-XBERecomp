#pragma once
#include <cstdint>
namespace blackout
{
    // The guest weapon address is valid only during its callback.
    struct WeaponEvents
    {
        void (*Zoom)(std::uint32_t weapon, float previous, float& next, float frameShare, bool keyboard);
        void (*Shot)(std::uint32_t weapon, float interval);
        void zoom(std::uint32_t weapon, float previous, float& next, float frameShare, bool keyboard) const
        {
            Zoom(weapon, previous, next, frameShare, keyboard);
        }
        void shot(std::uint32_t weapon, float interval) const
        {
            Shot(weapon, interval);
        }
    };
    inline constexpr char WeaponEventsService[] = "game.player.weapon.events.1";
}
