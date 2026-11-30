#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define BLACK_MOD_HOST
#include <windows.h>
#include "SymbolRegistry.hpp"
#include "cpu/x86_context.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace mods {
const BlackSymbol* SymbolRegistry::legacySymbol(const char* name) const {
    if (!name) return nullptr;
    auto it = m_Names.find(name);
    return it == m_Names.end() ? nullptr : &it->second;
}

void SymbolRegistry::add(const std::string& name, uint32_t va) {
    auto [it, inserted] = m_Names.try_emplace(name);
    if (inserted) it->second = {it->first.c_str(), va, m_Functions.contains(va)};
}

void SymbolRegistry::build() {
    auto dll = GetModuleHandleW(L"Black.dll");
    auto mapping = reinterpret_cast<const X86FuncMapping*>(GetProcAddress(dll, "X86FuncMappings"));
    if (!mapping) throw std::runtime_error("missing loaded game function table");
    for (; mapping->host; ++mapping) {
        char name[16];
        std::snprintf(name, sizeof(name), "sub_%08X", mapping->guest);
        // Calls into a built-in host override can bypass its DLL import stub.
        auto override_fn = GetProcAddress(GetModuleHandleW(nullptr), name);
        m_Functions.emplace(mapping->guest, override_fn ? reinterpret_cast<void*>(override_fn)
                                                     : reinterpret_cast<void*>(mapping->host));
        add(name, mapping->guest);
    }
    static constexpr struct { const char* Name; uint32_t Address; } aliases[] = {
#include "mod_symbols.inc"
    };
    for (auto& alias : aliases) add(alias.Name, alias.Address);
    for (const auto& [name, symbol] : m_Names) {
        m_Symbols.push_back(symbol);
        m_PublicSymbols.push_back({symbol.name, symbol.guest_address, symbol.is_function});
    }
}

BlackGuestFn SymbolRegistry::resolve(uint32_t va) const {
    auto it = m_Functions.find(va);
    return it == m_Functions.end() ? nullptr : reinterpret_cast<BlackGuestFn>(it->second);
}

const blackout::Symbol* SymbolRegistry::find(const char* name) const {
    if (!name) return nullptr;
    auto it = std::lower_bound(m_PublicSymbols.begin(), m_PublicSymbols.end(), name,
        [](const auto& symbol, const char* key) { return std::strcmp(symbol.Name, key) < 0; });
    if (it != m_PublicSymbols.end() && std::strcmp(it->Name, name) == 0) return &*it;
    return m_Aliases.find(name);
}


bool SymbolRegistry::registerAlias(void* owner, blackout::Handle handle, const char* name,
                                   const char* mangledName, std::uint32_t address) {
    return resolve(address) && !legacySymbol(name) && !legacySymbol(mangledName) &&
           m_Aliases.add(owner, handle, name, address, mangledName);
}
}
