#pragma once
// Guest objects that several hook files read
#include <cstdint>

#include "xdk/hle.h"

namespace layout
{

    // display: +0 width
    constexpr uint32_t s_Display = 0x2D67F4;
    constexpr uint32_t s_DisplayWidescreen = 0x0C;
    constexpr uint32_t s_DisplayWidth = 0xD428;
    constexpr uint32_t s_DisplayHeight = 0xD42C;
    constexpr uint32_t s_DisplayViewWidth = 0xD4C0;
    constexpr uint32_t s_DisplayAspect = 0xD4C4;
    constexpr uint32_t s_StageX = 0x295DA4; // float: the 640 Flash stage sits this far in on a widescreen

    constexpr uint32_t s_UI = 0x2D199C;
    constexpr uint32_t s_StageScaleX = 0x3710;
} // namespace layout
