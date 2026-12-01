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

    // timer: whole steps and parts of a step over the divisor, the step's dt and the time
    constexpr uint32_t s_TimerWholeSteps = 0x0C;
    constexpr uint32_t s_TimerPartSteps = 0x10;
    constexpr uint32_t s_TimerDivisor = 0x18;
    constexpr uint32_t s_TimerDt = 0x1C;
    constexpr uint32_t s_TimerTime = 0x20;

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

    // weapon and its data
    constexpr uint32_t s_WeaponData = 0xEC;
    constexpr uint32_t s_DataAimZoom = 0xB4; // float: 1 for a weapon that does not aim

    // UI object, the front end the menu hooks get in ebp
    constexpr uint32_t s_UI = 0x2D199C;
    constexpr uint32_t s_CallWaits = 0x374; // a call to the game waits, the page script's FEFunctionTrigger
    constexpr uint32_t s_MenuInput = 0x44C; // the menu input of this tick
    constexpr uint32_t s_WaitsForStart = 0x450;
    constexpr uint32_t s_InputOn = 0x454;
    constexpr uint32_t s_InputHeldOff = 0x455;
    constexpr uint32_t s_StageScaleX = 0x3710; // Flash stage to screen
    constexpr uint32_t s_StageScaleY = 0x3714;
    constexpr uint32_t s_PageReady = 0x381C;
    constexpr uint32_t s_TargetPage = 0x3820; // the page asked for
    constexpr uint32_t s_PageName = 0x3840;
    constexpr uint32_t s_PageAsked = 0x3884;   // 1 once a page is asked for
    constexpr uint32_t s_PageLeaving = 0x388C; // 1 as it goes
    constexpr uint32_t s_UIReady = 0x390F;
    constexpr uint32_t s_PageRunning = 2; // kPageReady once the page is ready

    // font: its glyphs by code & 0x7F
    constexpr uint32_t s_FontScale = 0x08;
    constexpr uint32_t s_FontSpacing = 0x10;
    constexpr uint32_t s_FontLastGlyph = 0x1C;
    constexpr uint32_t s_FontGlyphs = 0x20;
    // glyph
    constexpr uint32_t s_GlyphSize = 0x28;
    constexpr uint32_t s_GlyphWidth = 0x08;
    constexpr uint32_t s_GlyphLeft = 0x10;
    constexpr uint32_t s_GlyphAdvance = 0x18;
    constexpr uint32_t s_GlyphCode = 0x1C;
    constexpr uint32_t s_GlyphSpaced = 0x20;

    enum MenuInput : uint32_t
    {
        kNoInput,
        kInputUp,
        kInputDown,
        kInputLeft,
        kInputRight,
        kInputConfirm,
        kInputBack
    };

    // the page takes the menu input of this tick
    inline bool inputTaken(uint32_t ui)
    {
        using kernel::G;
        return G<uint8_t>(ui + s_UIReady) && G<uint8_t>(ui + s_InputOn) && !G<uint8_t>(ui + s_InputHeldOff);
    }

} // namespace layout
