#pragma once
#include "common/PromptArt.hpp"
#include "game/flash/ClipBounds.hpp"
#include "xdk/hle.h"
#include <blackout/MenuGlyphs.hpp>
#include <vector>

namespace game
{
    struct MenuIcon
    {
        const prompts::Icon* Art;
        float X, Y, Width, Height;
        float Opacity = 1.f;
    };
    const blackout::MenuGlyphs& glyphs();
    void beginMenuIcons();
    void resolveMenuIcons(X86Context& ctx, uint32_t root);
    void sampleMenuOverlay(std::uint32_t root);
    bool placeMenuIcon(X86Context& ctx, uint32_t clip, const prompts::Icon* art, bool binding = false);
    void endMenuIcons(float opacity);
    bool isMenuIconAnchor(uint32_t clip);
    const std::vector<MenuIcon>& menuIcons();
    void clearMenuIcons();
    void swapMenuIcons(std::vector<MenuIcon>& frame);
}
