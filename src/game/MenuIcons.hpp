#pragma once
#include <blackout/MovieSprites.hpp>
#include <vector>

namespace game
{
    const blackout::SpriteAtlas& spriteAtlas();
    void collectSprites(X86Context& cpu, std::uint32_t root, const blackout::MovieSprites* provider);
    void clearSprites();
    void swapSprites(std::vector<blackout::ViewSprite>& frame);
    const std::vector<blackout::ViewSprite>& sprites();
    void sampleMenuOverlay(std::uint32_t root);
}
