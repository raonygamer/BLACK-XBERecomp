#include "common/GameplayControls.hpp"
#include "common/Aspect.hpp"
#include "common/MouseKeyboard.hpp"
#include "common/PromptUI.hpp"
#include "common/Translations.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <algorithm>
#include <blackout/ControlHUD.hpp>
#include <cmath>

namespace app
{
    namespace
    {
        void caption(ImDrawList* list, const char* label, float x, float y, float size, ImU32 color)
        {
            std::string text = ui(label);
            float shadow = std::max(1.f, size / 13);
            list->AddText(prompts::hudFont(), size, { x + shadow, y + shadow }, IM_COL32(0, 0, 0, 220), text.c_str());
            list->AddText(prompts::hudFont(), size, { x, y }, color, text.c_str());
        }

        const char* key(int action)
        {
            thread_local std::string key;
            key = input::buttonKey(action);
            return key.c_str();
        }

        bool icon(int action, bool keyboard, float x, float y, float size)
        {
            auto icon = keyboard ? prompts::find("K:" + input::buttonKey(action)) : prompts::find(controller::button(action).Icon);
            if (!icon)
                return false;
            prompts::drawUIIcon(*icon, ImGui::GetBackgroundDrawList(), { x, y }, size);
            return true;
        }
    }

    void drawGameplayControls(const controller::TriggerGauges& gauges, bool keyboard)
    {
        auto provider = mods::service<blackout::ControlHUD>(blackout::ControlHUDService);
        if (!provider)
            return;
        ImVec2 screen = ImGui::GetIO().DisplaySize;
        float width = std::min(screen.x, screen.y * game::aspect());
        float height = width / game::aspect();
        auto layout = controller::layout();
        blackout::ControlCanvas canvas{ (screen.x - width) / 2, (screen.y - height) / 2, width, height, layout.action(6), layout.action(7), keyboard, {}, key, icon, [](const char* label, float size)
        {
            return prompts::hudFont()->CalcTextSizeA(size, FLT_MAX, 0, ui(label).c_str()).x;
        },
                                        [](const char* label, float x, float y, float size, uint32_t colour)
        {
            caption(ImGui::GetBackgroundDrawList(), label, x, y, size, colour);
        },
                                        [](float x, float y, float right, float bottom, uint32_t colour)
        {
            ImGui::GetBackgroundDrawList()->AddRectFilled({ x, y }, { right, bottom }, colour);
        },
                                        [](float x, float y, float bx, float by, float cx, float cy, uint32_t colour)
        {
            ImGui::GetBackgroundDrawList()->AddTriangleFilled({ x, y }, { bx, by }, { cx, cy }, colour);
        },
                                        [](float x, float y, float endX, float endY, uint32_t colour, float width)
        {
            ImGui::GetBackgroundDrawList()->AddLine({ x, y }, { endX, endY }, colour, width);
        } };
        std::ranges::copy(gauges, canvas.Gauges);
        provider->draw(canvas);
    }
}
