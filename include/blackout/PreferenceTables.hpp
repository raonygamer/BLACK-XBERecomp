#pragma once
#include <blackout/Preferences.hpp>

namespace blackout
{
    struct PreferenceTables
    {
        using Path = std::span<const char* const>;
        void (*Read)(const char* const*, std::size_t, Preference*, std::size_t);
        void (*Write)(const char* const*, std::size_t, const Preference*, std::size_t);
        void read(Path path, std::span<Preference> entries) const
        {
            Read(path.data(), path.size(), entries.data(), entries.size());
        }
        void write(Path path, std::span<const Preference> entries) const
        {
            Write(path.data(), path.size(), entries.data(), entries.size());
        }
    };
    inline constexpr char PreferenceTablesService[] = "settings.preferences.tables.1";
}
