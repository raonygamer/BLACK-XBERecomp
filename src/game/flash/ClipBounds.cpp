#include "ClipBounds.hpp"
#include "game/flash.h"
#include <algorithm>
#include <cstring>
using namespace kernel;
namespace
{
    // EAX is the output rectangle, ECX is the display object (US retail executable).
    constexpr uint32_t s_PlacedBounds = 0xE9310;
}
blackout::ClipBounds game::ParentBounds(X86Context& ctx, uint32_t clip)
{
    static const uint32_t out = mem::AllocSystem(sizeof(blackout::ClipBounds));
    if (!clip || !out)
        return {};
    ctx.eax = out;
    ctx.ecx = clip;
    CallGuest(ctx, s_PlacedBounds, {});
    blackout::ClipBounds result;
    std::memcpy(&result, HostPtr(out), sizeof(result));
    return result;
}

bool game::ClipBox(X86Context& ctx, uint32_t clip, float box[4], bool ignore_self)
{
    const auto bounds = ParentBounds(ctx, clip);
    if (!clip || bounds.Right < bounds.Left || bounds.Bottom < bounds.Top)
        return false;
    const float r[]{ bounds.Left, bounds.Top, bounds.Right, bounds.Bottom };
    float x[4] = { r[0], r[2], r[0], r[2] };
    float y[4] = { r[1], r[1], r[3], r[3] };
    bool shown = ignore_self || R32(clip + flash::kClipFlags) & flash::kClipShown;
    int depth = 0;
    for (uint32_t parent = R32(clip + flash::kClipParent); parent && depth < 32; depth++)
    {
        float m[6];
        std::memcpy(m, HostPtr(parent + flash::kClipMatrix), sizeof(m));
        for (int i = 0; i < 4; i++)
        {
            float px = x[i];
            x[i] = m[0] * px + m[2] * y[i] + m[4];
            y[i] = m[1] * px + m[3] * y[i] + m[5];
        }
        shown = shown && (R32(parent + flash::kClipFlags) & flash::kClipShown);
        parent = R32(parent + flash::kClipParent);
    }
    box[0] = *std::min_element(x, x + 4);
    box[1] = *std::min_element(y, y + 4);
    box[2] = *std::max_element(x, x + 4);
    box[3] = *std::max_element(y, y + 4);
    return shown;
}
