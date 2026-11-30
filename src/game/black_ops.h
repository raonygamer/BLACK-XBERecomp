#pragma once
#include "xdk/hle.h"

namespace game {
bool TakeBlackOpsPage();
bool BlackOpsRifleEnabled();
void ToggleBlackOpsRifle();
void StartBlackOpsMission(X86Context& ctx);
}
