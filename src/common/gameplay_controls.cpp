#include "common/gameplay_controls.h"
#include "common/aspect.h"
#include "common/mouse_keyboard.h"
#include "common/prompt_ui.h"
#include "common/translations.h"
#include <algorithm>
#include <cmath>

namespace app {
namespace {
constexpr const char* labels[] = {
    "RELOAD", "MELEE", "INTERACT", "SUPPRESSOR", "BLACK BUTTON", "NEXT TRACK", "GRENADE", "FIRE",
    "FIRE MODE", "HEALTH PACK", "PREVIOUS WEAPON", "SWITCH WEAPON", "PAUSE", "OBJECTIVES", "CROUCH", "AIM"
};
constexpr ImU32 brass = IM_COL32(222, 191, 112, 245);
constexpr ImU32 white = IM_COL32(241, 239, 226, 245);

void Caption(ImDrawList* list, const char* label, float x, float y, float size, ImU32 color) {
    std::string text = Ui(label);
    float shadow = std::max(1.f, size / 13);
    list->AddText(prompts::HudFont(), size, {x+shadow, y+shadow}, IM_COL32(0,0,0,220), text.c_str());
    list->AddText(prompts::HudFont(), size, {x, y}, color, text.c_str());
}

void Track(ImDrawList* list, const controller::TriggerGauge& gauge, float x, float y, float scale) {
    const float width = 86*scale;
    list->AddRectFilled({x-scale,y-8*scale},{x+width+scale,y+4*scale},IM_COL32(10,12,10,185));
    const ImU32 force_color = gauge.kickback ? IM_COL32(225, 96, 83, 220) : IM_COL32(188,158,90,190);
    for (int i = 0; i < 10; ++i) {
        float force = gauge.resistance[i];
        if (force <= 0) continue;
        list->AddRectFilled({x+width*i/10,y-(2+5*force)*scale},
                            {x+width*(i+1)/10,y}, force_color);
    }
    list->AddRectFilled({x,y},{x+width,y+3*scale},IM_COL32(125,125,112,215));
    if (gauge.travel > 0)
        list->AddRectFilled({x,y},{x+width*gauge.travel,y+3*scale},gauge.pressed ? brass : white);
    if (gauge.actuation >= 0) {
        float at = x + width*gauge.actuation;
        ImU32 color = gauge.pressed ? brass : white;
        list->AddTriangleFilled({at-3*scale,y-10*scale},{at+3*scale,y-10*scale},{at,y-6*scale},color);
        list->AddLine({at,y-6*scale},{at,y+3*scale},color,std::max(1.f,scale));
    }
}

void Hint(ImDrawList* list, int action, float x, float y, float scale, bool keyboard) {
    const auto key = keyboard ? input::ButtonKey(action) : std::string{};
    if (keyboard && key.empty()) return;
    auto icon = keyboard ? prompts::Find("K:" + key) : prompts::Find(controller::Button(action).icon);
    float label_x = x+24*scale;
    if (icon) prompts::DrawUiIcon(*icon, list, {x,y}, 19*scale);
    else {
        Caption(list,key.c_str(),x,y+3*scale,12*scale,brass);
        label_x = x + std::max(24.f,float(key.size())*8.f+4.f)*scale;
    }
    Caption(list,labels[action],label_x,y+2*scale,15*scale,white);
}
}

void DrawGameplayControls(const controller::TriggerGauges& gauges, bool keyboard) {
    ImVec2 screen = ImGui::GetIO().DisplaySize;
    float width = std::min(screen.x, screen.y*game::Aspect());
    float height = width/game::Aspect();
    float s = height/720.f;
    if (s <= 0) return;
    float x = (screen.x-width)*0.5f + width*0.055f;
    // Leave the lower-left stance indicator clear even while it fades in or out.
    float bottom = (screen.y-height)*0.5f + height*0.775f;
    auto* list = ImGui::GetBackgroundDrawList();
    const bool show_triggers = !keyboard;
    auto layout = controller::Layout();
    int left = int(layout.find('6')), right = int(layout.find('7'));
    const int actions[] = {15,7,0,2,6,11,14};
    float y = bottom - (show_triggers ? 54*s : 0);
    for (int i = int(std::size(actions))-1; i >= 0; --i) {
        int action = actions[i];
        if (show_triggers && (action == left || action == right)) continue;
        if (keyboard && input::ButtonKey(action).empty()) continue;
        y -= 21*s;
        Hint(list,action,x,y,s,keyboard);
    }
    if (show_triggers) {
        auto label = Ui(labels[left]);
        float separation = std::max(105*s,32*s + prompts::HudFont()->CalcTextSizeA(
            15*s, FLT_MAX, 0, label.c_str()).x);
        for (int i = 0; i < 2; ++i) {
            float gx = x + i*separation;
            Hint(list,i ? right : left,gx,bottom-45*s,s,false);
            Track(list,gauges[i],gx,bottom-12*s,s);
        }
    }
}
}
