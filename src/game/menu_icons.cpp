#include "game/menu_icons.h"
#include "game/layout.h"
#include <algorithm>
#include <cmath>
#include <mutex>

using namespace kernel;
using namespace layout;
namespace game {
namespace {
std::vector<MenuIcon> pending;
std::vector<MenuIcon> visible;
std::mutex lock;
}
void BeginMenuIcons() { pending.clear(); }
bool PlaceMenuIcon(X86Context& ctx, uint32_t clip, const prompts::Icon* art, bool binding) {
    if (!clip || !art) return false;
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
    pending.push_back({art, (x + inset)*sx, y*sy, size*sx, size*sy});
    return true;
}
void EndMenuIcons(float opacity) {
    for (auto& icon : pending) icon.Opacity = opacity;
    std::lock_guard guard(lock);
    visible.swap(pending);
}
std::vector<MenuIcon> MenuIcons() {
    std::lock_guard guard(lock);
    return visible;
}
}
