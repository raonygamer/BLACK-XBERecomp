// the keyboard and mouse as the controller on port 0
#include "common/mouse_keyboard.h"
#include "common/controller.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <iterator>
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
#include "common/aspect.h"
#include "common/input/InputCapture.hpp"
#include "common/menu.h"
#include "common/options.h"

namespace input
{

    namespace
    {

        HWND g_hwnd = nullptr;
        std::atomic<int> g_dx{ 0 };
        std::atomic<int> g_dy{ 0 };
        std::atomic<uint64_t> g_take_ms{ 0 };    // TakeMouse, asked every tick in play
        std::atomic<uint64_t> g_capture_ms{ 0 }; // PressedKey
        std::atomic<bool> g_settle{ false };
        std::atomic<uint64_t> g_confirm_until{ 0 };
        std::atomic<bool> g_menu{ false };
        std::atomic<bool> g_keyboard{ true };
        std::atomic<bool> g_text{ false };
        std::mutex g_chars_lock;
        std::u16string g_chars; // typed, not yet taken
        constexpr size_t kMaxChars = 64;
        std::atomic<int> g_wheel{ 0 };
        constexpr uint64_t kPlayMs = 250;
        constexpr uint64_t kTapMs = 80;
        constexpr uint64_t kCaptureMs = 250; // PressedKey asked this recently: a key capture is up
        // The wheel binds as two keys, codes Windows leaves unassigned. A notch holds what is bound to it for one tap.
        constexpr int kWheelUp = 0x0E;
        constexpr int kWheelDown = 0x0F;
        std::atomic<uint64_t> g_wheel_ms[2] = {}; // the last notch up, down

        uint64_t NowMs()
        {
            auto since = std::chrono::steady_clock::now().time_since_epoch();
            return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(since).count()) + 1;
        }

