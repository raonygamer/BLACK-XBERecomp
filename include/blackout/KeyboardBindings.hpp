#pragma once
#include <cstddef>
#include <cstdint>
namespace blackout
{
    struct KeyboardHardware
    {
        int (*Code)(const char*);
        const char* (*Name)(int);
        const char* (*Label)(int);
        bool (*Held)(int);
        bool (*Mouse)(int);
        bool (*Wheel)(int);
        int (*Pressed)();
        int pressed() const
        {
            return Pressed();
        }
        int code(const char* name) const
        {
            return Code(name);
        }
        const char* name(int key) const
        {
            return Name(key);
        }
        const char* label(int key) const
        {
            return Label(key);
        }
        bool held(int key) const
        {
            return Held(key);
        }
        bool mouse(int key) const
        {
            return Mouse(key);
        }
        bool wheel(int key) const
        {
            return Wheel(key);
        }
    };
    struct KeyboardSample
    {
        bool Used{}, Pause{};
        std::uint8_t Analog[8]{};
        std::uint16_t Buttons{};
        std::int16_t LX{}, LY{}, RX{}, RY{};
    };
    struct KeyboardBindings
    {
        bool (*AnyHeld)();
        KeyboardSample (*Sample)(bool playing, bool menu, bool typing);
        bool (*Matches)(const char* action, int key);
        const char* (*Binding)(std::size_t action);
        const char* (*ButtonKey)(int button);
        void (*Bind)(std::size_t action, int key, int slot);
        void (*Unbind)(std::size_t action);
        void (*Reset)();
        bool anyHeld() const
        {
            return AnyHeld();
        }
        KeyboardSample sample(bool playing, bool menu, bool typing) const
        {
            return Sample(playing, menu, typing);
        }
        bool matches(const char* action, int key) const
        {
            return Matches(action, key);
        }
        // Display strings are borrowed until the next label lookup on this thread.
        const char* binding(std::size_t action) const
        {
            return Binding(action);
        }
        const char* buttonKey(int button) const
        {
            return ButtonKey(button);
        }
        void bind(std::size_t action, int key, int slot) const
        {
            Bind(action, key, slot);
        }
        void unbind(std::size_t action) const
        {
            Unbind(action);
        }
        void reset() const
        {
            Reset();
        }
    };
    inline constexpr char KeyboardBindingsService[] = "input.keyboard.bindings.1";
    inline constexpr char KeyboardHardwareService[] = "input.keyboard.hardware.1";
}
