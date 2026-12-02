#include "RuntimeCandidates.hpp"
#include <algorithm>
#include <fstream>
#include <json.hpp>
#include <map>
#include <semver/semver.hpp>

namespace mods
{
    namespace
    {
        namespace fs = std::filesystem;

        struct Candidate
        {
            fs::path Directory;
            semver::version Version;
            bool Bundled, Pinned;
        };

        std::map<std::string, std::string> versionPins(const fs::path& root)
        {
            std::map<std::string, std::string> pins;
            std::error_code error;
            if (fs::exists(root / "enabled.json", error) || error)
            {
                std::ifstream input(root / "enabled.json");
                if (!input)
                    return pins;
                const auto document = nlohmann::json::parse(input, nullptr, false);
                if (!input.bad() && document.is_object() &&
                    (!document.contains("enabled") || document.at("enabled").is_object()) &&
                    document.contains("versions") && document.at("versions").is_object())
                    for (const auto& [uuid, version] : document.at("versions").items())
                        if (version.is_string())
                            pins.emplace(uuid, version.get<std::string>());
                return pins;
            }
            std::ifstream preferences(root / "preferences.txt");
            for (std::string line; std::getline(preferences, line);)
            {
                if (line.ends_with('\r'))
                    line.pop_back();
                const auto space = line.find(' ');
                if (line.starts_with('@') && space != line.npos && space > 1 && space + 1 < line.size())
                    pins[line.substr(1, space - 1)] = line.substr(space + 1);
            }
            return preferences.eof() && !preferences.bad() ? pins : std::map<std::string, std::string>{};
        }
    }

    std::vector<fs::path> runtimeCandidates(const fs::path& root)
    {
        const auto pins = versionPins(root);
        std::map<std::pair<std::string, std::string>, std::vector<Candidate>> groups;
        const auto bundled = root / "bundled";
        for (const auto& folder : { root, bundled })
        {
            std::error_code ec;
            for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
            {
                const auto& path = it->path();
                if (path == bundled)
                    continue;
                std::ifstream input(path / "mod.json");
                if (!input)
                    continue;
                try
                {
                    const auto json = nlohmann::json::parse(input, nullptr, false);
                    if (!json.is_object() || !json.value("is_runtime", false) || !fs::is_regular_file(path / "mod.dll"))
                        continue;
                    auto uuid = json.at("uuid").get<std::string>();
                    std::ranges::transform(uuid, uuid.begin(), [](unsigned char c)
                    {
                        return static_cast<char>(std::tolower(c));
                    });
                    const auto version = json.at("version").get<std::string>();
                    groups[{ json.at("id").get<std::string>(), uuid }].push_back({ path, semver::version::parse(version), folder == bundled, pins.contains(uuid) && pins.at(uuid) == version });
                }
                catch (const std::exception&)
                {
                    continue;
                }
            }
        }
        std::vector<Candidate> ordered;
        for (auto& [id, candidates] : groups)
        {
            std::ranges::sort(candidates, [](const auto& a, const auto& b)
            {
                if (a.Pinned != b.Pinned)
                    return a.Pinned;
                if (a.Version != b.Version)
                    return a.Version > b.Version;
                if (a.Bundled != b.Bundled)
                    return a.Bundled;
                return a.Directory < b.Directory;
            });
            ordered.push_back(candidates.front());
        }
        std::stable_partition(ordered.begin(), ordered.end(), [](const auto& c)
        {
            return !c.Bundled;
        });
        std::vector<fs::path> paths;
        for (const auto& candidate : ordered) paths.push_back(candidate.Directory);
        for (const auto& [id, candidates] : groups)
            for (size_t i = 1; i < candidates.size(); ++i) paths.push_back(candidates[i].Directory);
        return paths;
    }
}
