#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>

#include "app/app.h"

namespace game
{

    // counts the window's moves to another monitor, with another desktop mode
    inline std::atomic<uint32_t> MonitorMoves{ 0 };

    // the output's shape, 4:3 at the narrowest: the frame is shown that wide
    inline float aspect()
    {
        // asked per HUD point: the desktop mode lookup only runs when the resolution setting changes
        static std::atomic<uint64_t> s_Key{ ~0ull };
        static std::atomic<float> s_Aspect{ 16.0f / 9.0f };
        const app::Settings& s = app::Get();
        constexpr int kMovesShift = 48; // above the height's bits
        uint64_t size = uint64_t(s.width) << 32 | s.height;
        uint64_t moves = uint64_t(MonitorMoves) << kMovesShift;
        uint64_t k = size ^ moves;
        if (s_Key.exchange(k) != k)
        {
            app::Mode m = app::Output();
            s_Aspect = std::max(float(m.width) / std::max(m.height, 1u), 4.0f / 3.0f);
        }
        return s_Aspect;
    }

    struct PresentationBounds
    {
        float Left, Top, Width, Height;
    };

    inline PresentationBounds presentationBounds(float width, float height, float frameAspect)
    {
        const float frameWidth = std::round(std::min(width, height * frameAspect));
        const float frameHeight = std::round(std::min(height, width / frameAspect));
        // A one-pixel difference between the bars keeps the frame on the output pixel grid.
        return { std::floor((width - frameWidth) * .5f), std::floor((height - frameHeight) * .5f), frameWidth, frameHeight };
    }

    // the share of the frame's width a 4:3 picture takes
    inline float narrow()
    {
        return 4.0f / 3.0f / aspect();
    }

    inline bool wide()
    {
        return aspect() > 1.34f;
    }

} // namespace game
