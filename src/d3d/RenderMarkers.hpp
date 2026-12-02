#pragma once
#include <blackout/RasterView.hpp>
#include <cstdint>

namespace gpu
{
    constexpr uint32_t s_ClearDrawList = 0x400;
    constexpr uint32_t s_ClearForeground = 0x800;
    constexpr uint32_t s_ClearPauseScene = 0x1000;
    constexpr uint32_t s_ClearOverlay = 0x2000;
} // namespace gpu

namespace d3d
{
    blackout::RasterView exchangeView(blackout::RasterView view);
    void setForeground(bool enabled);
    void pauseScene(bool enabled);
    void setOverlay(bool enabled);
    void requestTrace();
} // namespace d3d
