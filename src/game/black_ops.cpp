#include "game/black_ops.h"
#include "mods/lifecycle/ModManager.hpp"
#include "mods/services/Providers.hpp"
namespace game {
bool TakeBlackOpsPage() {
    auto menu = mods::Service<mods::BlackOpsMenu>("mission.blackops.1");
    return menu && menu->takePage();
}
bool BlackOpsRifleEnabled() {
    auto menu = mods::Service<mods::BlackOpsMenu>("mission.blackops.1");
    return menu && menu->rifle();
}
void ToggleBlackOpsRifle() {
    if (auto menu = mods::Service<mods::BlackOpsMenu>("mission.blackops.1")) menu->toggle();
}
void StartBlackOpsMission(X86Context& ctx) { kernel::CallGuest(ctx, 0x124cf0, {0}); }
}
// Existing code DLLs may import these former overrides from the host.
X86_EXTERN_FUNC(__imp__sub_00124CF0);
X86_FUNC(sub_00124CF0) { __imp__sub_00124CF0(ctx, base); }
X86_EXTERN_FUNC(__imp__sub_001F3CC0);
X86_FUNC(sub_001F3CC0) { __imp__sub_001F3CC0(ctx, base); }
