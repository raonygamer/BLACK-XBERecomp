#pragma once
#include "common/PromptArt.hpp"
#include <imgui.h>

namespace prompts
{
    ImFont* hudFont();
    void drawUIIcon(const Icon& icon, ImDrawList* list, ImVec2 at, float size, float opacity = 1.f);
}
