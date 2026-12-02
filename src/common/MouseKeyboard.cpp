// the keyboard and mouse as the controller on port 0
#include "common/MouseKeyboard.hpp"
#include "common/Controller.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <blackout/KeyboardPad.hpp>
#include <blackout/KeyboardShortcut.hpp>
#include <cctype>
#include <chrono>
#include <cwctype>
#include <iterator>
#include <map>
#include <mutex>
#include <string_view>
#include <utility>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/app.h"
#include "common/Aspect.hpp"
#include "common/Options.hpp"
#include "common/input/InputCapture.hpp"

namespace input
{

    namespace
    {

        HWND s_Hwnd = nullptr;
        std::atomic<int> s_Dx{ 0 };
        std::atomic<int> s_Dy{ 0 };
        std::atomic<uint64_t> s_TakeMs{ 0 };        // TakeMouse, asked every tick in play
        std::atomic<uint64_t> s_LastCaptureMS{ 0 }; // PressedKey
        std::atomic<bool> s_Menu{ false };
        std::atomic<bool> s_Keyboard{ true };
        std::mutex s_ContactLock;
        std::map<unsigned, std::uint64_t> s_Contacts;
        std::atomic<bool> s_PadContact{};
        std::atomic<unsigned> s_PadMouseButtons{};
        enum class PointerSource
        {
            Mouse,
            Controller,
            Unidentified
        };
        std::map<HANDLE, PointerSource> s_PointerSources;

