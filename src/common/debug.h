#pragma once
#include <atomic>
#include <cstdint>
#include <array>
#include <string>
#include <vector>

struct X86Context;
namespace debug {
#ifdef BLACK_DISABLE_DEBUG_TOOLS
inline constexpr bool enabled=false;
#else
inline constexpr bool enabled=true;
#endif
inline std::atomic<bool> flying{false}, panel{false}, ready{false};
inline std::atomic<int> mouse_x{0}, mouse_y{0}, level_request{-1};
inline std::atomic<float> speed{8.0f};
inline std::atomic<int> pickup_counts[5]{}, spawn_request{-1}, spawn_result{0};
using PickupNames = std::array<std::vector<std::string>, 5>;
void PublishPickupNames(PickupNames names);
bool BlocksInput();
void ToggleFlight();
void TogglePanel();
void Draw();
void Tick(X86Context& ctx);
void Camera(uint32_t camera);
}
