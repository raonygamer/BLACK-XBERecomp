#pragma once
#include <blackout/GPointer.hpp>
#include <blackout/Padding.hpp>
namespace retail
{
    // US retail firing and zoom routines. Mode records may be replaced during an update.
    struct WeaponOptics
    {
        blackout::Padding<0xB4> BeforeZoom;
        float Zoom, HighZoom, Rate;
        std::uint8_t Scoped;
    };
    struct PrimaryFireMode
    {
        blackout::Padding<0x18> BeforeRounds;
        std::uint16_t Rounds;
    };
    struct SecondaryFireMode
    {
        blackout::Padding<0x14> BeforeReserve;
        std::uint32_t Reserve;
    };
    struct WeaponInstance
    {
        std::uint8_t ID;
        blackout::Padding<0xD7> BeforeState;
        std::uint32_t State;
        float Wait;
        blackout::Padding<0xC> BeforeOptics;
        blackout::GPointer<WeaponOptics> Optics;
        std::uint32_t Owner;
        blackout::GPointer<PrimaryFireMode> Primary;
        blackout::GPointer<SecondaryFireMode> Secondary;
        blackout::Padding<6> BeforeStage;
        std::uint8_t Stage;
        blackout::Padding<2> BeforeAim;
        std::uint8_t Aiming, Unknown, ScopeReady;
    };
    static_assert(offsetof(WeaponInstance, State) == 0xD8 && offsetof(WeaponInstance, Wait) == 0xDC);
    static_assert(offsetof(WeaponInstance, Optics) == 0xEC && offsetof(WeaponInstance, Owner) == 0xF0);
    static_assert(offsetof(WeaponInstance, Primary) == 0xF4 && offsetof(WeaponInstance, Secondary) == 0xF8);
    static_assert(offsetof(WeaponInstance, Stage) == 0x102 && offsetof(WeaponInstance, Aiming) == 0x105 && offsetof(WeaponInstance, ScopeReady) == 0x107);
    static_assert(offsetof(WeaponOptics, Zoom) == 0xB4 && offsetof(WeaponOptics, Scoped) == 0xC0);
    static_assert(offsetof(PrimaryFireMode, Rounds) == 0x18 && offsetof(SecondaryFireMode, Reserve) == 0x14);
}
