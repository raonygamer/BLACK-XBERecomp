#include "common/Menu.hpp"
#include "app/Presentation.hpp"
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
        if (!game::sprites().empty())
        {
            ImVec2 screen = ImGui::GetIO().DisplaySize;
            const auto bounds = game::presentationBounds(screen.x, screen.y, game::aspect());
            for (const auto& icon : game::sprites())
            {
                const ImVec2 at{ bounds.Left + icon.X * bounds.Width, bounds.Top + icon.Y * bounds.Height };
                prompts::drawUIIcon(prompts::Icons[icon.Image - 1], ImGui::GetBackgroundDrawList(), at, { icon.Width * bounds.Width, icon.Height * bounds.Height }, icon.Opacity);
            }
        }
        recordFrameRate(static_cast<float>(fps));
        ImGuiIO& io = ImGui::GetIO();
        if (input::InputCapture::showsCursor())
            io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        else
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        // scale the font with the output height
        io.FontGlobalScale = std::max(1.0f, io.DisplaySize.y / 720.0f);
    }
}
