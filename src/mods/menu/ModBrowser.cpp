#include "mods/menu/ModBrowser.hpp"
#include "game/flash.h"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace mods {
void ModBrowser::focus(const std::string& uuid) {
    if (m_UUID == uuid) return;
    m_UUID = uuid;
    resetActions();
}
void ModBrowser::resetActions() {
    Actions = false;
    Scroll = 0;
}
void ModBrowser::update(const ModInfo& mod) {
    m_Lines.clear();
    auto append = [&](const std::string& text) {
        std::istringstream words(text);
        std::string line;
        for (std::string word; words >> word;) {
            if (!line.empty() && line.size() + 1 + word.size() > 36) {
                m_Lines.push_back(std::move(line));
                line.clear();
            }
            if (!line.empty()) line += ' ';
            line += word;
        }
        if (!line.empty()) m_Lines.push_back(std::move(line));
    };
    append(mod.Name);
    append(mod.Status);
    append("Version " + mod.Version + "  /  " + mod.Author);
    if (!mod.ID.empty()) append(mod.ID);
    append(mod.Description);
    if (mod.RequiresRestart) append("Changes require a restart");
    if (!mod.DisableBlocker.empty()) append("In use by " + mod.DisableBlocker);
    for (const auto& dep : mod.Dependencies) append(dep);
    Scroll = std::min(Scroll, m_Lines.size() > DetailLines ? m_Lines.size() - DetailLines : 0);
}
std::string ModBrowser::detail(size_t line) const {
    return Scroll + line < m_Lines.size() ? m_Lines[Scroll + line] : "";
}
bool ModBrowser::canScroll() const { return m_Lines.size() > DetailLines; }
void ModBrowser::scroll(bool down) {
    if (down && Scroll + DetailLines < m_Lines.size()) ++Scroll;
    if (!down && Scroll) --Scroll;
}

void ModBrowser::Place(std::uint32_t clip, float x, float y, float scale) {
    if (!clip) return;
    using namespace kernel;
    // Convert from stage to parent space, including the authored pauses' and frontend's transforms.
    float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
    auto parent = R32(clip + flash::kClipParent);
    for (int depth = 0; parent && depth < 32; ++depth, parent = R32(parent + flash::kClipParent)) {
        auto m = static_cast<const float*>(HostPtr(parent + flash::kClipMatrix));
        float na = m[0]*a + m[2]*b, nc = m[0]*c + m[2]*d;
        float nx = m[0]*tx + m[2]*ty + m[4];
        b = m[1]*a + m[3]*b;
        d = m[1]*c + m[3]*d;
        ty = m[1]*tx + m[3]*ty + m[5];
        a = na; c = nc; tx = nx;
    }
    float det = a*d - b*c;
    if (std::abs(det) < 0.00001f) return;
    auto out = static_cast<float*>(HostPtr(clip + flash::kClipMatrix));
    out[0] = d*scale/det; out[1] = -b*scale/det;
    out[2] = -c*scale/det; out[3] = a*scale/det;
    out[4] = (d*(x-tx) - c*(y-ty))/det;
    out[5] = (a*(y-ty) - b*(x-tx))/det;
}
}
