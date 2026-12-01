#pragma once
#include <blackout/GPointer.hpp>
#include <blackout/Padding.hpp>
namespace retail
{
    // US default.xbe indexes this table by the frontend's film number.
    struct FilmDefinition
    {
        static constexpr std::uint32_t Count = 27, Logo = 1;
        static const blackout::GPointer<const FilmDefinition> Table;
        blackout::Padding<8> BeforeBackground;
        std::uint8_t Background;
        blackout::Padding<3> Unknown;
        static bool background(const FilmDefinition* table, std::uint32_t film)
        {
            return film < Count && table[film].Background != 0;
        }
    };
    inline constexpr blackout::GPointer<const FilmDefinition> FilmDefinition::Table{ 0x29D9C0 };
    static_assert(offsetof(FilmDefinition, Background) == 8 && sizeof(FilmDefinition) == 12);
}
