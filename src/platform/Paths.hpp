#pragma once

#include <filesystem>

namespace blackout::platform
{
    // The folder Blackout's executable is in, or the current folder where the system does
    // not say.
    std::filesystem::path executableDirectory();

    // A folder Blackout keeps caches in, such as compiled shaders, made if missing: in the
    // user's own data folder, or beside the executable where the system has none. Empty
    // where no folder can be made.
    std::filesystem::path cacheDirectory();
}
