#pragma once

#include <filesystem>

namespace blackout::platform
{
    // The folder Blackout's executable is in, or the current folder where the system does
    // not say.
    std::filesystem::path executableDirectory();
}
