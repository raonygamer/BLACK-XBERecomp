#pragma once
#include <filesystem>
#include <vector>

namespace mods
{
    std::vector<std::filesystem::path> runtimeCandidates(const std::filesystem::path& root);
}
