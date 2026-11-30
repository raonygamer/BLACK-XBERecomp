#include "mods/import/ZIPReader.hpp"
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <vector>

namespace mods {
namespace fs = std::filesystem;
namespace {
FILE* Open(const fs::path& path, bool write) {
#ifdef _WIN32
    return _wfopen(path.c_str(), write ? L"wbx" : L"rb");
#else
    return std::fopen(path.c_str(), write ? "wbx" : "rb");
#endif
}
bool Reserved(std::string name) {
    name.resize(name.find('.') == name.npos ? name.size() : name.find('.'));
    while (!name.empty() && name.back() == ' ') name.pop_back();
    std::ranges::transform(name, name.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    if (name == "CON" || name == "AUX" || name == "PRN" || name == "NUL" || name == "CONIN$" || name == "CONOUT$") return true;
    if (!(name.starts_with("COM") || name.starts_with("LPT"))) return false;
    const auto suffix = name.substr(3);
    return (suffix.size()==1 && std::isdigit(static_cast<unsigned char>(suffix[0]))) ||
           suffix=="\xc2\xb9" || suffix=="\xc2\xb2" || suffix=="\xc2\xb3";
}
}
ZIPReader::ZIPReader(const fs::path& file) : m_File(Open(file, false), std::fclose) {
    if (!m_File || !mz_zip_reader_init_cfile(&m_ZIP, m_File.get(), 0, 0)) throw std::runtime_error("Cannot read ZIP archive");
}
ZIPReader::~ZIPReader() { mz_zip_reader_end(&m_ZIP); }
unsigned ZIPReader::count() const { return m_ZIP.m_total_files; }
bool ZIPReader::directory(unsigned i) { return mz_zip_reader_is_file_a_directory(&m_ZIP,i); }
fs::path ZIPReader::path(unsigned i) {
    auto size = mz_zip_reader_get_filename(&m_ZIP,i,nullptr,0);
    if (size < 2 || size > 32768) throw std::runtime_error("Invalid archive path");
    std::string name(size,'\0');
    mz_zip_reader_get_filename(&m_ZIP,i,name.data(),size);
    name.pop_back();
    std::replace(name.begin(),name.end(),'\\','/');
    if (directory(i) && name.ends_with('/')) name.pop_back();
    auto path = fs::u8path(name);
    if (path.empty() || path.has_root_path() || name.find_first_of(":*?\"<>|") != name.npos ||
        std::ranges::any_of(name, [](unsigned char c){return c<32;})) throw std::runtime_error("Invalid archive path");
    for (auto& component : path) {
        auto part = component.u8string();
        if (part.empty() || part.back()==u8'.' || part.back()==u8' ' ||
            Reserved(std::string(part.begin(),part.end()))) throw std::runtime_error("Invalid archive path");
    }
    return path;
}
void ZIPReader::extract(unsigned i, const fs::path& target, uint64_t& remaining) {
    mz_zip_archive_file_stat stat{};
    if (!mz_zip_reader_file_stat(&m_ZIP,i,&stat) || stat.m_uncomp_size>remaining ||
        !mz_zip_reader_is_file_supported(&m_ZIP,i)) throw std::runtime_error("Unsupported archive entry or package too large");
    remaining -= stat.m_uncomp_size;
    fs::create_directories(target.parent_path());
    std::unique_ptr<FILE, decltype(&std::fclose)> out(Open(target,true), std::fclose);
    if (!out || !mz_zip_reader_extract_to_cfile(&m_ZIP,i,out.get(),0) || std::fclose(out.release())!=0)
        throw std::runtime_error("Cannot extract package file");
}
}
