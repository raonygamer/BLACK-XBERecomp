#include "mods/import/PackageImporter.hpp"
#include "mods/import/ZIPReader.hpp"
#include "mods/manifest/Manifest.hpp"
#include <algorithm>
#include <cctype>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

namespace mods {
namespace fs = std::filesystem;
namespace {
std::string Extension(const fs::path& path) {
    auto ext = path.extension().string();
    std::ranges::transform(ext,ext.begin(),[](unsigned char c){return char(std::tolower(c));});
    return ext;
}
class ImportSession {
public:
    explicit ImportSession(const fs::path& root) : m_Root(root) {
        fs::create_directories(root);
        do { m_Stage = root / (".import-" + std::to_string(std::random_device{}())); }
        while (!fs::create_directory(m_Stage));
    }
    ~ImportSession() { std::error_code ec; fs::remove_all(m_Stage,ec); }
    unsigned run(const fs::path& file) {
        for (const auto& entry : fs::directory_iterator(m_Root)) {
            if (!fs::is_regular_file(entry.path()/"mod.json")) continue;
            try { remember(ReadManifest(entry.path()/"mod.json")); }
            catch (const std::exception&) { /* Unreadable installed manifests do not identify a package. */ }
        }
        if (Extension(file)==".bmod") stageMod(file);
        else if (Extension(file)==".bpack") {
            ZIPReader pack(file);
            for (unsigned i=0;i<pack.count();++i) {
                auto name=pack.path(i);
                if (pack.directory(i)) continue;
                if (Extension(name)!=".bmod") throw std::runtime_error("Pack contains a file other than a .bmod");
                auto nested=m_Stage/(std::to_string(i)+".bmod");
                pack.extract(i,nested,m_Remaining);
                stageMod(nested);
                fs::remove(nested);
            }
        } else throw std::runtime_error("Choose a .bmod or .bpack file");
        if (m_Mods.empty()) throw std::runtime_error("Package contains no mods");
        size_t installed=0;
        try {
            for (const auto& [source,target] : m_Mods) {
                if (fs::exists(target)) throw std::runtime_error("Mod is already installed");
                fs::rename(source,target);
                ++installed;
            }
        } catch (...) {
            while (installed) {
                const auto& [source,target]=m_Mods[--installed];
                fs::rename(target,source);
            }
            throw;
        }
        return static_cast<unsigned>(installed);
    }
private:
    void remember(const Manifest& m) {
        if (!m_UUIDs.insert(m.UUID).second || (!m.ID.empty() && !m_IDs.insert(m.ID).second))
            throw std::runtime_error("Duplicate or already installed mod");
    }
    void stageMod(const fs::path& file) {
        auto directory=m_Stage/("mod-"+std::to_string(m_Mods.size()));
        fs::create_directory(directory);
        ZIPReader zip(file);
        if (zip.count()>100000) throw std::runtime_error("Too many files in package");
        for (unsigned i=0;i<zip.count();++i) {
            auto target=directory/zip.path(i);
            if (zip.directory(i)) fs::create_directories(target);
            else zip.extract(i,target,m_Remaining);
        }
        if (!fs::is_regular_file(directory/"mod.json") || !fs::is_regular_file(directory/"mod.dll"))
            throw std::runtime_error("A .bmod needs mod.json and mod.dll at its root");
        auto manifest=ReadManifest(directory/"mod.json");
        remember(manifest);
        // UUIDs have already passed manifest validation and are stable directory names.
        m_Mods.emplace_back(directory,m_Root/manifest.UUID);
    }
    fs::path m_Root,m_Stage;
    std::set<std::string> m_IDs,m_UUIDs;
    std::vector<std::pair<fs::path,fs::path>> m_Mods;
    uint64_t m_Remaining=16ull<<30;
};
}
unsigned ImportPackage(const fs::path& archive,const fs::path& modsDirectory) {
    return ImportSession(modsDirectory).run(archive);
}
}
