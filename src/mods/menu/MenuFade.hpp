#pragma once
#include <algorithm>
#include <chrono>

namespace mods {
class MenuFade {
public:
    using Clock = std::chrono::steady_clock;

    void enter(bool animated, Clock::time_point now) {
        m_Animated = animated;
        m_Start = now;
        m_Leaving = false;
    }

    void leave(Clock::time_point now) {
        if (m_Leaving) return;
        m_ExitOpacity = opacity(now);
        m_Start = now;
        m_Leaving = true;
    }

    bool leaving() const { return m_Leaving; }

    float opacity(Clock::time_point now) const {
        if (!m_Animated) return m_Leaving ? 0.f : 1.f;
        const float elapsed = std::chrono::duration<float>(now - m_Start).count();
        if (m_Leaving) return std::max(0.f, m_ExitOpacity - elapsed / .16f);
        return std::clamp(elapsed / .2f, 0.f, 1.f);
    }

private:
    Clock::time_point m_Start{};
    float m_ExitOpacity = 1.f;
    bool m_Animated = false;
    bool m_Leaving = false;
};
}
