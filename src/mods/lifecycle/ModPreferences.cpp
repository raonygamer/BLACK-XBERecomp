#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fstream>
#include "mods/lifecycle/ModPreferences.hpp"

namespace mods {
void ModPreferences::load(const std::filesystem::path& directory) {
    m_Directory = directory;
    std::ifstream current(directory / "preferences.txt");
    if (current) {
        for (std::string line; std::getline(current, line);)
            if (line.size() > 1 && (line.front() == '+' || line.front() == '-'))
                m_Choices[line.substr(1)] = line.front() == '+';
        return;
    }
    std::ifstream legacy(directory / "enabled.txt");
    m_Legacy = legacy.is_open();
    for (std::string uuid; std::getline(legacy, uuid);) m_Choices[uuid] = true;
}

void ModPreferences::rememberLegacy(const std::string& uuid) {
    if (m_Legacy) m_Choices.try_emplace(uuid, false);
}

bool ModPreferences::requested(const std::string& uuid, bool defaultEnabled) const {
    auto it = m_Choices.find(uuid);
    return it == m_Choices.end() ? defaultEnabled : it->second;
}

bool ModPreferences::save(const std::set<std::string>& changes, bool enabled) {
    auto next = m_Choices;
    for (const auto& uuid : changes) next[uuid] = enabled;
    auto temp = m_Directory / "preferences.tmp";
    std::ofstream out(temp);
    for (const auto& [uuid, on] : next) out << (on ? '+' : '-') << uuid << '\n';
    out.close();
    if (!out || !MoveFileExW(temp.c_str(), (m_Directory / "preferences.txt").c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
    m_Choices.swap(next);
    m_Legacy = false;
    return true;
}
}
