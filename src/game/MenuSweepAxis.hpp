#pragma once
#include <cmath>

namespace game {
struct MenuSweepAxis {
    float First, Last, Low, High;

    float place(float position, float targetLow, float targetHigh, float inkLow, float inkHigh) const {
        // Retain the authored starting point even on tracks with overshoot.
        const float start = (First - Low) / (High - Low);
        const float progress = First == Last ? (position - Low) / (High - Low) :
            std::lerp(start, Last > First ? 1.f : 0.f, (position - First) / (Last - First));
        return std::lerp(targetLow - inkLow, targetHigh - inkHigh, progress);
    }
};
}
