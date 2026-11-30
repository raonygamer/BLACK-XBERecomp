#pragma once
#include "mods/compat/LegacyAPI.hpp"
#include "mods/symbols/FunctionAliases.hpp"
#include <span>
#include <vector>

namespace mods {
class SymbolRegistry {
public:
    void build();
    const BlackSymbol* legacySymbol(const char* name) const;
    const blackout::Symbol* find(const char* name) const;
    BlackGuestFn resolve(std::uint32_t address) const;
    std::span<const BlackSymbol> legacySymbols() const { return m_Symbols; }
    std::span<const blackout::Symbol> symbols() const { return m_PublicSymbols; }
    bool registerAlias(void* owner, blackout::Handle handle, const char* name, const char* mangledName, std::uint32_t address);
    bool remove(void* owner, blackout::Handle handle) { return m_Aliases.remove(owner, handle); }
    void removeOwner(void* owner) { m_Aliases.removeOwner(owner); }
private:
    void add(const std::string& name, std::uint32_t address);
    std::map<std::string, BlackSymbol, std::less<>> m_Names;
    std::map<std::uint32_t, void*> m_Functions;
    std::vector<BlackSymbol> m_Symbols;
    std::vector<blackout::Symbol> m_PublicSymbols;
    FunctionAliases m_Aliases;
};
}
