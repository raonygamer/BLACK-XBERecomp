#pragma once
#include <blackout/KeyboardBindings.hpp>
#include <cstddef>
#include <string>

#include "core/input.h"

// the keyboard and mouse as the controller on port 0
namespace input
{

    void startMouse(void* hwnd);   // window thread, the game window is up
    void onRawInput(void* handle); // window thread, WM_INPUT
    void releaseCursor();          // the game lost the input: the clip goes, held keys wait for release
    void keyboard(Pad& pad);       // held keys onto port 0's pad
    // raw mouse counts since the last call, scaled by the settings; false when there are none
    bool takeMouse(float& dx, float& dy, bool aim);

    // actions the keyboard and mouse can be bound to, key names comma separated
    // letter, digit and symbol keys bind by position as the US key there; Binding and ButtonKey show the player's labels
    std::string binding(size_t action);
    // slot 0 the key, 1 its alternate (the alternate binding slot); vk 0 clears the slot. A key the other slot has moves.
    void bind(size_t action, int vk, int slot = 0);
    // every key off the action; neither this nor Bind with vk 0 leaves the settings panel without a key
    void unbind(size_t action);
    // Delete went down in the game window since the last call, the menus' key for clearing a binding
    bool capturingKey();
    const blackout::KeyboardHardware& hardware();
    bool captureCancelled();
    int pressedKey();    // a bindable key or mouse button held now, 0 for none
    bool hudKey(int vk); // the toggle HUD action is bound to this key and no key capture wants it
    // the first key bound to a pad button, upper case, empty for none: 0 to 7 A B X Y black white and the triggers,
    // 8 to 15 dpad up down left right, start, back, the thumbs
    std::string buttonKey(int button);

    // the game's own menus
    void seenPad(const Pad& pad); // a controller's report before the keys join it: its input hides the cursor
    void setMenu(bool menu);      // game thread, each tick: a menu page is up
    bool inMenu();
    bool keyboardActive(); // keyboard or mouse used last, not a controller
    bool cursorShown();    // in a menu with the keyboard or mouse used last
    // the cursor in the shown frame, 0 to 1 across and down, and the left button; false while it is not shown
    bool readPointer(float& x, float& y, bool& down);
    bool cursor(float& x, float& y, bool& down);
    int takeWheel();   // wheel notches in the menus since the last call, up positive
    bool leftButton(); // the left mouse button held in the game window
    void tapConfirm(); // a short press of A on the pad itself
    // a name being typed: the keys type (OnChar) and press nothing but the arrows and pause
    void setTextEntry(bool on); // game thread, each tick
    void onChar(unsigned c);    // window thread, WM_CHAR
    std::u16string takeChars(); // typed since the last call, Backspace as '\b', Enter as '\r'

} // namespace input
