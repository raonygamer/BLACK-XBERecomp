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

blackout::ServiceLease ServiceRegistry::acquireForMod(const char* name, const void* caller) {
    if (!name) return {};
    std::lock_guard lock(m_Mutex);
    auto it = m_Entries.find(name);
    if (it == m_Entries.end() || !it->second.Active->load()) return {};
    if (m_Suspended.contains(it->second.Owner)) return {};
    const void* provider = it->second.Owner == caller ? nullptr : it->second.Owner;
    auto token = std::make_unique<Token>(Token{provider, it->second.Value});
    if (provider) ++m_Clients[provider];
    return {token->Value.get(), token.release()};
}

void ServiceRegistry::release(blackout::ServiceLease lease) {
    std::unique_ptr<Token> token(static_cast<Token*>(lease.Token));
    if (!token || !token->Provider) return;
    std::lock_guard lock(m_Mutex);
    auto it = m_Clients.find(token->Provider);
    if (--it->second == 0) m_Clients.erase(it);
}

bool ServiceRegistry::suspendClients(const void* owner) {
    std::lock_guard lock(m_Mutex);
    if (m_Clients.contains(owner)) return false;
    m_Suspended.insert(owner);
    return true;
}

void ServiceRegistry::resumeClients(const void* owner) {
    std::lock_guard lock(m_Mutex);
    m_Suspended.erase(owner);
}

bool ServiceRegistry::hasClient(const void* owner) {
    std::lock_guard lock(m_Mutex);
    return m_Clients.contains(owner);
}

void ServiceRegistry::removeOwner(void* owner) {
    std::lock_guard lock(m_Mutex);
    std::erase_if(m_Entries, [&](const auto& item) { return item.second.Owner == owner; });
    m_Empty.store(m_Entries.empty());
}
}
