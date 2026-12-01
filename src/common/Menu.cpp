#include "common/Menu.hpp"
#include "common/Aspect.hpp"
#include "common/Controller.hpp"
#include "common/GameplayControls.hpp"
#include "common/MouseKeyboard.hpp"
#include "common/Options.hpp"
#include "common/PromptUI.hpp"
#include "common/input/InputCapture.hpp"
#include "game/MenuIcons.hpp"
#include <algorithm>
#include <imgui.h>
namespace app
{
    void drawUI(double fps)
    {
        bool playing = !input::inMenu() && !game::FocusPaused;
        bool keyboard = input::keyboardActive();
        auto gauges = controller::update(playing && !keyboard);
        if (playing && !game::HideHUD && std::chrono::steady_clock::now() < game::PlayerHUDUntil.load())
            drawGameplayControls(gauges, keyboard);
        if (!game::menuIcons().empty())
        {
            ImVec2 screen = ImGui::GetIO().DisplaySize;
            float width = std::min(screen.x, screen.y * game::aspect());
            float height = width / game::aspect();
            for (const auto& icon : game::menuIcons())
            {
                float size = icon.Height * height;
                ImVec2 at{ (screen.x - width) * 0.5f + icon.X * width + (icon.Width * width - size) * 0.5f,
                           (screen.y - height) * 0.5f + icon.Y * height };
                prompts::drawUIIcon(*icon.Art, ImGui::GetBackgroundDrawList(), at, size, icon.Opacity);
            }
        }
        game::FPS = float(fps);
        ImGuiIO& io = ImGui::GetIO();
        if (input::InputCapture::showsCursor())
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        else
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        // scale the font with the output height
        io.FontGlobalScale = std::max(1.0f, io.DisplaySize.y / 720.0f);
    }
}
