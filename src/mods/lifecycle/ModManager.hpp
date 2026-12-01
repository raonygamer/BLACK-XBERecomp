#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
namespace mods
{
    void load();
    void tick(bool gameplay, bool focused, int level);
    void shutdown();
    // The returned lease keeps the implementation alive across calls on render/input threads.
    std::vector<std::shared_ptr<const void>> services(std::string_view prefix);
    std::uint64_t serviceRevision();
    std::shared_ptr<const void> service(const char* name);
    template <class T>
    auto service(const char* name)
    {
        return std::static_pointer_cast<const T>(service(name));
    }
}