        struct Name
        {
            int vk;
            const char* name;
        };
        constexpr Name kNames[] = {
            { VK_LBUTTON, "LMB" },
            { VK_RBUTTON, "RMB" },
            { VK_MBUTTON, "MMB" },
            { VK_XBUTTON1, "Mouse4" },
            { VK_XBUTTON2, "Mouse5" },
            { kWheelUp, "Wheel Up" },
            { kWheelDown, "Wheel Down" },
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

        // not bindable: in the game's menus the arrows are the dpad, Enter accepts, Backspace backs out
        constexpr int kFixed[] = { VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_RETURN, VK_BACK };

        // US layout scan codes of the keys that move with the layout: a bind names the US key at that position
        struct Position
        {
            int vk;
            UINT scan;
        };
        constexpr Position kPositions[] = {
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

        int Code(const char* label)
        {
            if (label)
                for (const Name& key : kNames)
                    if (_stricmp(key.name, label) == 0)
                        return key.vk;
            return 0;
        }

        const char* NameOf(int vk)
        {
            for (const Name& n : kNames)
                if (n.vk == vk)
                    return n.name;
            return nullptr;
        }

        UINT ScanOf(int vk)
        {
            for (const Position& p : kPositions)
                if (p.vk == vk)
                    return p.scan;
            return 0;
        }

        // the keyboard layout the player types with, switched per window thread
        HKL Layout()
        {
            return GetKeyboardLayout(GetWindowThreadProcessId(g_hwnd, nullptr));
        }

        // the key the current layout has at the bind's position
        int LiveVk(int vk)
        {
            UINT scan = ScanOf(vk);
            if (!scan)
                return vk;
            UINT live = MapVirtualKeyExW(scan, MAPVK_VSC_TO_VK_EX, Layout());
            return live ? int(live) : vk;
        }

        // a key the window was sent, as the position bound to it
        int PositionVk(int live)
        {
            if (NameOf(live) && !ScanOf(live))
                return live;
            UINT scan = MapVirtualKeyExW(UINT(live), MAPVK_VK_TO_VSC, Layout());
            for (const Position& p : kPositions)
                if (p.scan == scan)
                    return p.vk;
            return live;
        }

        // the key as the player's keyboard labels it
        std::string Label(int vk)
        {
            int live = LiveVk(vk);
            if (live == vk)
                return NameOf(vk);
            bool alnum = (live >= 'A' && live <= 'Z') || (live >= '0' && live <= '9');
            if (alnum)
                return std::string(1, char(live));
            // the top bit flags a dead key
            UINT c = MapVirtualKeyExW(UINT(live), MAPVK_VK_TO_CHAR, Layout()) & 0x7FFF;
            // a comma would split the key list
            if (c == ',')
                return NameOf(VK_OEM_COMMA);
            if (c > ' ' && c < 0x7F)
                return std::string(1, char(c));
            return NameOf(vk);
        }

        bool Foreground()
        {
            return g_hwnd && GetForegroundWindow() == g_hwnd;
        }
        bool Active()
        {
            return Foreground() && !input::InputCapture::showsCursor();
        }
        bool Wheel(int vk)
        {
            return vk == kWheelUp || vk == kWheelDown;
        }
        bool Down(int vk)
        {
            if (Wheel(vk))
                return NowMs() - g_wheel_ms[vk == kWheelDown] < kTapMs;
            return GetAsyncKeyState(LiveVk(vk)) < 0;
        }
        bool Mouse(int vk)
        {
            bool button = vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
            return button || Wheel(vk);
        }
        bool Play()
        {
            return NowMs() - g_take_ms < kPlayMs;
        }
        bool KeyCaptureUp()
        {
            return NowMs() - g_capture_ms <= kCaptureMs;
        }

        void Clip()
        {
            RECT r;
            RECT cur;
            GetClientRect(g_hwnd, &r);
            MapWindowPoints(g_hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
            if (!GetClipCursor(&cur) || !EqualRect(&r, &cur))
                ClipCursor(&r);
        }

        // Windows asks for the cursor only when the mouse moves
        void RefreshCursor()
        {
            if (g_hwnd)
                PostMessageW(g_hwnd, WM_SETCURSOR, WPARAM(g_hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
        }

        auto Mapping()
        {
            return mods::Service<blackout::KeyboardBindings>(blackout::KeyboardBindingsService);
        }

        void SetKeyboard(bool on)
        {
            if (g_keyboard.exchange(on) != on)
                RefreshCursor();
        }

        // keys held from before the game had the input wait for release; true once none is held
        bool UpdateSettle(const blackout::KeyboardBindings* bindings)
        {
            if (!g_settle)
                return true;
            if (bindings ? bindings->anyHeld() : Down(VK_ESCAPE))
                return false;
            for (int vk : kFixed)
                if (Down(vk))
                    return false;
            g_settle = false;
            return true;
        }

        void ApplyPause(Pad& pad, bool pressed, bool menu)
        {
            static bool s_Held{}, s_Back{};
            if (pressed && !s_Held)
                s_Back = menu;
            if (pressed && !s_Back)
                pad.buttons |= 1u << 4;
            if (pressed && s_Back && menu)
                pad.analog[1] = 255;
            s_Held = pressed;
        }

    } // namespace

    void StartMouse(void* hwnd)
    {
        g_hwnd = static_cast<HWND>(hwnd);
        RAWINPUTDEVICE mouse{ 1, 2, 0, g_hwnd }; // generic desktop page, mouse usage
        RegisterRawInputDevices(&mouse, 1, sizeof(mouse));
    }

    void OnRawInput(void* handle)
    {
        RAWINPUT ri;
        UINT size = sizeof(ri);
        HRAWINPUT input = static_cast<HRAWINPUT>(handle);
        if (GetRawInputData(input, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) == UINT(-1))
            return;
        if (ri.header.dwType != RIM_TYPEMOUSE)
            return;
        const RAWMOUSE& m = ri.data.mouse;
        int notch = 0;
        if (m.usButtonFlags & RI_MOUSE_WHEEL)
            notch = SHORT(m.usButtonData) > 0 ? 1 : -1;
        // noted while the settings panel has the input too, so its key capture sees the wheel
        if (notch && Foreground())
            g_wheel_ms[notch < 0] = NowMs();
        if (!Active())
            return;
        const bool relative = !(m.usFlags & MOUSE_MOVE_ABSOLUTE);
        if (input::InputCapture::motion(relative ? m.lLastX : 0, relative ? m.lLastY : 0))
        {
            Clip();
            return;
        }
        SetKeyboard(true);
        // the cursor is free in the game's menus, where the wheel scrolls unless a key capture takes it
        if (!Play())
        {
            ClipCursor(nullptr);
            if (!KeyCaptureUp())
                g_wheel += notch;
            return;
        }
        Clip();
        if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE))
        {
            g_dx += m.lLastX;
            g_dy += m.lLastY;
        }
    }

    void ReleaseCursor()
    {
        ClipCursor(nullptr);
        g_settle = true;
    }

    bool TakeMouse(float& dx, float& dy, bool aim)
    {
        uint64_t now = NowMs();
        bool stale = now - g_take_ms.exchange(now) >= kPlayMs;
        int x = g_dx.exchange(0);
        int y = g_dy.exchange(0);
        if ((!x && !y) || stale || !Active())
            return false;
        dx = static_cast<float>(x);
        dy = static_cast<float>(y);
        if (auto response = mods::Service<mods::KeyboardResponse>(mods::KeyboardResponseService))
            response->mouseMotion(dx, dy, aim);
        return true;
    }

    void Keyboard(Pad& p)
    {
        if (!Active())
        {
            g_settle = true;
            return;
        }
        auto mapping = Mapping();
        if (!UpdateSettle(mapping.get()))
            return;
        const bool play = Play();
        const bool menu = g_menu;
        const bool typing = g_text;
        const bool fixed_down = std::any_of(std::begin(kFixed), std::end(kFixed), Down);
        blackout::KeyboardSample sample{};
        if (mapping)
            sample = mapping->sample(play, menu, typing);
        else
            sample.Pause = Down(VK_ESCAPE);
        ApplyPause(p, sample.Pause, menu);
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
        // Enter, Space and Backspace act in menus only; in play they do what they are bound to, in a name they type
        bool confirm = !play && !g_text && (Down(VK_RETURN) || Down(VK_SPACE));
        if (confirm || NowMs() < g_confirm_until)
            p.analog[0] = 0xFF;
        if ((!play && !g_text && Down(VK_BACK)) || (g_menu && Down(VK_RBUTTON)))
            p.analog[1] = 0xFF;
        // the arrows, kFixed's first four, are the dpad's bits
        if (!play)
        {
            for (int i = 0; i < 4; i++) p.buttons |= uint16_t(Down(kFixed[i]) << i);
        }
        if (fixed_down || sample.Used || sample.Pause)
            SetKeyboard(true);
    }

    void SeenPad(const Pad& p)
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
        if (p.buttons || analog || sticks || controller::ReadAimTrigger().Pressed)
            SetKeyboard(false);
    }

    void SetMenu(bool menu)
    {
        if (g_menu.exchange(menu) != menu)
            RefreshCursor();
    }

    bool KeyboardActive()
    {
        return g_keyboard;
    }
    bool InMenu()
    {
        return g_menu.load();
    }
    bool CursorShown()
    {
        return g_menu && g_keyboard;
    }

    bool Cursor(float& x, float& y, bool& down)
    {
        return Active() && CursorShown() && ReadPointer(x, y, down);
    }

    bool ReadPointer(float& x, float& y, bool& down)
    {
        POINT p;
        RECT r;
        if (!Foreground())
            return false;
        if (!GetCursorPos(&p) || !ScreenToClient(g_hwnd, &p) || !GetClientRect(g_hwnd, &r))
            return false;
        if (r.right <= 0 || r.bottom <= 0)
            return false;
        // the frame is shown in the middle of the window
        float aspect = game::Aspect();
        float w = float(r.right);
        float h = float(r.bottom);
        float vw = std::min(w, h * aspect);
        float vh = vw / aspect;
        x = (float(p.x) - (w - vw) / 2) / vw;
        y = (float(p.y) - (h - vh) / 2) / vh;
        down = Down(VK_LBUTTON);
        return true;
    }

    int TakeWheel()
    {
        return g_wheel.exchange(0);
    }

    bool LeftButton()
    {
        return Active() && !g_settle && Down(VK_LBUTTON);
    }

    void TapConfirm()
    {
        g_confirm_until = NowMs() + kTapMs;
    }

    void SetTextEntry(bool on)
    {
        if (g_text.exchange(on) == on)
            return;
        std::lock_guard lock(g_chars_lock);
        g_chars.clear();
    }

    void OnChar(unsigned c)
    {
        if (!g_text || !Active() || c > 0xFFFF)
            return;
        std::lock_guard lock(g_chars_lock);
        if (g_chars.size() < kMaxChars)
            g_chars += char16_t(c);
    }

    std::u16string TakeChars()
    {
        std::lock_guard lock(g_chars_lock);
        return std::exchange(g_chars, {});
    }

    std::string Binding(size_t action)
    {
        auto mapping = Mapping();
        return mapping ? mapping->binding(action) : "";
    }

    void Bind(size_t action, int vk, int slot)
    {
        if (auto mapping = Mapping())
            mapping->bind(action, vk, slot);
    }

    void Unbind(size_t action)
    {
        if (auto mapping = Mapping())
            mapping->unbind(action);
    }

    bool CapturingKey()
    {
        return KeyCaptureUp();
    }

    const blackout::KeyboardHardware& Hardware()
    {
        static constexpr blackout::KeyboardHardware hardware{ Code, NameOf, [](int key) -> const char*
        {
            thread_local std::string s_Label;
            s_Label = NameOf(key) ? Label(key) : "";
            return s_Label.c_str();
        }, Down, Mouse, Wheel, PressedKey };
        return hardware;
    }

    std::string ButtonKey(int button)
    {
        auto mapping = Mapping();
        return mapping ? mapping->buttonKey(button) : "";
    }

    bool CaptureCancelled()
    {
        g_capture_ms = NowMs();
        return Down(VK_ESCAPE);
    }

    int PressedKey()
    {
        g_capture_ms = NowMs();
        for (const Name& n : kNames)
            if (Down(n.vk))
                return n.vk;
        return 0;
    }

    bool HudKey(int vk)
    {
        auto mapping = Mapping();
        return mapping && !KeyCaptureUp() && mapping->matches("hide_hud", PositionVk(vk));
    }

} // namespace input
