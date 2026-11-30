#pragma once
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace mods {
class ServiceRegistry {
public:
    bool publish(void* owner, const std::atomic<bool>& active, const char* name, std::shared_ptr<const void> value);
    std::shared_ptr<const void> acquire(const char* name);
    void removeOwner(void* owner);

private:
    struct Entry {
        void* Owner;
        const std::atomic<bool>* Active;
        std::shared_ptr<const void> Value;
    };
    std::mutex m_Mutex;
    std::map<std::string, Entry, std::less<>> m_Entries;
    std::atomic<bool> m_Empty{true};
};
}
