#pragma once
#include <blackout/GPointer.hpp>
#include <blackout/Padding.hpp>
#include <cstddef>
#include <cstdint>

namespace retail
{
    // US front-end tick passes its embedded FilmPlayer to 0x209DC0 at 0x20F0DE.
    struct FilmMovie
    {
        blackout::Padding<0x54> BeforeTiming;
        float FrameLength;
        std::uint32_t FrameTimestamp;
        float ClockStep;
    };
    struct FilmPlayer
    {
        blackout::GPointer<FilmMovie> Movie;
        blackout::Padding<0x80> BeforeName;
        char Name[8];
        blackout::Padding<0x198 - 0x8C> BeforeFlags;
        std::uint32_t Flags;
        blackout::Padding<0x0C> BeforeState;
        std::uint32_t State;
        blackout::Padding<0x0D> BeforeStop;
        std::uint8_t StopRequested;
        static constexpr std::uint32_t Playing = 0x1C;
    };
    struct FilmFrontend
    {
        blackout::Padding<0x4C> BeforeFilm;
        FilmPlayer Player;
        blackout::Padding<0x20C - 0x4C - sizeof(FilmPlayer)> BeforeIndex;
        std::uint32_t FilmIndex;
    };
    static_assert(offsetof(FilmMovie, ClockStep) == 0x5C);
    static_assert(offsetof(FilmPlayer, State) == 0x1A8 && offsetof(FilmPlayer, StopRequested) == 0x1B9);
    static_assert(offsetof(FilmFrontend, Player) == 0x4C && offsetof(FilmFrontend, FilmIndex) == 0x20C);
}
