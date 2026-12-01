#pragma once
#include <filesystem>
#include <vector>
namespace mods
{
    std::vector<std::filesystem::path> RuntimeCandidates(const std::filesystem::path& root);
}
