#include <blackout/PortMapping.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/app.h"
#include "common/Monitor.hpp"
#include "common/Options.hpp"
#include "common/input/PortReader.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <imgui.h>

namespace game
{

    namespace
    {

        constexpr uint32_t s_HostApplyDisplay = WM_APP + 1; // main.cpp's kApplyDisplay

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
            }
            return mods::windowMessage(hwnd, msg, wp, lp, result);
        }

        void rumble(int port, uint16_t& left, uint16_t& right)
        {
            if (auto mapper = mods::service<blackout::PortMapping>(blackout::PortMappingService))
                mapper->rumble(port, left, right);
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
    .splash = L"BlackLogo",
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with GlobData.bin and the "
               L"chars, data, export, language, levels, sound and videos folders beside it.",
    .images = { { "default.xbe", "Black" } },
    .loaded = mods::load,
    .window = [](void*)
{
    // The SDK starts a Win32 ImGui input backend. The game owns the cursor and input queue.
    auto& io = ImGui::GetIO();
    io.SetAppAcceptingEvents(false);
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
},
    .message = game::message,
    .pad = controller::PortReader::map,
    .rumble = game::rumble,
};
