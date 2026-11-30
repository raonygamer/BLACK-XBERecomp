#pragma once
#include <blackout/GPointer.hpp>
#include <blackout/Padding.hpp>

namespace retail {
// US default.xbe. Mission selection and speech playback share these game fields.
struct Game {
    static const blackout::GPointer<blackout::GPointer<Game>> Current;
    blackout::Padding<0x2014C> Unknown;
    std::uint32_t Difficulty;
    blackout::Padding<0x2020C - 0x20150> BeforeLevel;
    std::uint8_t Level;
    blackout::Padding<0x20220 - 0x2020D> BeforeFrontend;
    std::byte Frontend;
    blackout::Padding<0x21070 - 0x20221> BeforeState;
    blackout::GPointer<void> State;

    bool inFrontend() const { return State.resolve() == &Frontend; }
};
inline constexpr blackout::GPointer<blackout::GPointer<Game>> Game::Current{0x2D45F0};
static_assert(offsetof(Game, Difficulty) == 0x2014C && offsetof(Game, Level) == 0x2020C);
static_assert(offsetof(Game, Frontend) == 0x20220 && offsetof(Game, State) == 0x21070);

struct World {
    static const blackout::GPointer<blackout::GPointer<World>> Current;
    blackout::Padding<0x20> Unknown;
    float Time;
    blackout::Padding<0x5CB1 - 0x24> BeforeLoadout;
    std::uint8_t M16A2Enabled;
};
inline constexpr blackout::GPointer<blackout::GPointer<World>> World::Current{0x2D45D4};
static_assert(offsetof(World, Time) == 0x20 && offsetof(World, M16A2Enabled) == 0x5CB1);
}
