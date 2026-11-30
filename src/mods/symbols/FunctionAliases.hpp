#pragma once
#include <blackout/ModAPI.hpp>
#include <map>
#include <shared_mutex>
#include <string>

namespace mods {
class FunctionAliases {
public:
    bool add(void* owner, blackout::Handle handle, const char* name, std::uint32_t address, const char* mangledName = nullptr);
    const blackout::Symbol* find(const char* name) const;
    bool remove(void* owner, blackout::Handle handle);
    void removeOwner(void* owner);

private:
    struct Registration {
        void* Owner;
        blackout::Handle Handle;
        const blackout::Symbol* Symbol;
    };
    mutable std::shared_mutex m_Mutex;
    // findSymbol hands out raw pointers. Intern each distinct mapping for the host lifetime.
    std::map<std::pair<std::string, std::uint32_t>, blackout::Symbol> m_Symbols;
    std::map<std::string, Registration, std::less<>> m_Active;
};
}
