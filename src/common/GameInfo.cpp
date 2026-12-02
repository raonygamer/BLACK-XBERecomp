#include "mods/menu/PreferenceStore.hpp"
#include <blackout/ControllerInput.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "common/Aspect.hpp"
#include "common/Controller.hpp"
#include "common/Monitor.hpp"
#include "common/MouseKeyboard.hpp"
#include "common/Options.hpp"
#include "common/input/InputCapture.hpp"
#include "common/input/PortReader.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/WindowCursor.hpp>
#include <imgui.h>

namespace game
{

    namespace
    {

        constexpr uint32_t s_HostApplyDisplay = WM_APP + 1; // main.cpp's kApplyDisplay
        constexpr intptr_t s_KeyWasDown = 1 << 30;          // WM_KEYDOWN lParam: a held key's repeat

        void applyWindowCursor(HWND window)
        {
            if (!input::InputCapture::showsCursor())
            {
                if (!input::cursorShown())
                {
                    SetCursor(nullptr);
                    return;
                }
                RECT rect{};
                if (auto appearance = mods::service<blackout::WindowCursor>(blackout::WindowCursorService); appearance && GetClientRect(window, &rect))
                {
                    const auto bounds = game::presentationBounds(float(rect.right), float(rect.bottom), game::aspect());
                    if (bounds.Height > 0 && appearance->apply(static_cast<std::uint32_t>(bounds.Height)))
                        return;
                }
            }
            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));
        }

        // the panel's keys and the mouse; F3 and the display mode stay with the host
        bool message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result)
        {
            using namespace app;
            switch (msg)
            {
            case WM_DESTROY:
                mods::shutdown();
                break;
            case WM_CREATE:
                updateSplashMonitor();
                updateWindowMonitor(hwnd);
                break;
            case s_HostApplyDisplay:
                updateWindowMonitor(hwnd);
                break;
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN:
                if (!input::capturingKey() && input::InputCapture::key(int(wp), (lp & s_KeyWasDown) != 0))
                {
                    input::releaseCursor();
                    *result = 0;
                    return true;
                }
                if (!(lp & s_KeyWasDown) && input::shortcut(int(wp)))
                {
                    *result = 0;
                    return true;
                }
                break;
            case WM_SYSCOMMAND:
                // a bound Alt must not open the window menu
                if ((wp & 0xFFF0) == SC_KEYMENU)
                {
                    *result = 0;
                    return true;
                }
                break;
            case WM_CHAR:
                input::onChar(unsigned(wp));
                break;
            case WM_INPUT_DEVICE_CHANGE:
                input::pointerDeviceChanged(reinterpret_cast<void*>(lp));
                break;
            case WM_INPUT:
                input::onRawInput(reinterpret_cast<void*>(lp));
                break;
            case WM_ACTIVATE:
                if (LOWORD(wp) == WA_INACTIVE)
                    input::releaseCursor();
                break;
            case WM_SETCURSOR:
                if (LOWORD(lp) == HTCLIENT)
                {
                    applyWindowCursor(static_cast<HWND>(hwnd));
                    *result = TRUE;
                    return true;
                }
                break;
            }
            return false;
        }

        // port 0 has the keyboard; the game sees no input while the panel is open
        void pad(int port, input::Pad& pad)
        {
            if (port == 0)
                controller::poll();
            const auto ports = mods::service<blackout::ControllerPorts>(blackout::ControllerPortsService);
            if (ports)
                ports->prepareTriggers(port, pad.connected, pad.analog[6], pad.analog[7]);
            controller::PortReader::observe(pad);
            bool gameplay = !input::inMenu();
            input::seenPad(pad);
            controller::processButtons(port, pad, gameplay);
            if (port == 0)
                pad.connected = true;
            if (ports)
                ports->Response.axes(pad.lx, pad.ly, pad.rx, pad.ry);
            else if (auto response = mods::service<blackout::ControllerInput>(blackout::ControllerInputService))
                response->axes(pad.lx, pad.ly, pad.rx, pad.ry);
            if (input::InputCapture::blocksGame())
                pad = input::Pad{ .connected = pad.connected };
            else if (port == 0)
                input::keyboard(pad);
        }

        void rumble(int port, uint16_t& left, uint16_t& right)
        {
            if (auto ports = mods::service<blackout::ControllerPorts>(blackout::ControllerPortsService))
                ports->rumble(port, left, right);
            else if (auto response = mods::service<blackout::ControllerInput>(blackout::ControllerInputService))
                response->rumble(left, right);
        }

        // what the options list cannot hold
        void load(const void* table)
        {
            const toml::table& t = *static_cast<const toml::table*>(table);
            settings::PreferenceStore::instance().load(t);
        }

        void save(void* table)
        {
            toml::table& t = *static_cast<toml::table*>(table);
            settings::PreferenceStore::instance().save(t);
        }

    } // namespace

    Options& opt()
    {
        static Options s_O;
        return s_O;
    }

} // namespace game

const app::GameInfo app::kGame = {
    .title = L"Black - XBE Recomp",
    .short_title = L"Black",
    .name = L"Black",
    .log = "black",
    .settings = "black.toml",
    .splash = L"BlackLogo",
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with GlobData.bin and the "
               L"chars, data, export, language, levels, sound and videos folders beside it.",
    .images = { { "default.xbe", "Black" } },
    .load = game::load,
    .save = game::save,
    .loaded = mods::load,
    .window = [](void* hwnd)
{
    // The SDK starts a Win32 ImGui input backend. The game owns the cursor and input queue.
    auto& io = ImGui::GetIO();
    io.SetAppAcceptingEvents(false);
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    input::startMouse(hwnd);
},
    .message = game::message,
    .pad = game::pad,
    .rumble = game::rumble,
};
