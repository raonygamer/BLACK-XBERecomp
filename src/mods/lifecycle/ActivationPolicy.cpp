#include "mods/lifecycle/ActivationPolicy.hpp"
#include <algorithm>

namespace mods {
void ActivationPolicy::initialize(const LoadPlan& plan, const std::map<std::string, const Manifest*>& manifests,
                                  const std::set<std::string>& enabled) {
    std::set<std::string> available;
    for (const auto& uuid : plan.order) {
        const auto& manifest = *manifests.at(uuid);
        auto& required = m_Required[uuid];
        for (const auto& dep : manifest.Dependencies)
            if (!dep.Optional) required.push_back(dep.Reference);
        const bool active = enabled.contains(uuid) && std::ranges::all_of(required, [&](const auto& id) {
            return available.contains(id);
        });
        if (active) available.insert(uuid);
        if (!manifest.RequiresRestart) continue;
        if (active) m_OnUntilRestart.merge(requiredFor(uuid));
        else m_OffUntilRestart.insert(uuid);
    }
}

std::set<std::string> ActivationPolicy::requiredFor(const std::string& uuid) const {
    std::set<std::string> result;
    std::vector<std::string> queue{uuid};
    while (!queue.empty()) {
        auto id = std::move(queue.back());
        queue.pop_back();
        if (!result.insert(id).second) continue;
        const auto& required = m_Required.at(id);
        queue.insert(queue.end(), required.begin(), required.end());
    }
    return result;
}

bool ActivationPolicy::effective(const std::string& uuid, bool requested) const {
    return m_OnUntilRestart.contains(uuid) || (requested && !m_OffUntilRestart.contains(uuid));
}
}
