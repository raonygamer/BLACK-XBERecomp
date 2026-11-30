#include "mods/manifest/Manifest.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <json.hpp>

namespace mods {
namespace {
using Json = nlohmann::json;
std::string Text(const Json& object, const char* key) {
    auto value = object.at(key).get<std::string>();
    if (value.find_first_not_of(" \r\n\t") == std::string::npos || value.find('\0') != std::string::npos)
        throw std::runtime_error(std::string("invalid ") + key);
    return value;
}

std::string UUID(std::string id) {
    if (id.size() != 36) throw std::runtime_error("invalid UUID");
    for (size_t i = 0; i < id.size(); ++i) {
        bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? id[i] != '-' : !std::isxdigit(static_cast<unsigned char>(id[i])))
            throw std::runtime_error("invalid UUID");
        id[i] = char(std::tolower(static_cast<unsigned char>(id[i])));
    }
    if (id == "00000000-0000-0000-0000-000000000000") throw std::runtime_error("nil UUID");
    return id;
}

std::string NamedID(std::string id) {
    if (id.empty() || id.size() > 64 || id.front() < 'a' || id.front() > 'z' ||
        id.back() == '-' || id.find("--") != std::string::npos)
        throw std::runtime_error("invalid named mod ID");
    for (char ch : id)
        if (!(ch >= 'a' && ch <= 'z') && !(ch >= '0' && ch <= '9') && ch != '-')
            throw std::runtime_error("invalid named mod ID");
    return id;
}

bool HasUUIDShape(const std::string& id) {
    return id.size() == 36 && id[8] == '-' && id[13] == '-' && id[18] == '-' && id[23] == '-';
}

Range ParseRange(const std::string& text) {
    Range result;
    size_t begin = 0;
    for (;;) {
        size_t end = text.find("||", begin);
        std::istringstream words(text.substr(begin, end - begin));
        auto& group = result.emplace_back();
        bool any = false;
        for (std::string word; words >> word;) {
            any = true;
            if (word == "*") continue;
            auto split = word.find_first_not_of("<>=~^");
            auto op = word.substr(0, split);
            if (split == std::string::npos) throw std::runtime_error("missing range version");
            auto v = semver::version::parse(word.substr(split));
            if (op == "~" || op == "^") {
                group.push_back({">=", v});
                auto upper = v.next_minor();
                if (op == "^" && v.major()) upper = v.next_major();
                else if (op == "^" && !v.minor()) upper = semver::version(0, 0, v.patch() + 1);
                group.push_back({"<", upper});
            } else {
                if (op != "" && op != "=" && op != ">" && op != ">=" && op != "<" && op != "<=")
                    throw std::runtime_error("invalid range comparator");
                group.push_back({op, v});
            }
        }
        if (!any) throw std::runtime_error("empty range");
        if (end == std::string::npos) return result;
        begin = end + 2;
    }
}
}

bool Constraint::matches(const semver::version& v) const {
    if (Operator == ">") return v > Bound;
    if (Operator == ">=") return v >= Bound;
    if (Operator == "<") return v < Bound;
    if (Operator == "<=") return v <= Bound;
    return v == Bound;
}

bool Matches(const Range& range, const semver::version& version) {
    for (const auto& group : range) {
        bool allow_pre = !version.is_prerelease();
        bool matches = true;
        for (const auto& term : group) {
            const auto& b = term.Bound;
            if (b.is_prerelease() && b.major() == version.major() && b.minor() == version.minor() && b.patch() == version.patch())
                allow_pre = true;
            matches &= term.matches(version);
        }
        if (matches && allow_pre) return true;
    }
    return false;
}

Manifest ReadManifest(const std::filesystem::path& path) {
    std::ifstream stream(path);
    auto doc = Json::parse(stream);
    if (doc.at("schemaVersion") != 1 || (doc.at("apiVersion") != 1 && doc.at("apiVersion") != 2))
        throw std::runtime_error("unsupported manifest schema or API version");
    Manifest mod;
    mod.APIVersion = doc.at("apiVersion").get<unsigned>();
    mod.DefaultEnabled = doc.value("defaultEnabled", false);
    mod.RequiresRestart = doc.value("requiresRestart", false);
    mod.Activation = doc.value("activation", std::string("always"));
    if (mod.Activation != "always" && mod.Activation != "gameplay" && mod.Activation != "frontend")
        throw std::runtime_error("unknown activation condition");
    if (doc.contains("uuid")) {
        mod.UUID = UUID(Text(doc, "uuid"));
        mod.ID = NamedID(Text(doc, "id"));
        if (HasUUIDShape(mod.ID)) throw std::runtime_error("named ID resembles a UUID");
    } else mod.UUID = UUID(Text(doc, "id"));
    mod.Name = Text(doc, "name");
    mod.Author = Text(doc, "author");
    mod.Description = Text(doc, "description");
    mod.VersionText = Text(doc, "version");
    mod.Version = semver::version::parse(mod.VersionText);
    if (doc.contains("dependencies")) {
        const auto& deps = doc.at("dependencies");
        if (!deps.is_array()) throw std::runtime_error("dependencies must be an array");
        std::set<std::string> seen;
        for (auto& dep : deps) {
            if (dep.contains("uuid") && dep.contains("id")) throw std::runtime_error("use one dependency identifier");
            auto id = Text(dep, dep.contains("uuid") ? "uuid" : "id");
            id = dep.contains("uuid") || HasUUIDShape(id) ? UUID(id) : NamedID(id);
            if (id == mod.UUID || id == mod.ID || !seen.insert(id).second) throw std::runtime_error("self or duplicate dependency");
            auto expression = Text(dep, "version");
            mod.Dependencies.push_back({id, expression, ParseRange(expression), dep.value("optional", false)});
        }
    }
    return mod;
}
}
