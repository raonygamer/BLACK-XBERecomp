#include "GameDisc.hpp"
#include "kernel/disc.h"
#include "kernel/kernel.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>

namespace mods
{
    static std::optional<std::string> discPath(const char* relativePath)
    {
        if (!relativePath || !*relativePath)
            return {};
        std::string path(relativePath);
        std::ranges::replace(path, '/', '\\');
        if (path.front() == '\\' || path.find(':') != path.npos)
            return {};
        for (std::string_view rest(path); !rest.empty();)
        {
            const auto end = rest.find('\\');
            if (rest.substr(0, end) == "..")
                return {};
            if (end == rest.npos)
                break;
            rest.remove_prefix(end + 1);
        }
        return path;
    }

    bool GameDisc::contains(const char* relativePath)
    {
        auto name = discPath(relativePath);
        if (!name)
            return false;
        const auto& path = *name;
        if (auto disc = kernel::MountedDisc())
        {
            auto entry = disc->Find(path);
            return entry && !entry->dir;
        }
        const auto host = kernel::ResolvePath("\\Device\\CdRom0\\" + path, 0);
        std::error_code error;
        return !host.empty() && std::filesystem::is_regular_file(host, error);
    }

    const blackout::DiscReader& GameDisc::reader()
    {
        static constexpr blackout::DiscReader s_Reader{ [](const char* name, std::uint32_t limit, void* context, blackout::DiscReader::Visitor visitor)
        {
            auto path = discPath(name);
            if (!visitor || !path)
                return false;
            std::vector<std::uint8_t> bytes;
            if (auto disc = kernel::MountedDisc())
            {
                auto entry = disc->Find(*path);
                if (!entry || entry->dir || entry->size > limit)
                    return false;
                bytes.resize(entry->size);
                if (entry->size && disc->Read(*entry, 0, bytes.data(), entry->size) != entry->size)
                    return false;
            }
            else
            {
                std::ifstream file(kernel::ResolvePath("\\Device\\CdRom0\\" + *path, 0), std::ios::binary | std::ios::ate);
                const auto size = file.tellg();
                if (size < 0 || size > limit)
                    return false;
                bytes.resize(static_cast<std::size_t>(size));
                if (!file.seekg(0) || (size && !file.read(reinterpret_cast<char*>(bytes.data()), size)))
                    return false;
            }
            return visitor(context, bytes.data(), static_cast<std::uint32_t>(bytes.size()));
        } };
        return s_Reader;
    }

    const blackout::DiscDirectory& GameDisc::directory()
    {
        static constexpr blackout::DiscDirectory s_Directory{ [](const char* name, void* context, blackout::DiscDirectory::Visitor visitor)
        {
            const bool root = name && !*name;
            auto path = root ? std::optional<std::string>("") : discPath(name);
            if (!visitor || !path)
                return false;
            if (auto disc = kernel::MountedDisc())
            {
                const auto entry = disc->Find(*path);
                if (!entry || !entry->dir)
                    return false;
                for (const auto& child : entry->children) visitor(context, child.name.c_str(), child.dir);
                return true;
            }
            const auto host = kernel::ResolvePath("\\Device\\CdRom0\\" + *path, 0);
            std::error_code error;
            std::filesystem::directory_iterator entry(host, error), end;
            if (host.empty() || error)
                return false;
            for (; !error && entry != end; entry.increment(error))
            {
                const auto child = entry->path().filename().u8string();
                visitor(context, reinterpret_cast<const char*>(child.c_str()), entry->is_directory(error));
            }
            return true;
        } };
        return s_Directory;
    }

    const blackout::DiscFiles& GameDisc::service()
    {
        static constexpr blackout::DiscFiles s_Files{ contains };
        return s_Files;
    }
}
