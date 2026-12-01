#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
namespace blackout
{
    enum class PreferenceType : std::uint32_t
    {
        Boolean,
        Integer,
        Floating
    };
    // Read uses the supplied value when the key is absent or its stored type differs.
    struct Preference
    {
        const char* Key;
        PreferenceType Type;
        std::int64_t Value;
        static constexpr Preference floating(const char* key, double value)
        {
            return { key, PreferenceType::Floating, std::bit_cast<std::int64_t>(value) };
        }
        constexpr double asFloat() const
        {
            return std::bit_cast<double>(Value);
        }
    };
    struct Preferences
    {
        void (*Read)(Preference*, std::size_t);
        void (*Write)(const Preference*, std::size_t);
        void read(std::span<Preference> values) const
        {
            Read(values.data(), values.size());
        }
        void write(const Preference& value) const
        {
            Write(&value, 1);
        }
        void write(std::span<const Preference> values) const
        {
            Write(values.data(), values.size());
        }
    };
    // Flush staged preference changes from a menu action on the game thread.
    struct PreferenceFile
    {
        void (*Save)();
        void save() const
        {
            Save();
        }
    };
    inline constexpr char PreferenceFileService[] = "settings.preferences.file.1";
    inline constexpr char PreferencesService[] = "settings.preferences.1";
}
