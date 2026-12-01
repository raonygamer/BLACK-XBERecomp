#pragma once
namespace blackout
{
    struct PointerInput
    {
        // Coordinates are normalized to the presented viewport. False when the window lacks focus.
        bool (*Read)(float&, float&, bool&);
        bool (*KeyboardActive)();
        bool keyboardActive() const
        {
            return KeyboardActive();
        }
        bool read(float& x, float& y, bool& down) const
        {
            return Read(x, y, down);
        }
    };
    inline constexpr char PointerInputService[] = "input.pointer.1";
}
