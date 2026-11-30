#pragma once
#include <memory>
#include <string>
#include <vector>
namespace mods {
struct ModInfo {
    std::string UUID, Name, Version, Author, Description, Status, Activation;
    bool Enabled;
    std::string ID;
    std::vector<std::string> Dependencies;
    std::string DisableBlocker;
    bool RequiresRestart = false;
    bool PendingRestart = false;
};
void Load();
void Tick(bool gameplay, bool focused, int level);
void Shutdown();
std::vector<ModInfo> List();
bool SetEnabled(const std::string& id, bool enabled);
// The returned lease keeps the implementation alive across calls on render/input threads.
std::shared_ptr<const void> Service(const char* name);
template<class T> auto Service(const char* name) {
    return std::static_pointer_cast<const T>(Service(name));
}
}
