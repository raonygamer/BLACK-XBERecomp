#include "game/MenuOpeningGeometry.hpp"
#include "game/MenuSweepAxis.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace game {
using namespace kernel;
namespace {
using Matrix = std::array<float, 6>;
constexpr Matrix kIdentity{1, 0, 0, 1, 0, 0};

MenuBounds PlacedBounds(X86Context& ctx, uint32_t clip) {
    static const uint32_t result = mem::AllocSystem(sizeof(MenuBounds));
    ctx.eax = result;
    ctx.ecx = clip;
    CallGuest(ctx, 0xE9310, {});
    MenuBounds bounds;
    std::memcpy(&bounds, HostPtr(result), sizeof(bounds));
    return bounds;
}

MenuBounds LocalBounds(X86Context& ctx, uint32_t clip) {
    auto matrix = HostPtr(clip + flash::kClipMatrix);
    Matrix saved;
    std::memcpy(saved.data(), matrix, sizeof(saved));
    std::memcpy(matrix, kIdentity.data(), sizeof(saved));
    auto bounds = PlacedBounds(ctx, clip);
    std::memcpy(matrix, saved.data(), sizeof(saved));
    return bounds;
}

MenuBounds TransformBounds(MenuBounds bounds, const float* m) {
    const float x0 = bounds.Left*m[0], x1 = bounds.Right*m[0];
    const float x2 = bounds.Top*m[2], x3 = bounds.Bottom*m[2];
    const float y0 = bounds.Left*m[1], y1 = bounds.Right*m[1];
    const float y2 = bounds.Top*m[3], y3 = bounds.Bottom*m[3];
    return {std::min(x0,x1)+std::min(x2,x3), std::min(y0,y1)+std::min(y2,y3),
            std::max(x0,x1)+std::max(x2,x3), std::max(y0,y1)+std::max(y2,y3)};
}

// FVM sprite characters hold one list of commands per frame. PlaceObject (3)
// carries its depth and, when flag 4 is set, a six-float placement matrix.
template<class Visitor>
void Placements(uint32_t sprite, uint32_t limit, Visitor visit) {
    auto data = R32(sprite + flash::kClipData);
    if (!data || data == flash::kNoData) return;
    auto character = R32(data + flash::kDataCharacter);
    if (!character) return;
    unsigned frames = std::min(limit, R32(character + 8));
    auto table = R32(character + 12);
    for (unsigned f = 0; f < frames; ++f) {
        auto list = R32(table + f*8 + 4);
        for (unsigned i = 0; i < R32(table + f*8); ++i) {
            auto command = R32(list + 4*i);
            if (R32(command) != 3 || !(R32(command + 4) & 4)) continue;
            visit(f, int(R32(command + 8)), static_cast<const float*>(HostPtr(command + 16)));
        }
    }
}
}

