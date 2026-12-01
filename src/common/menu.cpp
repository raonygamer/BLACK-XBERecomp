#include "common/menu.h"
#include "common/aspect.h"
#include "common/controller.h"
#include "common/gameplay_controls.h"
#include "common/input/InputCapture.hpp"
#include "common/mouse_keyboard.h"
#include "common/options.h"
#include "common/prompt_ui.h"
#include "game/menu_icons.h"
#include <algorithm>
#include <imgui.h>
namespace app
{
    void DrawUi(double fps)
    {
        bool playing = !input::InMenu() && !game::g_focus_paused;
        bool keyboard = input::KeyboardActive();
        auto gauges = controller::Update(playing && !keyboard);
        if (playing && !game::g_hide_hud && std::chrono::steady_clock::now() < game::g_player_hud_until.load())
            DrawGameplayControls(gauges, keyboard);
        if (!game::MenuIcons().empty())
        {
            ImVec2 screen = ImGui::GetIO().DisplaySize;
            float width = std::min(screen.x, screen.y * game::Aspect());
            float height = width / game::Aspect();
            for (const auto& icon : game::MenuIcons())
            {
                float size = icon.height * height;
                ImVec2 at{ (screen.x - width) * 0.5f + icon.x * width + (icon.width * width - size) * 0.5f,
                           (screen.y - height) * 0.5f + icon.y * height };
                prompts::DrawUiIcon(*icon.art, ImGui::GetBackgroundDrawList(), at, size, icon.Opacity);
            }
        }
        game::g_fps = float(fps);
        ImGuiIO& io = ImGui::GetIO();
        if (input::InputCapture::showsCursor())
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        else
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        // scale the font with the output height
        io.FontGlobalScale = std::max(1.0f, io.DisplaySize.y / 720.0f);
    }
}
