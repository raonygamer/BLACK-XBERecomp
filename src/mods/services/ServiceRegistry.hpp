#pragma once
#include <blackout/ModAPI.hpp>
#include <atomic>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>

namespace mods {
class ServiceRegistry {
public:
    bool publish(void* owner, const std::atomic<bool>& active, const char* name, std::shared_ptr<const void> value);
    std::shared_ptr<const void> acquire(const char* name);
    blackout::ServiceLease acquireForMod(const char* name, const void* caller);
    void release(blackout::ServiceLease lease);
    bool suspendClients(const void* owner);
    void resumeClients(const void* owner);
    bool hasClient(const void* owner);
    void removeOwner(void* owner);

private:
    struct Entry {
        void* Owner;
        const std::atomic<bool>* Active;
        std::shared_ptr<const void> Value;
    };
    struct Token {
        const void* Provider;
        std::shared_ptr<const void> Value;
    };
    std::map<const void*, size_t> m_Clients;
    std::set<const void*> m_Suspended;
    std::mutex m_Mutex;
    std::map<std::string, Entry, std::less<>> m_Entries;
    std::atomic<bool> m_Empty{true};
};
}
