#include "mods/services/ServiceRegistry.hpp"

namespace mods {
bool ServiceRegistry::publish(void* owner, const std::atomic<bool>& active, const char* name,
                              std::shared_ptr<const void> value) {
    std::lock_guard lock(m_Mutex);
    bool inserted = m_Entries.try_emplace(name, Entry{owner, &active, std::move(value)}).second;
    m_Empty.store(false);
    return inserted;
}

std::shared_ptr<const void> ServiceRegistry::acquire(const char* name) {
    if (m_Empty.load() || !name) return {};
    std::lock_guard lock(m_Mutex);
    auto it = m_Entries.find(name);
    if (it == m_Entries.end() || !it->second.Active->load()) return {};
    return it->second.Value;
}

void ServiceRegistry::removeOwner(void* owner) {
    std::lock_guard lock(m_Mutex);
    std::erase_if(m_Entries, [&](const auto& item) { return item.second.Owner == owner; });
    m_Empty.store(m_Entries.empty());
}
}
