#include "mods/symbols/FunctionAliases.hpp"
#include <algorithm>
#include <mutex>

namespace mods {
bool FunctionAliases::add(void* owner, blackout::Handle handle, const char* name, std::uint32_t address, const char* mangledName) {
    std::unique_lock lock(m_Mutex);
    if (!name || !*name) return false;
    const bool distinct = mangledName && *mangledName && std::string_view(name) != mangledName;
    if (m_Active.contains(name) || (distinct && m_Active.contains(mangledName))) return false;

    // Prepare both entries before publishing either. A failed allocation cannot leave half a pair active.
    decltype(m_Active) pending;
    auto prepare = [&](const char* spelling) {
        auto [entry, inserted] = m_Symbols.try_emplace({spelling, address});
        if (inserted) entry->second = {entry->first.first.c_str(), address, 1};
        pending.emplace(spelling, Registration{owner, handle, &entry->second});
    };
    prepare(name);
    if (distinct) prepare(mangledName);
    m_Active.merge(pending);
    return true;
}

const blackout::Symbol* FunctionAliases::find(const char* name) const {
    std::shared_lock lock(m_Mutex);
    auto entry = m_Active.find(name);
    return entry == m_Active.end() ? nullptr : entry->second.Symbol;
}

bool FunctionAliases::remove(void* owner, blackout::Handle handle) {
    std::unique_lock lock(m_Mutex);
    return std::erase_if(m_Active, [=](const auto& entry) {
        return entry.second.Owner == owner && entry.second.Handle == handle;
    }) != 0;
}

void FunctionAliases::removeOwner(void* owner) {
    std::unique_lock lock(m_Mutex);
    std::erase_if(m_Active, [owner](const auto& entry) { return entry.second.Owner == owner; });
}
}
