#pragma once
#include <blackout/KeyboardBindings.hpp>
#include <blackout/RelativePointer.hpp>
#include <blackout/TextInput.hpp>

#include "core/input.h"

// the keyboard and mouse as the controller on port 0
namespace input
{

    void startMouse(void* hwnd); // window thread, the game window is up
    void touchpad(unsigned device, int finger, bool down);
    void touchpadRemoved(unsigned device);
    void pointerDeviceChanged(void* device);
    void onRawInput(void* handle); // window thread, WM_INPUT
    void releaseCursor();          // the game lost the input: the clip goes, held keys wait for release
    void keyboard(Pad& pad);       // held keys onto port 0's pad
    const blackout::RelativePointer& relativePointer();

    bool capturingKey();
    const blackout::KeyboardHardware& hardware();
    bool captureCancelled();
    bool shortcut(int virtualKey);

    // the game's own menus
    void seenPad(const Pad& pad); // a controller's report before the keys join it: its input hides the cursor
    void setMenu(bool menu);      // game thread, each tick: a menu page is up
    bool inMenu();
    bool keyboardActive(); // keyboard or mouse used last, not a controller
    bool cursorShown();    // in a menu with the keyboard or mouse used last
    // the cursor in the shown frame, 0 to 1 across and down, and the left button; false while it is not shown
    bool readPointer(float& x, float& y, bool& down);
    bool cursor(float& x, float& y, bool& down);
    int takeWheel();         // wheel notches in the menus since the last call, up positive
    bool leftButton();       // the left mouse button held in the game window
    void onChar(unsigned c); // window thread, WM_CHAR
    const blackout::TextInput& textInput();

} // namespace input
