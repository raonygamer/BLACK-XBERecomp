// The sound library's millisecond clock steps the time stamp counter since its last call: a focus pause is no time
#include "common/Options.hpp"
#include "xdk/hle.h"

using namespace kernel;

namespace
{

    constexpr uint32_t s_SoundClockLastTsc = 0x2C02A4; // low half of the counter at the clock's last step, 0x82266

    uint32_t s_PausesSeen = 0;

} // namespace

// the clock step 0x82210: clock 0x2C02A0 += counter ticks since kSoundClockLastTsc as ms
X86_EXTERN_FUNC(__imp__sub_00082210);
X86_FUNC(sub_00082210)
{
    uint32_t pauses = game::FocusPauses;
    if (game::FocusPaused || pauses != s_PausesSeen)
    {
        W32(s_SoundClockLastTsc, uint32_t(x86_rdtsc()));
        s_PausesSeen = pauses;
    }
    __imp__sub_00082210(ctx, base);
}
