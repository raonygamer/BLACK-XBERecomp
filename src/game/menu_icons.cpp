#include "game/menu_icons.h"
#include "game/layout.h"
#include "game/flash.h"
#include <algorithm>
#include <cmath>
#include <mutex>

using namespace kernel;
using namespace layout;
namespace game {
namespace {
struct IconAnchor {
    uint32_t Clip, Data, Parent;
    const prompts::Icon* Art;
    bool Binding;
};
std::vector<IconAnchor> s_Anchors;
std::vector<MenuIcon> s_Visible;
std::mutex s_Lock;
float s_Opacity = 1.f;

bool ResolveIcon(X86Context& ctx, const IconAnchor& anchor, MenuIcon& result) {
    const auto clip = anchor.Clip;
    const bool binding = anchor.Binding;
    float box[4];
    uint32_t ui = R32(kUi), display = R32(kDisplay);
    if (!ui || !display || !ClipBox(ctx, clip, box, !binding)) return false;
    float h = box[3] - box[1];
    float size = binding ? std::clamp(h, 12.f, 20.f) : std::min(box[2]-box[0], h);
    if (!(size > 0 && size < 150)) return false;
    float x = binding ? box[0] - size - 2 : (box[0] + box[2] - size)*0.5f;
    float y = (box[1] + box[3] - size)*0.5f;
    float sx = G<float>(ui + kStageScaleX) / float(R32(display + kDisplayWidth));
    float sy = G<float>(ui + kStageScaleY) / float(R32(display + kDisplayHeight));
    float inset = G<uint8_t>(display + kDisplayWidescreen) ? G<float>(kStageX) : 0;
    if (!(sx > 0 && sy > 0 && std::isfinite(sx) && std::isfinite(sy))) return false;
    float alpha = 1.f;
    for (uint32_t node = clip; node; node = R32(node + flash::kClipParent))
        alpha *= G<float>(node + flash::kClipColours);
    result = {anchor.Art, (x + inset)*sx, y*sy, size*sx, size*sy, std::clamp(std::min(s_Opacity, alpha), 0.f, 1.f)};
    return true;
}

void ResolveTree(X86Context& ctx, uint32_t parent, std::vector<MenuIcon>& icons) {
    for (auto child = flash::FirstChild(parent); child; child = R32(child + flash::kClipNext)) {
        for (const auto& anchor : s_Anchors) {
            if (anchor.Clip != child || anchor.Parent != parent || anchor.Data != R32(child + flash::kClipData)) continue;
            MenuIcon icon{};
            if (ResolveIcon(ctx, anchor, icon)) icons.push_back(icon);
        }
        if (R32(child + flash::kClipFlags) & flash::kClipShown) ResolveTree(ctx, child, icons);
    }
}
}

void BeginMenuIcons() { s_Anchors.clear(); }
bool PlaceMenuIcon(X86Context&, uint32_t clip, const prompts::Icon* art, bool binding) {
    if (!clip || !art) return false;
    s_Anchors.push_back({clip, R32(clip + flash::kClipData), R32(clip + flash::kClipParent), art, binding});
    return true;
}
void EndMenuIcons(float opacity) {
    s_Opacity = opacity;
    if (opacity <= 0 || s_Anchors.empty()) {
        std::lock_guard guard(s_Lock);
        s_Visible.clear();
    }
}
void ResolveMenuIcons(X86Context& ctx, uint32_t root) {
    std::vector<MenuIcon> icons;
    if (root && s_Opacity > 0 && !s_Anchors.empty()) ResolveTree(ctx, root, icons);
    std::lock_guard guard(s_Lock);
    s_Visible.swap(icons);
}
std::vector<MenuIcon> MenuIcons() {
    std::lock_guard guard(s_Lock);
    return s_Visible;
}
}
