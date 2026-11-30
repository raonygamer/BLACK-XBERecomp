#include "game/black_ops.h"
#include "app/app.h"
#include "common/options.h"
#include "game/layout.h"
#include <cstring>

using namespace kernel;
using namespace layout;

namespace {
constexpr uint32_t kDifficulty = 0x2014C;
constexpr uint32_t kBlackOps = 3;
constexpr uint32_t kMissionLevel = 0x2020C;
constexpr uint32_t kStartSelectedMission = 0x124CF0;
bool pending = false;
bool rifle = true;

// The retail mission selector checks this same per-difficulty, per-mission unlock byte.
bool MissionAvailable(uint32_t game) {
    for (uint32_t i = 0; i < 8; ++i)
        if (G<uint8_t>(0x288648 + i) == G<uint8_t>(game + kMissionLevel))
            return G<uint8_t>(0x2D0D9E + (i + kBlackOps * 8) * 32) == 1;
    return false;
}
}

// Called by SelectedDifficulty after it records the choice. Only defer a launch the game would accept.
X86_EXTERN_FUNC(__imp__sub_00124CF0);
X86_FUNC(sub_00124CF0) {
    uint32_t game = R32(kGame);
    if (R32(ctx.esp) == 0x124F22 && game && R32(game + kDifficulty) == kBlackOps && MissionAvailable(game)) {
        rifle = game::Opt().black_ops_m16a2;
        pending = true;
        uint32_t ui = R32(kUi);
        std::strcpy(static_cast<char*>(HostPtr(ui + kTargetPage)), "OptionsMenuXbox");
        W32(ui + kPageAsked, 1);
        Return(ctx, ctx.eax, 0);
        return;
    }
    __imp__sub_00124CF0(ctx, base);
}

// The loader resolves the level resource immediately after it sets its M16A2 loadout flag.
// Clear that flag before both weapon preloading and the player's starting inventory read it.
X86_EXTERN_FUNC(__imp__sub_001F3CC0);
X86_FUNC(sub_001F3CC0) {
    if (R32(ctx.esp) == 0x1EE21F && !game::Opt().black_ops_m16a2 && R32(R32(kGame) + kDifficulty) == kBlackOps)
        G<uint8_t>(R32(kWorld) + 0x5CB1) = 0;
    __imp__sub_001F3CC0(ctx, base);
}

bool game::TakeBlackOpsPage() {
    bool requested = pending;
    pending = false;
    return requested;
}

bool game::BlackOpsRifleEnabled() { return rifle; }
void game::ToggleBlackOpsRifle() { rifle = !rifle; }

void game::StartBlackOpsMission(X86Context& ctx) {
    if (Opt().black_ops_m16a2 != rifle) {
        Opt().black_ops_m16a2 = rifle;
        app::Save();
    }
    CallGuest(ctx, kStartSelectedMission, {0});
}
