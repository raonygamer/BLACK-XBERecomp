#include "mods/services/ServiceRegistry.hpp"
#include <stdexcept>

namespace mods
{
    void ServiceRegistry::publishHost(const char* name, const void* value)
    {
        if (!publish(nullptr, nullptr, name, { std::shared_ptr<const void>{}, value }))
            throw std::runtime_error(std::string("Duplicate host service: ") + name);
    }

    bool ServiceRegistry::publish(void* owner, bool (*active)(const void*), const char* name, std::shared_ptr<const void> value)
    {
        std::lock_guard lock(m_Mutex);
        bool inserted = m_Entries.try_emplace(name, Entry{ owner, active, std::move(value) }).second;
        m_Empty.store(false);
        if (inserted)
            changed();
        return inserted;
    }

    std::vector<std::string> ServiceRegistry::names(std::string_view prefix)
    {
        std::lock_guard lock(m_Mutex);
        std::vector<std::string> result;
        for (auto i = m_Entries.lower_bound(prefix); i != m_Entries.end() && i->first.starts_with(prefix); ++i)
            if ((!i->second.Active || i->second.Active(i->second.Owner)) && !m_Suspended.contains(i->second.Owner))
                result.push_back(i->first);
        return result;
    }

    std::vector<std::shared_ptr<const void>> ServiceRegistry::matching(std::string_view prefix)
    {
        std::lock_guard lock(m_Mutex);
        std::vector<std::shared_ptr<const void>> result;
        for (auto i = m_Entries.lower_bound(prefix); i != m_Entries.end() && i->first.starts_with(prefix); ++i)
            if ((!i->second.Active || i->second.Active(i->second.Owner)))
                result.push_back(i->second.Value);
        return result;
    }

    std::shared_ptr<const void> ServiceRegistry::acquire(const char* name)
    {
        if (m_Empty.load() || !name)
            return {};
        std::lock_guard lock(m_Mutex);
        auto it = m_Entries.find(name);
        if (it == m_Entries.end() || (it->second.Active && !it->second.Active(it->second.Owner)))
            return {};
        return it->second.Value;
    }

    blackout::ServiceLease ServiceRegistry::acquireForMod(const char* name, const void* caller)
    {
        if (!name)
            return {};
        std::lock_guard lock(m_Mutex);
        auto it = m_Entries.find(name);
        if (it == m_Entries.end() || (it->second.Owner != caller && it->second.Active && !it->second.Active(it->second.Owner)))
            return {};
        if (m_Suspended.contains(it->second.Owner))
            return {};
        if (!it->second.Owner)
            return { it->second.Value.get(), this };
        const void* provider = it->second.Owner == caller ? nullptr : it->second.Owner;

        std::pmr::polymorphic_allocator<Token> allocator(&m_LeaseMemory);
        auto* token = allocator.new_object<Token>(provider, it->second.Value);
        try
        {
            if (provider)
                ++m_Clients[provider];
        }
        catch (...)
        {
            allocator.delete_object(token);
            throw;
        }
        return { token->Value.get(), token };
    }

    void ServiceRegistry::release(blackout::ServiceLease lease)
    {
        if (!lease.Token || lease.Token == this)
            return;
        auto* token = static_cast<Token*>(lease.Token);
        // Drop the provider's last reference after unlocking. Its cleanup may call the registry.
        auto lifetime = std::move(token->Value);
        std::lock_guard lock(m_Mutex);
        if (token->Provider)
        {
            auto it = m_Clients.find(token->Provider);
            if (--it->second == 0)
                m_Clients.erase(it);
        }
        std::pmr::polymorphic_allocator<Token>(&m_LeaseMemory).delete_object(token);
    }

    bool ServiceRegistry::suspendClients(const void* owner)
    {
        std::lock_guard lock(m_Mutex);
        if (m_Clients.contains(owner))
            return false;
        if (m_Suspended.insert(owner).second)
            changed();
        return true;
    }

    void ServiceRegistry::resumeClients(const void* owner)
    {
        std::lock_guard lock(m_Mutex);
        if (m_Suspended.erase(owner))
            changed();
    }

    bool ServiceRegistry::hasClient(const void* owner)
    {
        std::lock_guard lock(m_Mutex);
        return m_Clients.contains(owner);
    }

    void ServiceRegistry::removeOwner(void* owner)
    {
        std::lock_guard lock(m_Mutex);
        std::erase_if(m_Entries, [&](const auto& item)
        {
            return item.second.Owner == owner;
        });
        m_Empty.store(m_Entries.empty());
        changed();
    }
}
