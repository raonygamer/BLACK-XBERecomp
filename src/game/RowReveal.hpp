#pragma once
#include "game/MenuOpeningGeometry.hpp"
#include <span>
#include <vector>

namespace game {
// Reuses the page's opening flash character. Targets are visible rows in display order.
class RowReveal {
public:
    void update(X86Context& ctx, uint32_t holder, bool textAnim, std::span<const uint32_t> rows,
                int sourceDepth, float widthScale, bool showSweep = false);
private:
    uint32_t m_Holder = 0, m_Character = 0, m_FirstFrame = 0, m_LastFrame = 0;
    MenuOpeningGeometry m_Geometry;
    std::vector<uint32_t> m_Copies;
};
std::vector<uint32_t> MenuRows(X86Context& ctx, uint32_t root, uint32_t holder);
}
