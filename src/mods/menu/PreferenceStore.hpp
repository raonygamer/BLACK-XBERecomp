#pragma once
#include <blackout/PreferenceStringTable.hpp>
#include <blackout/PreferenceStrings.hpp>
#include <blackout/PreferenceTables.hpp>
#include <mutex>
#include <toml++/toml.hpp>

namespace settings
{
    class PreferenceStore
    {
    public:
        static PreferenceStore& instance();
        static const blackout::Preferences& service();
        static const blackout::PreferenceStrings& strings();
        static const blackout::PreferenceTables& tables();
        static const blackout::PreferenceStringTable& stringTable();
        void load(const toml::table& source);
        void save(toml::table& target);

    private:
        std::mutex m_Mutex;
        toml::table m_Values;
        void read(blackout::Preference* values, std::size_t count, blackout::PreferenceTables::Path path = {});
        void write(const blackout::Preference* values, std::size_t count, blackout::PreferenceTables::Path path = {});
    };
}
