#pragma once
#include <cstdint>

// Ambient occlusion reaches the renderer as a clear with a flag no D3DCLEAR value uses, so the render thread keeps it
// in order with the draws. The packet carries projection/fog, the fallback light,
// the scene view matrix, mission ID (p[36]) and SceneCheckpoint (p[37]).
namespace gpu {
constexpr uint32_t kClearOcclusion = 0x100;
// Ordered draw-list marker; color carries 1 for first-person draws, 0 otherwise.
constexpr uint32_t kClearFirstPerson = 0x200;
constexpr uint32_t kClearDrawList = 0x400;
constexpr uint32_t kClearHud = 0x800;
constexpr uint32_t kClearPauseScene = 0x1000;
constexpr uint32_t kClearFlashOverlay = 0x2000;
constexpr uint32_t kOcclusionRects = 10;
}  // namespace gpu

namespace d3d {
enum class SceneCheckpoint { Ambient, RayEffects, TemporalOnly };
bool TemporalInputsRequested();
void FirstPerson(bool enabled);
void DrawList(uint32_t index);
void Hud(bool enabled);
void PauseScene(bool enabled);
void FlashOverlay(bool enabled, uint32_t font0 = 0, uint32_t font1 = 0);
// m: the camera to screen matrix, row vectors, as SetTransform takes it; gtao: GTAO, else SSAO
void Occlusion(const float* m, bool gtao, SceneCheckpoint checkpoint = SceneCheckpoint::Ambient);
}  // namespace d3d