void MenuOpeningGeometry::update(X86Context& ctx, uint32_t holder, std::span<const uint32_t> rows, float widthScale, bool showSweep) {
    auto root = flash::Level(flash::kMenuLevel);
    auto main = flash::Member(ctx, root, "Main");
    auto selector = flash::Member(ctx, main, "ButtonSelector");
    if (!m_Row.valid()) {
        auto box = flash::ChildAtDepth(selector, 1);
        if (!box) return;
        auto bounds = LocalBounds(ctx, box);
        if (!bounds.valid()) return;
        Placements(selector, 10, [&](unsigned, int depth, const float* matrix) {
            if (depth == 1)
                m_Row = {matrix[4]+bounds.Left*matrix[0], matrix[5]+bounds.Top*matrix[3],
                         matrix[4]+bounds.Right*matrix[0], matrix[5]+bounds.Bottom*matrix[3]};
        });
        if (!m_Row.valid()) return;
    }
    m_Axes = {1, 0, 0, 1};
    m_Target = m_Row;
    m_Target.Right = m_Row.Left + (m_Row.Right-m_Row.Left)*widthScale;
    if (showSweep) {
        // The Mods browser places its selector and rows in stage units.
        auto rowMatrix = static_cast<const float*>(HostPtr(rows.front() + flash::kClipMatrix));
        m_Target = TransformBounds(m_Target, rowMatrix);
    } else if (main && selector && R32(holder + flash::kClipParent) == main) {
        // The native button script positions ButtonSelector in Main using the button's
        // local coordinates. Its artwork and the flashes live under different parents.
        auto selectorData = R32(selector + flash::kClipData);
        if (selectorData && selectorData != flash::kNoData && R32(selectorData + flash::kDataFrame) == 9) {
            const auto h = static_cast<const float*>(HostPtr(holder + flash::kClipMatrix));
            const float det = h[0]*h[3]-h[1]*h[2];
            if (std::abs(det) > .00001f) {
                Matrix inverse{h[3]/det, -h[1]/det, -h[2]/det, h[0]/det, 0, 0};
                std::copy_n(inverse.begin(), m_Axes.size(), m_Axes.begin());
                m_Target = TransformBounds(m_Target, inverse.data());
                const float dx = inverse[0]*h[4]+inverse[2]*h[5];
                const float dy = inverse[1]*h[4]+inverse[3]*h[5];
                m_Target.Left -= dx; m_Target.Right -= dx;
                m_Target.Top -= dy; m_Target.Bottom -= dy;
            }
        }
    }
    auto frame = R32(R32(holder + flash::kClipData) + flash::kDataFrame);
    if (m_Tracks.front().Depth < 0 && frame != m_LastSearchFrame) {
        m_LastSearchFrame = frame;
        // The corner markers are adjacent anonymous sprites containing one narrow
        // stroke each. Check both orientations and both authored motion ranges.
        for (auto part = flash::FirstChild(holder); part; part = R32(part + flash::kClipNext)) {
            if (flash::Type(part) != flash::kSprite || *flash::Name(part) || flash::Depth(part) >= 16384) continue;
            int depth = flash::Depth(part);
            auto other = flash::ChildAtDepth(holder, depth + 2);
            if (flash::Type(other) != flash::kSprite || *flash::Name(other)) continue;
            auto orientation = [&](uint32_t clip) {
                auto child = flash::FirstChild(clip);
                if (!child || R32(child + flash::kClipNext)) return 0;
                auto b = LocalBounds(ctx, clip);
                auto m = static_cast<const float*>(HostPtr(clip + flash::kClipMatrix));
                float w = b.Right-b.Left, h = b.Bottom-b.Top;
                if (!b.valid()) return 0;
                float x = std::abs(m[0])*w + std::abs(m[2])*h;
                float y = std::abs(m[1])*w + std::abs(m[3])*h;
                return x > 3*y ? 1 : y > 3*x ? -1 : 0;
            };
            if (orientation(part)*orientation(other) != -1) continue;
            std::array<Track, 2> tracks;
            tracks[0].Depth = depth;
            tracks[1].Depth = depth + 2;
            tracks[0].Character = R32(R32(part + flash::kClipData) + flash::kDataCharacter);
            tracks[1].Character = R32(R32(other + flash::kClipData) + flash::kDataCharacter);
            Placements(holder, UINT32_MAX, [&](unsigned f, int layer, const float* m) {
                for (auto& track : tracks) {
                    if (layer != track.Depth) continue;
                    Point position{m[4], m[5]};
                    if (track.Positions.empty()) track.Extent = {position.X, position.Y, position.X, position.Y};
                    auto& b = track.Extent;
                    b.Left = std::min(b.Left, position.X); b.Right = std::max(b.Right, position.X);
                    b.Top = std::min(b.Top, position.Y); b.Bottom = std::max(b.Bottom, position.Y);
                    track.Positions.resize(f+1, track.Positions.empty() ? position : track.Positions.back());
                    track.Positions[f] = position;
                }
            });
            if (std::ranges::all_of(tracks, [](const Track& t) {
                return t.Extent.Right-t.Extent.Left > 40 && t.Extent.Bottom-t.Extent.Top > 20;
            })) {
                m_Tracks = std::move(tracks);
                break;
            }
        }
    }
    auto list = rowBounds(rows.front());
    for (auto row : rows.subspan(1)) {
        auto bounds = rowBounds(row);
        list.Left = std::min(list.Left, bounds.Left);
        list.Top = std::min(list.Top, bounds.Top);
        list.Right = std::max(list.Right, bounds.Right);
        list.Bottom = std::max(list.Bottom, bounds.Bottom);
    }
    for (auto& track : m_Tracks) {
        if (track.Positions.empty()) continue;
        auto part = flash::ChildAtDepth(holder, track.Depth);
        if (flash::Type(part) != flash::kSprite) continue;
        auto data = R32(part + flash::kClipData);
        if (!data || data == flash::kNoData || R32(data + flash::kDataCharacter) != track.Character) continue;
        if (showSweep) G<uint32_t>(part + flash::kClipFlags) |= flash::kClipShown;
        auto b = track.Extent;
        auto point = track.Positions[std::min<size_t>(frame, track.Positions.size()-1)];
        const auto ink = PlacedBounds(ctx, part);
        if (!ink.valid()) continue;
        const auto first = track.Positions.front();
        const auto last = track.Positions.back();
        const MenuSweepAxis horizontal{first.X, last.X, b.Left, b.Right};
        const MenuSweepAxis vertical{first.Y, last.Y, b.Top, b.Bottom};
        auto& x = G<float>(part + flash::kClipX);
        auto& y = G<float>(part + flash::kClipY);
        x = horizontal.place(point.X, list.Left, list.Right, ink.Left-x, ink.Right-x);
        y = vertical.place(point.Y, list.Top, list.Bottom, ink.Top-y, ink.Bottom-y);
    }
}

MenuBounds MenuOpeningGeometry::rowBounds(uint32_t row) const {
    float x = G<float>(row + flash::kClipX), y = G<float>(row + flash::kClipY);
    float left = m_Axes[0]*x + m_Axes[2]*y;
    float top = m_Axes[1]*x + m_Axes[3]*y;
    return {left+m_Target.Left, top+m_Target.Top, left+m_Target.Right, top+m_Target.Bottom};
}

void MenuOpeningGeometry::alignFlash(X86Context& ctx, uint32_t clip, uint32_t row) const {
    if (!m_Target.valid()) return;
    auto art = LocalBounds(ctx, clip);
    if (!art.valid()) return;
    const auto bounds = rowBounds(row);
    float sx = (bounds.Right-bounds.Left)/(art.Right-art.Left);
    float sy = (bounds.Bottom-bounds.Top)/(art.Bottom-art.Top);
    G<float>(clip + flash::kClipScaleX) = sx;
    G<float>(clip + flash::kClipScaleY) = sy;
    G<float>(clip + flash::kClipX) = bounds.Left - sx*art.Left;
    G<float>(clip + flash::kClipY) = bounds.Top - sy*art.Top;
}
}
