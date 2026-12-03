// What scene passes need from the game: its camera and the end of its world drawing
#include "d3d/RenderMarkers.hpp"
#include "xdk/hle.h"
#include <cstddef>

namespace
{
    struct DrawList
    {
        static constexpr uint32_t World = 2; // alpha geometry, the last of the world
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
    const uint32_t display = kernel::R32(SceneDisplay::Current);
    const bool world = display && ctx.esi == display + offsetof(SceneDisplay, Lists) + DrawList::World * sizeof(DrawList);
    GUEST_ORIG(RenderList_DrawSorted)(ctx, base);
    if (world)
        d3d::endWorld();
}
