#pragma once
#include <blackout/RasterView.hpp>
#include <cstdint>

namespace gpu
{
    constexpr uint32_t s_ClearDrawList = 0x400;
    constexpr uint32_t s_ClearForeground = 0x800;
    constexpr uint32_t s_ClearSceneHold = 0x1000;
    constexpr uint32_t s_ClearOverlay = 0x2000;
    constexpr uint32_t s_ClearScenePass = 0x4000; // the rectangles carry a blackout::SceneCamera
} // namespace gpu

namespace d3d
{
    blackout::RasterView exchangeView(blackout::RasterView view);
    void setForeground(bool enabled);
    void holdScene(bool enabled);
    void setOverlay(bool enabled);
    void requestTrace();
    // the game's camera has just set the view and projection transforms
    void captureCamera();
    // the world is drawn and nothing is over it yet; passes run on the first call of a frame
    void recordScenePasses();
} // namespace d3d
