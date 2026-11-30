#pragma once
#include "game/flash.h"
#include <array>
#include <span>
#include <vector>

namespace game {
struct MenuBounds {
    float Left, Top, Right, Bottom;
    bool valid() const { return Right > Left && Bottom > Top; }
};

class MenuOpeningGeometry {
public:
    void update(X86Context& ctx, uint32_t holder, std::span<const uint32_t> rows, float widthScale, bool showSweep);
    void alignFlash(X86Context& ctx, uint32_t flash, uint32_t row) const;
private:
    struct Point { float X, Y; };
    struct Track {
        int Depth = -1;
        uint32_t Character = 0;
        MenuBounds Extent{}, Artwork{};
        std::vector<Point> Positions;
    };
    uint32_t m_LastSearchFrame = UINT32_MAX;
    MenuBounds rowBounds(uint32_t row) const;
    std::array<float, 4> m_Axes{1, 0, 0, 1};
    MenuBounds m_Row{}, m_Target{};
    std::array<Track, 2> m_Tracks{};
};
}
