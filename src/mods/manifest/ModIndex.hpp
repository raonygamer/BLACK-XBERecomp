#pragma once
#include "mods/manifest/Manifest.hpp"
#include <map>
#include <set>

namespace mods {
class ModIndex {
public:
    void add(const Manifest& manifest);
    bool ambiguous(const std::string& id) const;
    std::string resolve(const std::string& reference) const;
    void resolveDependencies(Manifest& manifest) const;
private:
    std::map<std::string, std::string> m_UUIDs;
    std::set<std::string> m_Duplicates;
};
}
