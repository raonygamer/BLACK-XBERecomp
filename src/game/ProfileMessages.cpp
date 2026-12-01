// Profile messages such as LOADING or SAVING. The game holds each one for 3.2 seconds (0x1F3140) and only then
// looks at the work behind it; the hold is now 1 second, or longer while that work is still running.
// The profile save's name is English in every language.
#include <cstring>

#include "xdk/hle.h"

using namespace kernel;

namespace
{

    // profile manager [0x2D19BC]
    constexpr uint32_t s_WorkState = 0x34; // 0x1F done, 0x20 failed, lower while running (0x1F6F60)
    constexpr uint32_t s_HoldLeft = 0x504; // float seconds, counted down each frame by 0x204C90

    constexpr float s_HoldSeconds = 1.0f;

    constexpr uint32_t s_WorkDone = 0x1F;
    constexpr uint32_t s_WorkFailed = 0x20;

    bool s_WorkStarted = false;

    bool workFinished(uint32_t manager)
    {
        uint32_t state = R32(manager + s_WorkState);
        return state == s_WorkDone || state == s_WorkFailed;
    }

    // FE_MCSAVE_PROFILE, the name the save is made and found by (0x1F78EC)
    constexpr uint32_t s_SaveName = 0x7D0DDAB7;

} // namespace

namespace game
{

    // prompts.cpp: the save's name, or a profile made in one language is not found in another
    uint32_t saveName(uint32_t id)
    {
        if (id != s_SaveName)
            return 0;
        static const uint32_t s_Name = []
        {
            uint32_t at = mem::AllocSystem(sizeof("Profile"));
            if (at)
                std::memcpy(HostPtr(at), "Profile", sizeof("Profile"));
            return at;
        }();
        return s_Name;
    }

} // namespace game

// shows a message (esi manager, edx text) and starts its hold
X86_EXTERN_FUNC(__imp__sub_001F3140);
X86_FUNC(sub_001F3140)
{
    s_WorkStarted = false;
    uint32_t manager = ctx.esi;
    __imp__sub_001F3140(ctx, base);
    if (G<float>(manager + s_HoldLeft) > 0)
        G<float>(manager + s_HoldLeft) = s_HoldSeconds;
}

// starts work (edi manager, ebx work)
X86_EXTERN_FUNC(__imp__sub_001FB560);
X86_FUNC(sub_001FB560)
{
    s_WorkStarted = true;
    __imp__sub_001FB560(ctx, base);
}

// true once the hold is over (eax manager)
X86_EXTERN_FUNC(__imp__sub_001FE1D0);
X86_FUNC(sub_001FE1D0)
{
    bool running = s_WorkStarted && !workFinished(ctx.eax);
    bool hold_over = G<float>(ctx.eax + s_HoldLeft) <= 0;
    if (running && hold_over)
    {
        Return(ctx, 0, 0); // still held
        return;
    }
    __imp__sub_001FE1D0(ctx, base);
}
