#pragma once
#include "game/flash.h"
#include <span>
#include <vector>

namespace game {
// Reuses the page's opening flash character. Targets are visible rows in display order.
class RowReveal {
public:
    void update(X86Context& ctx, uint32_t holder, bool textAnim, std::span<const uint32_t> rows,
                int sourceDepth, float widthScale);
private:
    uint32_t m_Holder = 0, m_Character = 0, m_FirstFrame = 0, m_LastFrame = 0;
    float m_OffsetX = 0, m_OffsetY = 0;
    std::vector<uint32_t> m_Copies;
};
std::vector<uint32_t> MenuRows(X86Context& ctx, uint32_t root, uint32_t holder);
}
