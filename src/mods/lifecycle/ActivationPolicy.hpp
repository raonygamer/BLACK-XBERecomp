#pragma once
#include "mods/manifest/DependencyOrder.hpp"
#include <set>

namespace mods {
class ActivationPolicy {
public:
    void initialize(const LoadPlan& plan, const std::map<std::string, const Manifest*>& manifests,
                    const std::set<std::string>& enabled);
    std::set<std::string> requiredFor(const std::string& uuid) const;
    bool effective(const std::string& uuid, bool requested) const;

private:
    std::map<std::string, std::vector<std::string>> m_Required;
    std::set<std::string> m_OnUntilRestart;
    std::set<std::string> m_OffUntilRestart;
};
}
