// The window shown while the game code builds
#pragma once
#include <vector>

#include "app/compiler/CodeBuild.hpp"

namespace app::compiler
{

    // builds on a thread of its own; false when the build failed, the player stopped it, or chose Exit
    bool buildWithWindow(std::vector<Target>& targets);

} // namespace app::compiler
