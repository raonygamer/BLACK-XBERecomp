#pragma once
#include <blackout/MenuFrame.hpp>
namespace game
{
    blackout::ClipBounds parentBounds(X86Context& ctx, uint32_t clip);
    bool clipBox(X86Context& ctx, uint32_t clip, float box[4], bool ignore_self = false);
}
