#pragma once
#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace mods {
class ModPreferences {
public:
    void load(const std::filesystem::path& directory);
    bool requested(const std::string& uuid, bool defaultEnabled) const;
    bool save(const std::set<std::string>& changes, bool enabled);
    void rememberLegacy(const std::string& uuid);
private:
    std::filesystem::path m_Directory;
    std::map<std::string, bool> m_Choices;
    bool m_Legacy = false;
};
}
