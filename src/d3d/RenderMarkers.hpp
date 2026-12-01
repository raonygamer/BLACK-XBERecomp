#pragma once
#include <cstdint>

namespace gpu
{
    constexpr uint32_t kClearDrawList = 0x400;
    constexpr uint32_t kClearHud = 0x800;
    constexpr uint32_t kClearPauseScene = 0x1000;
    constexpr uint32_t kClearFlashOverlay = 0x2000;
} // namespace gpu

namespace d3d
{
    void DrawList(uint32_t index);
    void Hud(bool enabled);
    void PauseScene(bool enabled);
    void FlashOverlay(bool enabled, uint32_t font0 = 0, uint32_t font1 = 0);
} // namespace d3d
