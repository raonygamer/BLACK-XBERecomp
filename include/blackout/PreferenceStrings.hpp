#pragma once
#include <cstddef>
#include <span>
namespace blackout
{
    // A failed read leaves the caller's buffer untouched. Size includes the terminating null.
    struct PreferenceStrings
    {
        bool (*Read)(const char* key, char* value, std::size_t size);
        void (*Write)(const char* key, const char* value);
        bool read(const char* key, std::span<char> value) const
        {
            return Read(key, value.data(), value.size());
        }
        void write(const char* key, const char* value) const
        {
            Write(key, value);
        }
    };
    inline constexpr char PreferenceStringsService[] = "settings.preferences.strings.1";
}
