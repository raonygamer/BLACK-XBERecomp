#include "game/MenuOpeningGeometry.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>


namespace game {
using namespace kernel;
namespace {
using Matrix = std::array<float, 6>;
constexpr Matrix kIdentity{1, 0, 0, 1, 0, 0};

// Read local artwork bounds with the Flash player's own bounds walker.
MenuBounds LocalBounds(X86Context& ctx, uint32_t clip) {
    static const uint32_t result = mem::AllocSystem(sizeof(MenuBounds));
    auto matrix = HostPtr(clip + flash::kClipMatrix);
    Matrix saved;
    std::memcpy(saved.data(), matrix, sizeof(saved));
    std::memcpy(matrix, kIdentity.data(), sizeof(saved));
    ctx.eax = result;
    ctx.ecx = clip;
    CallGuest(ctx, 0xE9310, {});
    std::memcpy(matrix, saved.data(), sizeof(saved));
    MenuBounds bounds;
    std::memcpy(&bounds, HostPtr(result), sizeof(bounds));
    return bounds;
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
    if (!m_Row.valid()) {
        auto root = flash::Level(flash::kMenuLevel);
        auto selector = flash::Member(ctx, flash::Member(ctx, root, "Main"), "ButtonSelector");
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
    auto first = rows.front(), last = rows.back();
    float left = G<float>(first + flash::kClipX) + m_Row.Left;
    float right = left + (m_Row.Right - m_Row.Left)*widthScale;
    float top = G<float>(first + flash::kClipY) + m_Row.Top;
    float bottom = G<float>(last + flash::kClipY) + m_Row.Bottom;
    for (auto& track : m_Tracks) {
        if (track.Positions.empty()) continue;
        auto part = flash::ChildAtDepth(holder, track.Depth);
        if (flash::Type(part) != flash::kSprite) continue;
        auto data = R32(part + flash::kClipData);
        if (!data || data == flash::kNoData || R32(data + flash::kDataCharacter) != track.Character) continue;
        if (showSweep) G<uint32_t>(part + flash::kClipFlags) |= flash::kClipShown;
        auto b = track.Extent;
        auto point = track.Positions[std::min<size_t>(frame, track.Positions.size()-1)];
        G<float>(part + flash::kClipX) = std::lerp(left, right, (point.X-b.Left)/(b.Right-b.Left));
        G<float>(part + flash::kClipY) = std::lerp(top, bottom, (point.Y-b.Top)/(b.Bottom-b.Top));
    }
}

void MenuOpeningGeometry::alignFlash(X86Context& ctx, uint32_t clip, uint32_t row, float widthScale) const {
    if (!m_Row.valid()) return;
    auto art = LocalBounds(ctx, clip);
    if (!art.valid()) return;
    float sx = widthScale*(m_Row.Right-m_Row.Left)/(art.Right-art.Left);
    float sy = (m_Row.Bottom-m_Row.Top)/(art.Bottom-art.Top);
    G<float>(clip + flash::kClipScaleX) = sx;
    G<float>(clip + flash::kClipScaleY) = sy;
    G<float>(clip + flash::kClipX) = G<float>(row + flash::kClipX) + m_Row.Left - sx*art.Left;
    G<float>(clip + flash::kClipY) = G<float>(row + flash::kClipY) + m_Row.Top - sy*art.Top;
}
}
