#pragma once
// Guest objects that several hook files read
#include <cstdint>

#include "xdk/hle.h"

namespace layout
{

    // float seconds, the frame time the game was made for
    constexpr uint32_t s_GameFrameTime = 0x2F3A38;

    // game object
    constexpr uint32_t s_Game = 0x2D45F0;
    constexpr uint32_t s_GameState = 0x21070;
    constexpr uint32_t s_FrontEnd = 0x20220;

    // world container: its tick reads as a timer
    constexpr uint32_t s_World = 0x2D45D4;
    constexpr uint32_t s_WorldPlayer = 0x30;

    // display: +0 width
    constexpr uint32_t s_Display = 0x2D67F4;
    constexpr uint32_t s_DisplayWidescreen = 0x0C;
    constexpr uint32_t s_DisplayWidth = 0xD428;
    constexpr uint32_t s_DisplayHeight = 0xD42C;
    constexpr uint32_t s_DisplayViewWidth = 0xD4C0;
    constexpr uint32_t s_DisplayAspect = 0xD4C4;
    constexpr uint32_t s_DisplayDrawLists = 0xCA6C;
    constexpr uint32_t s_GunDrawList = 5; // the first person models
    // draw list
    constexpr uint32_t s_DrawListSize = 0x18;
    constexpr uint32_t s_DrawListRoom = 0;
    constexpr uint32_t s_DrawListCap = 0xC;
    constexpr uint32_t s_StageX = 0x295DA4; // float: the 640 Flash stage sits this far in on a widescreen

    constexpr uint32_t s_UI = 0x2D199C;
    constexpr uint32_t s_StageScaleX = 0x3710;
} // namespace layout
