#pragma once
#include <cstdio>
#include <filesystem>
#include <memory>
#include <miniz.h>

namespace mods {
class ZIPReader {
public:
    explicit ZIPReader(const std::filesystem::path& file);
    ~ZIPReader();
    ZIPReader(const ZIPReader&) = delete;
    ZIPReader& operator=(const ZIPReader&) = delete;
    unsigned count() const;
    std::filesystem::path path(unsigned index);
    bool directory(unsigned index);
    void extract(unsigned index, const std::filesystem::path& target, uint64_t& remaining);
private:
    std::unique_ptr<FILE, decltype(&std::fclose)> m_File{nullptr, std::fclose};
    mz_zip_archive m_ZIP{};
};
}
