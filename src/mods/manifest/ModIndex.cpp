#include "mods/manifest/ModIndex.hpp"
#include <stdexcept>

namespace mods {
void ModIndex::add(const Manifest& manifest) {
    if (manifest.ID.empty()) return;
    if (!m_UUIDs.emplace(manifest.ID, manifest.UUID).second) m_Duplicates.insert(manifest.ID);
}

bool ModIndex::ambiguous(const std::string& id) const {
    return m_Duplicates.contains(id);
}

std::string ModIndex::resolve(const std::string& reference) const {
    auto it = m_UUIDs.find(reference);
    return it != m_UUIDs.end() && !ambiguous(reference) ? it->second : reference;
}

void ModIndex::resolveDependencies(Manifest& manifest) const {
    std::set<std::string> seen;
    for (auto& dependency : manifest.Dependencies) {
        dependency.Reference = resolve(dependency.Reference);
        if (dependency.Reference == manifest.UUID || !seen.insert(dependency.Reference).second)
            throw std::runtime_error("self or duplicate dependency");
    }
}
}
