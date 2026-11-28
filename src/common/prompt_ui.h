#pragma once
#include <imgui.h>
#include "common/prompt_art.h"

namespace prompts {
void DrawUiIcon(const Icon& icon, ImDrawList* list, ImVec2 at, float size);
}
