#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace blackout
{
    struct GamepadLayout
    {
        static constexpr std::string_view Buttons = "0123456789abcdef";
        char Keys[17] = "0123456789abcdef";
        int physical(int action) const
        {
            if (static_cast<unsigned>(action) >= Buttons.size())
                return -1;
            const auto index = Buttons.find(Keys[action]);
            return index == Buttons.npos ? action : static_cast<int>(index);
        }
        int action(int physical) const
        {
            if (static_cast<unsigned>(physical) >= Buttons.size())
                return -1;
            auto end = Keys + Buttons.size();
            auto key = std::find(Keys, end, Buttons[physical]);
            return key == end ? -1 : static_cast<int>(key - Keys);
        }
        bool original() const
        {
            return std::string_view(Keys, Buttons.size()) == Buttons;
        }
    };
    struct GamepadCapture
    {
        bool Armed{}, Finishing{}, Done{};
    };
    struct GamepadBindings
    {
        GamepadLayout (*Layout)();
        void (*Remap)(const GamepadLayout&, std::uint8_t* analog, std::uint16_t& buttons);
        void (*Capture)(GamepadCapture&, int action);
        void (*Reset)();
        GamepadLayout layout() const
        {
            return Layout();
        }
        void remap(const GamepadLayout& layout, std::uint8_t* analog, std::uint16_t& buttons) const
        {
            Remap(layout, analog, buttons);
        }
        void capture(GamepadCapture& state, int action) const
        {
            Capture(state, action);
        }
        void reset() const
        {
            Reset();
        }
    };
    struct ButtonPrompt
    {
        const char *Label, *Icon;
    };
    struct GamepadHardware
    {
        int (*Pressed)();
        bool (*CaptureCancelled)();
        ButtonPrompt (*Prompt)(int physical);
        int pressed() const
        {
            return Pressed();
        }
        bool captureCancelled() const
        {
            return CaptureCancelled();
        }
        ButtonPrompt prompt(int physical) const
        {
            return Prompt(physical);
        }
    };
    inline constexpr char GamepadHardwareService[] = "input.gamepad.hardware.1";
    inline constexpr char GamepadBindingsService[] = "input.gamepad.bindings.1";
}
