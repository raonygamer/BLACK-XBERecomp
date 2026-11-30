#pragma once
#include "mods/manifest/Manifest.hpp"
#include <map>

namespace mods {
struct LoadPlan {
    std::vector<std::string> Order;
    std::map<std::string, std::string> Errors;
};
LoadPlan Plan(const std::map<std::string, const Manifest*>& available);
}
