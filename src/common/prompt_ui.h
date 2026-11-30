#pragma once
#include <imgui.h>
#include "common/prompt_art.h"

namespace prompts {
ImFont* HudFont();
void DrawUiIcon(const Icon& icon, ImDrawList* list, ImVec2 at, float size, float opacity = 1.f);
}
