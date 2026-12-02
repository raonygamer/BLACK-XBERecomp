#pragma once
#include <atomic>
#include <blackout/ModAPI.hpp>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace mods
{
    class ServiceRegistry
    {
    public:
        std::vector<std::string> names(std::string_view prefix);
        std::vector<std::shared_ptr<const void>> matching(std::string_view prefix);

        std::uint64_t revision() const
        {
            return m_Revision.load();
        }

        void changed()
        {
            ++m_Revision;
        }

        // The host owns these tables for the lifetime of the process.
        void publishHost(const char* name, const void* value);
        bool publish(void* owner, bool (*active)(const void*), const char* name, std::shared_ptr<const void> value);
        std::shared_ptr<const void> acquire(const char* name);
        blackout::ServiceLease acquireForMod(const char* name, const void* caller);
        void release(blackout::ServiceLease lease);
        bool suspendClients(const void* owner);
        void resumeClients(const void* owner);
        bool hasClient(const void* owner);
        void removeOwner(void* owner);

    private:
        struct Entry
        {
            void* Owner;
            bool (*Active)(const void*);
            std::shared_ptr<const void> Value;
        };

        struct Token
        {
            const void* Provider;
            std::shared_ptr<const void> Value;
        };

        // Window input and rendering take many short leases. Both pools are protected by m_Mutex.
        std::pmr::unsynchronized_pool_resource m_LeaseMemory;
        std::pmr::map<const void*, size_t> m_Clients{ &m_LeaseMemory };
        std::set<const void*> m_Suspended;
        std::mutex m_Mutex;
        std::map<std::string, Entry, std::less<>> m_Entries;
        std::atomic<std::uint64_t> m_Revision{ 1 };
        std::atomic<bool> m_Empty{ true };
    };
}
