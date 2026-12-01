#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
namespace mods
{
    void Load();
    void Tick(bool gameplay, bool focused, int level);
    void Shutdown();
    // The returned lease keeps the implementation alive across calls on render/input threads.
    std::vector<std::shared_ptr<const void>> Services(std::string_view prefix);
    std::uint64_t ServiceRevision();
    std::shared_ptr<const void> Service(const char* name);
    template <class T>
    auto Service(const char* name)
    {
        return std::static_pointer_cast<const T>(Service(name));
    }
}
