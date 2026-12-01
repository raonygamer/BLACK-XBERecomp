#pragma once
#include "common/prompt_art.h"
#include "game/flash/ClipBounds.hpp"
#include "xdk/hle.h"
#include <blackout/MenuGlyphs.hpp>
#include <vector>

namespace game
{
    struct MenuIcon
    {
        const prompts::Icon* art;
        float x, y, width, height;
        float Opacity = 1.f;
    };
    const blackout::MenuGlyphs& Glyphs();
    void BeginMenuIcons();
    void ResolveMenuIcons(X86Context& ctx, uint32_t root);
    void SampleMenuOverlay(std::uint32_t root);
    bool PlaceMenuIcon(X86Context& ctx, uint32_t clip, const prompts::Icon* art, bool binding = false);
    void EndMenuIcons(float opacity);
    bool IsMenuIconAnchor(uint32_t clip);
    const std::vector<MenuIcon>& MenuIcons();
    void ClearMenuIcons();
    void SwapMenuIcons(std::vector<MenuIcon>& frame);
}
