#include "Stage.hpp"
#include "game/flash.h"
#include <cmath>

namespace game
{
    const blackout::NativeStage& Stage::api()
    {
        using namespace kernel;
        static constexpr blackout::NativeStage stage{ place, [](std::uint32_t clip, std::uint32_t source, bool copyAlpha)
        {
            if (!clip || !source)
                return;
            std::memcpy(HostPtr(clip + flash::kClipColours), HostPtr(source + flash::kClipColours), flash::kColoursSize);
            if (!copyAlpha)
                G<float>(clip + flash::kClipColours) = 1.f;
        }, [](std::uint32_t clip, float red, float green, float blue)
        {
            if (!clip)
                return;
            auto* colour = static_cast<float*>(HostPtr(clip + flash::kClipColours));
            colour[1] = red;
            colour[2] = green;
            colour[3] = blue;
        } };
        return stage;
    }

    void Stage::place(std::uint32_t clip, float x, float y, float scale)
    {
        if (!clip)
            return;
        using namespace kernel;
        // Convert from stage to parent space, including the authored pauses' and frontend's transforms.
        float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
        auto parent = R32(clip + flash::kClipParent);
        for (int depth = 0; parent && depth < 32; ++depth, parent = R32(parent + flash::kClipParent))
        {
            auto m = static_cast<const float*>(HostPtr(parent + flash::kClipMatrix));
            float na = m[0] * a + m[2] * b, nc = m[0] * c + m[2] * d;
            float nx = m[0] * tx + m[2] * ty + m[4];
            b = m[1] * a + m[3] * b;
            d = m[1] * c + m[3] * d;
            ty = m[1] * tx + m[3] * ty + m[5];
            a = na;
            c = nc;
            tx = nx;
        }
        float det = a * d - b * c;
        if (std::abs(det) < 0.00001f)
            return;
        auto out = static_cast<float*>(HostPtr(clip + flash::kClipMatrix));
        out[0] = d * scale / det;
        out[1] = -b * scale / det;
        out[2] = -c * scale / det;
        out[3] = a * scale / det;
        out[4] = (d * (x - tx) - c * (y - ty)) / det;
        out[5] = (a * (y - ty) - b * (x - tx)) / det;
    }
}
