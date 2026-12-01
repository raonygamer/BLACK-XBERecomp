#pragma once
#include <blackout/MenuFrame.hpp>
namespace game
{
    blackout::ClipBounds ParentBounds(X86Context& ctx, uint32_t clip);
    bool ClipBox(X86Context& ctx, uint32_t clip, float box[4], bool ignore_self = false);
}
