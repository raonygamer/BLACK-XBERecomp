#pragma once

struct X86Context;

namespace game {
bool TestMissionEnabled();
void TestMissionTick(X86Context& ctx);
}
