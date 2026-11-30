#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include <semver/semver.hpp>

namespace mods {
struct Constraint {
    std::string Operator;
    semver::version Bound;
    bool matches(const semver::version& version) const;
};
using Range = std::vector<std::vector<Constraint>>;
struct Dependency {
    std::string Reference, Expression;
    Range Versions;
    bool Optional;
};
struct Manifest {
    std::string ID;
    std::string UUID, Name, Author, Description, VersionText;
    semver::version Version;
    std::vector<Dependency> Dependencies;
    bool DefaultEnabled = false;
    bool RequiresRestart = false;
    unsigned APIVersion = 1;
    std::string Activation = "always";
};
Manifest ReadManifest(const std::filesystem::path& path);
bool Matches(const Range& range, const semver::version& version);
}