        PointerSource pointerSource(HANDLE device)
        {
            if (!device)
                return PointerSource::Unidentified;
            if (auto it = s_PointerSources.find(device); it != s_PointerSources.end())
                return it->second;
            UINT length{};
            PointerSource result = PointerSource::Unidentified;
            if (GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, nullptr, &length) == 0 && length && length < 32768)
            {
                std::wstring path(length, L'\0');
                if (GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, path.data(), &length) != UINT(-1))
                {
                    std::ranges::transform(path, path.begin(), [](wchar_t ch)
                    {
                        return static_cast<wchar_t>(std::towupper(ch));
                    });
                    const auto identifier = [&](std::wstring_view usb, std::wstring_view bluetooth)
                    {
                        auto pos = path.find(usb);
                        if (pos != path.npos)
                            pos += usb.size();
                        else if ((pos = path.find(bluetooth)) != path.npos)
                            pos += bluetooth.size();
                        else
                            return 0u;
                        const auto end = path.find_first_not_of(L"0123456789ABCDEF", pos);
                        if (end == path.npos || end - pos < 4)
                            return 0u;
                        // Bluetooth HID includes the vendor ID source before the four vendor digits.
                        return static_cast<unsigned>(std::wcstoul(path.c_str() + end - 4, nullptr, 16));
                    };
                    const auto vendor = identifier(L"VID_", L"VID&"), product = identifier(L"PID_", L"PID&");
                    if (vendor && product)
                        result = controller::touchpadDevice(vendor, product) ? PointerSource::Controller : PointerSource::Mouse;
                }
            }
            return s_PointerSources.emplace(device, result).first->second;
        }

        std::atomic<bool> s_Text{ false };
        std::mutex s_CharsLock;
        std::array<char16_t, 64> s_Chars{};
        std::size_t s_FirstChar{}, s_CharCount{};
        std::atomic<int> s_Wheel{ 0 };
        constexpr uint64_t s_PlayMs = 250;
        constexpr uint64_t s_TapMs = 80;
        constexpr uint64_t s_CaptureWindowMS = 250; // PressedKey asked this recently: a key capture is up
        // The wheel binds as two keys, codes Windows leaves unassigned. A notch holds what is bound to it for one tap.
        constexpr int s_WheelUp = 0x0E;
        constexpr int s_WheelDown = 0x0F;
        std::atomic<uint64_t> s_WheelMs[2] = {}; // the last notch up, down

        uint64_t nowMs()
        {
            auto since = std::chrono::steady_clock::now().time_since_epoch();
            return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(since).count()) + 1;
        }

        struct Name
        {
            int Vk;
            const char* Name;
        };

        constexpr Name s_Names[] = {
            { VK_LBUTTON, "LMB" },
            { VK_RBUTTON, "RMB" },
            { VK_MBUTTON, "MMB" },
            { VK_XBUTTON1, "Mouse4" },
            { VK_XBUTTON2, "Mouse5" },
            { s_WheelUp, "Wheel Up" },
            { s_WheelDown, "Wheel Down" },
            { VK_SPACE, "Space" },
            { VK_RETURN, "Enter" },
            { VK_ESCAPE, "Escape" },
            { VK_BACK, "Backspace" },
            { VK_TAB, "Tab" },
            { VK_SHIFT, "Shift" },
            { VK_CONTROL, "Ctrl" },
            { VK_MENU, "Alt" },
            { VK_CAPITAL, "CapsLock" },
            { VK_UP, "Up" },
            { VK_DOWN, "Down" },
            { VK_LEFT, "Left" },
            { VK_RIGHT, "Right" },
            { VK_INSERT, "Insert" },
            { VK_DELETE, "Delete" },
            { VK_HOME, "Home" },
            { VK_END, "End" },
            { VK_PRIOR, "PageUp" },
            { VK_NEXT, "PageDown" },
            { 'A', "A" },
            { 'B', "B" },
            { 'C', "C" },
            { 'D', "D" },
            { 'E', "E" },
            { 'F', "F" },
            { 'G', "G" },
            { 'H', "H" },
            { 'I', "I" },
            { 'J', "J" },
            { 'K', "K" },
            { 'L', "L" },
            { 'M', "M" },
            { 'N', "N" },
            { 'O', "O" },
            { 'P', "P" },
            { 'Q', "Q" },
            { 'R', "R" },
            { 'S', "S" },
            { 'T', "T" },
            { 'U', "U" },
            { 'V', "V" },
            { 'W', "W" },
            { 'X', "X" },
            { 'Y', "Y" },
            { 'Z', "Z" },
            { '0', "0" },
            { '1', "1" },
            { '2', "2" },
            { '3', "3" },
            { '4', "4" },
            { '5', "5" },
            { '6', "6" },
            { '7', "7" },
            { '8', "8" },
            { '9', "9" },
            { VK_F1, "F1" },
            { VK_F2, "F2" },
            { VK_F4, "F4" },
            { VK_F5, "F5" },
            { VK_F6, "F6" },
            { VK_F7, "F7" },
            { VK_F8, "F8" },
            { VK_F9, "F9" },
            { VK_F10, "F10" },
            { VK_F11, "F11" },
            { VK_F12, "F12" },
            { VK_NUMPAD0, "Numpad0" },
            { VK_NUMPAD1, "Numpad1" },
            { VK_NUMPAD2, "Numpad2" },
            { VK_NUMPAD3, "Numpad3" },
            { VK_NUMPAD4, "Numpad4" },
            { VK_NUMPAD5, "Numpad5" },
            { VK_NUMPAD6, "Numpad6" },
            { VK_NUMPAD7, "Numpad7" },
            { VK_NUMPAD8, "Numpad8" },
            { VK_NUMPAD9, "Numpad9" },
            { VK_ADD, "NumpadPlus" },
            { VK_SUBTRACT, "NumpadMinus" },
            { VK_MULTIPLY, "NumpadStar" },
            { VK_DIVIDE, "NumpadSlash" },
            { VK_DECIMAL, "NumpadPeriod" },
            { VK_OEM_3, "Backtick" },
            { VK_OEM_MINUS, "Minus" },
            { VK_OEM_PLUS, "Equals" },
            { VK_OEM_4, "LBracket" },
            { VK_OEM_6, "RBracket" },
            { VK_OEM_5, "Backslash" },
            { VK_OEM_1, "Semicolon" },
            { VK_OEM_7, "Quote" },
            { VK_OEM_COMMA, "Comma" },
            { VK_OEM_PERIOD, "Period" },
            { VK_OEM_2, "Slash" },
        };

        // US layout scan codes of the keys that move with the layout: a bind names the US key at that position
        struct Position
        {
            int Vk;
            UINT Scan;
        };

        constexpr Position s_Positions[] = {
            { '1', 0x02 },
            { '2', 0x03 },
            { '3', 0x04 },
            { '4', 0x05 },
            { '5', 0x06 },
            { '6', 0x07 },
            { '7', 0x08 },
            { '8', 0x09 },
            { '9', 0x0A },
            { '0', 0x0B },
            { VK_OEM_MINUS, 0x0C },
            { VK_OEM_PLUS, 0x0D },
            { 'Q', 0x10 },
            { 'W', 0x11 },
            { 'E', 0x12 },
            { 'R', 0x13 },
            { 'T', 0x14 },
            { 'Y', 0x15 },
            { 'U', 0x16 },
            { 'I', 0x17 },
            { 'O', 0x18 },
            { 'P', 0x19 },
            { VK_OEM_4, 0x1A },
            { VK_OEM_6, 0x1B },
            { 'A', 0x1E },
            { 'S', 0x1F },
            { 'D', 0x20 },
            { 'F', 0x21 },
            { 'G', 0x22 },
            { 'H', 0x23 },
            { 'J', 0x24 },
            { 'K', 0x25 },
            { 'L', 0x26 },
            { VK_OEM_1, 0x27 },
            { VK_OEM_7, 0x28 },
            { VK_OEM_3, 0x29 },
            { VK_OEM_5, 0x2B },
            { 'Z', 0x2C },
            { 'X', 0x2D },
            { 'C', 0x2E },
            { 'V', 0x2F },
            { 'B', 0x30 },
            { 'N', 0x31 },
            { 'M', 0x32 },
            { VK_OEM_COMMA, 0x33 },
            { VK_OEM_PERIOD, 0x34 },
            { VK_OEM_2, 0x35 },
        };

        int code(const char* label)
        {
            if (label)
                for (const Name& key : s_Names)
                    if (_stricmp(key.Name, label) == 0)
                        return key.Vk;
            return 0;
        }

        const char* nameOf(int vk)
        {
            for (const Name& n : s_Names)
                if (n.Vk == vk)
                    return n.Name;
            return nullptr;
        }

        UINT scanOf(int vk)
        {
            for (const Position& p : s_Positions)
                if (p.Vk == vk)
                    return p.Scan;
            return 0;
        }

        // the keyboard layout the player types with, switched per window thread
        HKL layout()
        {
            return GetKeyboardLayout(GetWindowThreadProcessId(s_Hwnd, nullptr));
        }

        // the key the current layout has at the bind's position
        int liveVk(int vk)
        {
            UINT scan = scanOf(vk);
            if (!scan)
                return vk;
            UINT live = MapVirtualKeyExW(scan, MAPVK_VSC_TO_VK_EX, layout());
            return live ? int(live) : vk;
        }

        // a key the window was sent, as the position bound to it
        int positionVk(int live)
        {
            if (nameOf(live) && !scanOf(live))
                return live;
            UINT scan = MapVirtualKeyExW(UINT(live), MAPVK_VK_TO_VSC, layout());
            for (const Position& p : s_Positions)
                if (p.Scan == scan)
                    return p.Vk;
            return live;
        }

        // the key as the player's keyboard labels it
        std::string label(int vk)
        {
            int live = liveVk(vk);
            if (live == vk)
                return nameOf(vk);
            bool alnum = (live >= 'A' && live <= 'Z') || (live >= '0' && live <= '9');
            if (alnum)
                return std::string(1, char(live));
            // the top bit flags a dead key
            UINT c = MapVirtualKeyExW(UINT(live), MAPVK_VK_TO_CHAR, layout()) & 0x7FFF;
            // a comma would split the key list
            if (c == ',')
                return nameOf(VK_OEM_COMMA);
            if (c > ' ' && c < 0x7F)
                return std::string(1, char(c));
            return nameOf(vk);
        }

        bool foreground()
        {
            return s_Hwnd && GetForegroundWindow() == s_Hwnd;
        }

        bool active()
        {
            return foreground() && !input::InputCapture::showsCursor();
        }

        bool wheel(int vk)
        {
            return vk == s_WheelUp || vk == s_WheelDown;
        }

        bool keyDown(int vk)
        {
            if (wheel(vk))
                return nowMs() - s_WheelMs[vk == s_WheelDown] < s_TapMs;
            if (vk >= VK_LBUTTON && vk <= VK_XBUTTON2 && (s_PadMouseButtons.load(std::memory_order_relaxed) & (1u << vk)))
                return false;
            return GetAsyncKeyState(liveVk(vk)) < 0;
        }

        bool mouse(int vk)
        {
            bool button = vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
            return button || wheel(vk);
        }

        bool inGameplay()
        {
            return nowMs() - s_TakeMs < s_PlayMs;
        }

        bool keyCaptureUp()
        {
            return nowMs() - s_LastCaptureMS <= s_CaptureWindowMS;
        }

        void clip()
        {
            RECT r;
            RECT cur;
            GetClientRect(s_Hwnd, &r);
            MapWindowPoints(s_Hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
            if (!GetClipCursor(&cur) || !EqualRect(&r, &cur))
                ClipCursor(&r);
        }

        // Windows asks for the cursor only when the mouse moves
        void refreshCursor()
        {
            if (s_Hwnd)
                PostMessageW(s_Hwnd, WM_SETCURSOR, WPARAM(s_Hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
        }

        auto activeMapping()
        {
            return mods::service<blackout::KeyboardBindings>(blackout::KeyboardBindingsService);
        }

        void setKeyboard(bool on)
        {
            if (s_Keyboard.exchange(on) != on)
                refreshCursor();
        }

        auto keyboardPad()
        {
            return mods::service<blackout::KeyboardPad>(blackout::KeyboardPadService);
        }

    } // namespace

    void touchpad(unsigned device, int finger, bool down)
    {
        if (finger < -1 || finger > 62)
            return;
        {
            std::lock_guard lock(s_ContactLock);
            const auto bit = std::uint64_t{ 1 } << (finger + 1);
            if (down)
                s_Contacts[device] |= bit;
            else if (auto it = s_Contacts.find(device); it != s_Contacts.end() && !(it->second &= ~bit))
                s_Contacts.erase(it);
            s_PadContact.store(!s_Contacts.empty());
        }
        setKeyboard(false);
    }

    void touchpadRemoved(unsigned device)
    {
        std::lock_guard lock(s_ContactLock);
        s_Contacts.erase(device);
        s_PadContact.store(!s_Contacts.empty());
        if (s_Contacts.empty())
            s_PadMouseButtons.store(0);
    }

    void pointerDeviceChanged(void* device)
    {
        s_PointerSources.erase(device);
    }

    void startMouse(void* hwnd)
    {
        s_Hwnd = static_cast<HWND>(hwnd);
        RAWINPUTDEVICE mouse{ 1, 2, RIDEV_DEVNOTIFY, s_Hwnd }; // generic desktop page, mouse usage
        RegisterRawInputDevices(&mouse, 1, sizeof(mouse));
    }

    void onRawInput(void* handle)
    {
        RAWINPUT ri;
        UINT size = sizeof(ri);
        HRAWINPUT input = static_cast<HRAWINPUT>(handle);
        if (GetRawInputData(input, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == UINT(-1))
            return;
        if (ri.header.dwType != RIM_TYPEMOUSE)
            return;
        const RAWMOUSE& m = ri.data.mouse;
        if (!m.lLastX && !m.lLastY && !m.usButtonFlags)
            return;
        const auto source = pointerSource(ri.header.hDevice);
        const bool pad = source == PointerSource::Controller || (source == PointerSource::Unidentified && s_PadContact.load());
        unsigned remainingFlags = m.usButtonFlags;
        constexpr unsigned buttons[]{ VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
        for (unsigned i = 0; i < std::size(buttons); ++i)
        {
            const auto mask = 1u << buttons[i];
            const auto down = 1u << (2 * i), up = down << 1;
            if (source == PointerSource::Unidentified && (s_PadMouseButtons.load() & mask))
                remainingFlags &= ~up;
            if (pad && (m.usButtonFlags & down))
                s_PadMouseButtons.fetch_or(mask);
            else if (m.usButtonFlags & (3u << (2 * i)))
                s_PadMouseButtons.fetch_and(~mask);
        }
        if (pad)
        {
            setKeyboard(false);
            return;
        }
        if (!remainingFlags && !m.lLastX && !m.lLastY)
            return;
        int notch = 0;
        if (m.usButtonFlags & RI_MOUSE_WHEEL)
            notch = SHORT(m.usButtonData) > 0 ? 1 : -1;
        // noted while the settings panel has the input too, so its key capture sees the wheel
        if (notch && foreground())
            s_WheelMs[notch < 0] = nowMs();
        if (!active())
            return;
        const bool relative = !(m.usFlags & MOUSE_MOVE_ABSOLUTE);
        if (input::InputCapture::motion(relative ? m.lLastX : 0, relative ? m.lLastY : 0))
        {
            clip();
            return;
        }
        setKeyboard(true);
        // the cursor is free in the game's menus, where the wheel scrolls unless a key capture takes it
        if (!inGameplay())
        {
            ClipCursor(nullptr);
            if (!keyCaptureUp())
                s_Wheel += notch;
            return;
        }
        clip();
        if (relative && !input::InputCapture::blocksGame())
        {
            s_Dx += m.lLastX;
            s_Dy += m.lLastY;
        }
    }

    void releaseCursor()
    {
        ClipCursor(nullptr);
        if (auto pad = keyboardPad())
            pad->suspend();
        std::lock_guard lock(s_CharsLock);
        s_CharCount = 0;
    }

    const blackout::RelativePointer& relativePointer()
    {
        static constexpr blackout::RelativePointer s_Relative{ [](std::int32_t& x, std::int32_t& y)
        {
            const auto now = nowMs();
            const bool stale = now - s_TakeMs.exchange(now) >= s_PlayMs;
            x = s_Dx.exchange(0);
            y = s_Dy.exchange(0);
            return (x || y) && !stale && active();
        }, InputCapture::blocksGame };
        return s_Relative;
    }

    void keyboard(Pad& p)
    {
        const auto pad = keyboardPad();
        if (!active())
        {
            if (pad)
                pad->suspend();
            return;
        }
        blackout::KeyboardSample sample{};
        if (pad)
            sample = pad->sample(inGameplay(), s_Menu, s_Text);
        else if (auto mapping = activeMapping())
            sample = mapping->sample(inGameplay(), s_Menu, s_Text);
        for (std::size_t i = 0; i < std::size(sample.Analog); ++i)
            if (sample.Analog[i])
                p.analog[i] = sample.Analog[i];
        p.buttons |= sample.Buttons;
        if (sample.LX)
            p.lx = sample.LX;
        if (sample.LY)
            p.ly = sample.LY;
        if (sample.RX)
            p.rx = sample.RX;
        if (sample.RY)
            p.ry = sample.RY;
        if (sample.Used)
            setKeyboard(true);
    }

    void seenPad(const Pad& p)
    {
        constexpr int16_t kStickPushed = 16000;
        constexpr uint8_t kAnalogPushed = 0x20;
        auto pushed = [](int16_t v)
        {
            return v > kStickPushed || v < -kStickPushed;
        };
        auto pressed = [](uint8_t a)
        {
            return a > kAnalogPushed;
        };
        bool analog = std::any_of(std::begin(p.analog), std::end(p.analog), pressed);
        bool sticks = pushed(p.lx) || pushed(p.ly) || pushed(p.rx) || pushed(p.ry);
        if (p.buttons || analog || sticks || controller::readAimTrigger().Pressed)
            setKeyboard(false);
    }

    void setMenu(bool menu)
    {
        if (s_Menu.exchange(menu) != menu)
            refreshCursor();
    }

    bool keyboardActive()
    {
        return s_Keyboard;
    }

    bool inMenu()
    {
        return s_Menu.load();
    }

    bool cursorShown()
    {
        return s_Menu && s_Keyboard;
    }

    bool cursor(float& x, float& y, bool& down)
    {
        return active() && cursorShown() && !capturingKey() && readPointer(x, y, down);
    }

    bool readPointer(float& x, float& y, bool& down)
    {
        POINT p;
        RECT r;
        if (!foreground())
            return false;
        if (!GetCursorPos(&p) || !ScreenToClient(s_Hwnd, &p) || !GetClientRect(s_Hwnd, &r))
            return false;
        if (r.right <= 0 || r.bottom <= 0)
            return false;
        const auto bounds = game::presentationBounds(float(r.right), float(r.bottom), game::aspect());
        if (bounds.Width <= 0 || bounds.Height <= 0)
            return false;
        x = (float(p.x) - bounds.Left) / bounds.Width;
        y = (float(p.y) - bounds.Top) / bounds.Height;
        down = keyDown(VK_LBUTTON);
        return true;
    }

    int takeWheel()
    {
        return s_Wheel.exchange(0);
    }

    bool leftButton()
    {
        if (!active() || !keyDown(VK_LBUTTON))
            return false;
        const auto pad = keyboardPad();
        return !pad || pad->ready();
    }

    void onChar(unsigned c)
    {
        if (c > 0xffff || !active())
            return;
        std::lock_guard lock(s_CharsLock);
        if (s_Text && s_CharCount < s_Chars.size())
        {
            s_Chars[(s_FirstChar + s_CharCount) % s_Chars.size()] = static_cast<char16_t>(c);
            ++s_CharCount;
        }
    }

    const blackout::TextInput& textInput()
    {
        static constexpr blackout::TextInput s_Input{
            [](bool enabled)
        {
            if (s_Text.load() == enabled)
                return;
            std::lock_guard lock(s_CharsLock);
            s_CharCount = 0;
            s_Text.store(enabled);
        },
            [](char16_t* unit)
        {
            std::lock_guard lock(s_CharsLock);
            if (!unit || !s_CharCount)
                return false;
            *unit = s_Chars[s_FirstChar];
            s_FirstChar = (s_FirstChar + 1) % s_Chars.size();
            --s_CharCount;
            return true;
        }
        };
        return s_Input;
    }

    std::string binding(size_t action)
    {
        auto mapping = activeMapping();
        return mapping ? mapping->binding(action) : "";
    }

    void bind(size_t action, int vk, int slot)
    {
        if (auto mapping = activeMapping())
            mapping->bind(action, vk, slot);
    }

    void unbind(size_t action)
    {
        if (auto mapping = activeMapping())
            mapping->unbind(action);
    }

    bool capturingKey()
    {
        return keyCaptureUp();
    }

    const blackout::KeyboardHardware& hardware()
    {
        static constexpr blackout::KeyboardHardware s_Hardware{ code, nameOf, [](int key) -> const char*
        {
            thread_local std::string s_Label;
            s_Label = nameOf(key) ? label(key) : "";
            return s_Label.c_str();
        }, keyDown, mouse, wheel, pressedKey };
        return s_Hardware;
    }

    std::string buttonKey(int button)
    {
        auto mapping = activeMapping();
        return mapping ? mapping->buttonKey(button) : "";
    }

    bool captureCancelled()
    {
        s_LastCaptureMS = nowMs();
        return keyDown(VK_ESCAPE);
    }

    int pressedKey()
    {
        s_LastCaptureMS = nowMs();
        for (const Name& n : s_Names)
            if (keyDown(n.Vk))
                return n.Vk;
        return 0;
    }

    bool shortcut(int vk)
    {
        if (keyCaptureUp())
            return false;
        const int key = positionVk(vk);
        for (const auto& entry : mods::services(blackout::KeyboardShortcutPrefix))
            if (std::static_pointer_cast<const blackout::KeyboardShortcut>(entry)->press(key))
                return true;
        return false;
    }

} // namespace input
