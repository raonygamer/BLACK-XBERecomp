#include "common/gameplay_controls.h"
#include "common/aspect.h"
#include "common/mouse_keyboard.h"
#include "common/prompt_ui.h"
#include "common/translations.h"
#include "mods/lifecycle/ModManager.hpp"
#include <algorithm>
#include <blackout/ControlHUD.hpp>
#include <cmath>

namespace app
{
    namespace
    {
        void Caption(ImDrawList* list, const char* label, float x, float y, float size, ImU32 color)
        {
            std::string text = Ui(label);
            float shadow = std::max(1.f, size / 13);
            list->AddText(prompts::HudFont(), size, { x + shadow, y + shadow }, IM_COL32(0, 0, 0, 220), text.c_str());
            list->AddText(prompts::HudFont(), size, { x, y }, color, text.c_str());
        }

        const char* Key(int action)
        {
            thread_local std::string key;
            key = input::ButtonKey(action);
            return key.c_str();
        }

        bool Icon(int action, bool keyboard, float x, float y, float size)
        {
            auto icon = keyboard ? prompts::Find("K:" + input::ButtonKey(action)) : prompts::Find(controller::Button(action).Icon);
            if (!icon)
                return false;
            prompts::DrawUiIcon(*icon, ImGui::GetBackgroundDrawList(), { x, y }, size);
            return true;
        }
    }

    void DrawGameplayControls(const controller::TriggerGauges& gauges, bool keyboard)
    {
        auto provider = mods::Service<blackout::ControlHUD>(blackout::ControlHUDService);
        if (!provider)
            return;
        ImVec2 screen = ImGui::GetIO().DisplaySize;
        float width = std::min(screen.x, screen.y * game::Aspect());
        float height = width / game::Aspect();
        auto layout = controller::Layout();
        blackout::ControlCanvas canvas{ (screen.x - width) / 2, (screen.y - height) / 2, width, height, layout.action(6), layout.action(7), keyboard, {}, Key, Icon, [](const char* label, float size)
        {
            return prompts::HudFont()->CalcTextSizeA(size, FLT_MAX, 0, Ui(label).c_str()).x;
        },
                                        [](const char* label, float x, float y, float size, uint32_t colour)
        {
            Caption(ImGui::GetBackgroundDrawList(), label, x, y, size, colour);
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
