#pragma once
#include <blackout/ControlHUD.hpp>
#include <span>

namespace blackout
{
    enum class GamepadFamily
    {
        Generic,
        Xbox,
        PlayStation,
        DualSense,
        Nintendo
    };
    struct GamepadDevice
    {
        std::uint32_t ID{};
        GamepadFamily Family{};
    };
    // Device IDs refer to one connection. Lookups and writes fail cleanly after disconnect.
    struct GamepadOutput
    {
        std::int64_t (*Property)(std::uint32_t, const char*);
        bool (*Send)(std::uint32_t, const std::uint8_t*, std::size_t);
        std::int64_t property(std::uint32_t id, const char* key) const
        {
            return Property(id, key);
        }
        bool send(std::uint32_t id, std::span<const std::uint8_t> data) const
        {
            return Send(id, data.data(), data.size());
        }
    };
    inline constexpr char GamepadOutputService[] = "input.gamepad.output.1";
    struct AimPressure
    {
        float Zoom{ -1 };
        bool Pressed{};
    };
    using TriggerGauges = std::array<TriggerGauge, 2>;
    struct GamepadSample
    {
        int Port;
        GamepadDevice Device;
        bool Connected, Active, Gameplay;
        const char* Bindings; // Physical control assigned to each of the 16 guest actions.
    };
    struct GamepadEffects
    {
        void (*Filter)(const GamepadSample&, std::uint8_t& left, std::uint8_t& right);
        TriggerGauges (*Update)(GamepadDevice, const char* bindings, bool playing);
        AimPressure (*Aim)();
        void filter(const GamepadSample& sample, std::uint8_t& left, std::uint8_t& right) const
        {
            Filter(sample, left, right);
        }
        TriggerGauges update(GamepadDevice device, const char* bindings, bool playing) const
        {
            return Update(device, bindings, playing);
        }
        AimPressure aim() const
        {
            return Aim();
        }
    };
    inline constexpr char GamepadEffectsService[] = "input.gamepad.effects.1";
}
