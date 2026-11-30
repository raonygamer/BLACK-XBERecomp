#pragma once
#include "mods/lifecycle/ModManager.hpp"
#include <cstdint>

namespace mods {
class ModBrowser {
public:
    static constexpr size_t DetailLines = 10;
    bool Actions = false;
    size_t Scroll = 0;
    void focus(const std::string& uuid);
    void resetActions();
    std::string detail(size_t line) const;
    void update(const ModInfo& mod);
    void scroll(bool down);
    bool canScroll() const;
    // Coordinates use the Flash stage's 640 by 480 reference space.
    static void place(std::uint32_t clip, float x, float y, float scale);
private:
    std::string m_UUID;
    std::vector<std::string> m_Lines;
};
}
