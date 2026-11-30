#pragma once
#include <vector>
#include "common/prompt_art.h"
#include "xdk/hle.h"

namespace game {
struct MenuIcon { const prompts::Icon* art; float x, y, width, height; float Opacity = 1.f; };
bool ClipBox(X86Context& ctx, uint32_t clip, float box[4], bool ignore_self = false);
void BeginMenuIcons();
void ResolveMenuIcons(X86Context& ctx, uint32_t root);
void SampleTitleWatermark();
bool PlaceMenuIcon(X86Context& ctx, uint32_t clip, const prompts::Icon* art, bool binding = false);
void EndMenuIcons(float opacity);
std::vector<MenuIcon> MenuIcons();
}
