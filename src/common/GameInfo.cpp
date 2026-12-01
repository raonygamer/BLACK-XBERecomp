#include "mods/menu/PreferenceStore.hpp"
#include <algorithm>
#include <atomic>
#include <blackout/ControllerInput.hpp>
#include <cmath>
#include <iterator>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "common/Controller.hpp"
#include "common/Menu.hpp"
#include "common/Monitor.hpp"
#include "common/MouseKeyboard.hpp"
#include "common/Options.hpp"
#include "common/input/InputCapture.hpp"
#include "common/input/PortReader.hpp"
#include "core/log.h"
#include "mods/lifecycle/ModManager.hpp"

namespace game
{

    namespace
    {

        constexpr uint32_t s_HostApplyDisplay = WM_APP + 1; // main.cpp's kApplyDisplay
        constexpr intptr_t s_KeyWasDown = 1 << 30;          // WM_KEYDOWN lParam: a held key's repeat

        // the panel shows the system arrow, the game's menus their own cursor, play none
        HCURSOR windowCursor()
        {
            if (input::InputCapture::showsCursor())
                return LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
            if (input::cursorShown())
                return static_cast<HCURSOR>(app::cursorImage());
            return nullptr;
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
                if (!(lp & s_KeyWasDown) && input::hudKey(int(wp)))
                {
                    HideHUD = !HideHUD;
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
                    SetCursor(windowCursor());
                    *result = TRUE;
                    return true;
                }
                break;
            }
            return false;
        }

        // A pad that has not reported yet can read its triggers half pressed (Proton, Steam Deck): fire held.
        // A trigger counts once seen released.
        void updateTriggerRest(int port, input::Pad& pad)
        {
            constexpr uint8_t kReleased = 0x20;
            constexpr int kLeftTrigger = 6;
            static std::atomic<uint8_t> s_Rested[4]; // bit 0 left trigger, bit 1 right
            static std::atomic<bool> s_Logged;
            if (port < 0 || port > 3)
                return;
            if (!pad.connected)
            {
                s_Rested[port] = 0;
                return;
            }
            for (int t = 0; t < 2; t++)
            {
                uint8_t& value = pad.analog[kLeftTrigger + t];
                uint8_t bit = uint8_t(1u << t);
                if (value <= kReleased)
                    s_Rested[port] |= bit;
                if (s_Rested[port] & bit)
                    continue;
                if (!s_Logged.exchange(true))
                    LOGR("input: controller %d trigger pressed before a release, ignored", port + 1);
                value = 0;
            }
        }

        // port 0 has the keyboard; the game sees no input while the panel is open
        void pad(int port, input::Pad& pad)
        {
            updateTriggerRest(port, pad);
            controller::PortReader::observe(pad);
            bool gameplay = !input::inMenu();
            input::seenPad(pad);
            controller::processButtons(port, pad, gameplay);
            if (port == 0)
                pad.connected = true;
            if (auto response = mods::service<blackout::ControllerInput>(blackout::ControllerInputService))
                response->axes(pad.lx, pad.ly, pad.rx, pad.ry);
            if (input::InputCapture::blocksGame())
                pad = input::Pad{ .connected = pad.connected };
            else if (port == 0)
                input::keyboard(pad);
        }

        // the vibration at the rumble intensity, none while the keyboard and mouse are in use
        void rumble(int port, uint16_t& left, uint16_t& right)
        {
            if (port == 0 && input::keyboardActive())
                left = right = 0;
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
    .window = input::startMouse,
    .message = game::message,
    .ui = app::drawUI,
    .pad = game::pad,
    .rumble = game::rumble,
};
