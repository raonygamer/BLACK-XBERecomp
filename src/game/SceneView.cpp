// What scene passes need from the game: its camera and the moment its world is ready for them
#include "d3d/RenderMarkers.hpp"
#include "xdk/hle.h"
#include <cstddef>

namespace
{
    struct DrawList
    {
        static constexpr uint32_t AlphaWorld = 2; // blended geometry, the last of the world
        // The first-person weapon. Normally drawn straight after the opaque world, for its depth;
        // in the other game state drawn after everything.
        static constexpr uint32_t Viewmodel = 5;
        uint8_t Data[0x18];
    };

    struct SceneDisplay
    {
        static constexpr uint32_t Current = 0x2D67F4; // pointer
        uint8_t BeforeLists[0xCA6C];
        DrawList Lists[6];
    };

    static_assert(offsetof(SceneDisplay, Lists) == 0xCA6C && sizeof(DrawList) == 0x18);
} // namespace

// sets both camera transforms of the view about to be drawn
X86_EXTERN_FUNC(GUEST_ORIG(Camera_BeginUpdate));

X86_FUNC(GUEST(Camera_BeginUpdate))
{
    GUEST_ORIG(Camera_BeginUpdate)(ctx, base);
    d3d::captureCamera();
}

// draws one sorted draw list, ESI the list
X86_EXTERN_FUNC(GUEST_ORIG(RenderList_DrawSorted));

X86_FUNC(GUEST(RenderList_DrawSorted))
{
    // passes need the world without the weapon in its depth: before the weapon, or once the world is complete
    const uint32_t display = kernel::R32(SceneDisplay::Current);
    const auto isList = [&, list = ctx.esi](uint32_t index)
    {
        return display && list == display + offsetof(SceneDisplay, Lists) + index * sizeof(DrawList);
    };
    const bool viewmodel = isList(DrawList::Viewmodel), complete = isList(DrawList::AlphaWorld);
    if (viewmodel)
        d3d::recordScenePasses();
    GUEST_ORIG(RenderList_DrawSorted)(ctx, base);
    if (viewmodel)
        d3d::finishViewmodel();
    if (complete)
        d3d::recordScenePasses();
}
