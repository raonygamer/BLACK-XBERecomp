#pragma once
#include <filesystem>

namespace mods {
unsigned ImportPackage(const std::filesystem::path& archive, const std::filesystem::path& modsDirectory);
std::filesystem::path ChoosePackage();
}
