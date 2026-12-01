#include "PreferenceStore.hpp"
#include <cstring>
#include <vector>
namespace settings
{
    PreferenceStore& PreferenceStore::instance()
    {
        static PreferenceStore s_Store;
        return s_Store;
    }
    const blackout::Preferences& PreferenceStore::service()
    {
        static constexpr blackout::Preferences s_Service{
            [](blackout::Preference* values, std::size_t count)
        {
            instance().read(values, count);
        },
            [](const blackout::Preference* values, std::size_t count)
        {
            instance().write(values, count);
        }
        };
        return s_Service;
    }
    const blackout::PreferenceStrings& PreferenceStore::strings()
    {
        static constexpr blackout::PreferenceStrings s_Strings{
            [](const char* key, char* output, std::size_t size)
        {
            if (!key || !output)
                return false;
            auto& store = instance();
            std::lock_guard lock(store.m_Mutex);
            auto value = store.m_Values[key].as_string();
            if (!value || value->get().size() >= size || value->get().find('\0') != std::string::npos)
                return false;
            std::memcpy(output, value->get().c_str(), value->get().size() + 1);
            return true;
        },
            [](const char* key, const char* value)
        {
            if (!key || !value)
                return;
            auto& store = instance();
            std::lock_guard lock(store.m_Mutex);
            store.m_Values.insert_or_assign(key, value);
        }
        };
        return s_Strings;
    }
    const blackout::PreferenceStringTable& PreferenceStore::stringTable()
    {
        static constexpr blackout::PreferenceStringTable s_Operations{
            [](const char* name, void* context, blackout::PreferenceStringTable::Visitor visitor)
        {
            if (!name || !visitor)
                return;
            std::vector<std::pair<std::string, std::string>> entries;
            auto& store = instance();
            {
                std::lock_guard lock(store.m_Mutex);
                if (auto table = store.m_Values[name].as_table())
                    for (auto&& [key, node] : *table)
                        if (auto value = node.as_string())
                            entries.emplace_back(key.str(), value->get());
            }
            for (const auto& [key, value] : entries) visitor(context, key.c_str(), value.c_str());
        },
            [](const char* name, const char* key, const char* value)
        {
            if (!name || !key)
                return;
            auto& store = instance();
            std::lock_guard lock(store.m_Mutex);
            auto table = store.m_Values[name].as_table();
            if (!value)
            {
                if (table)
                    table->erase(key);
                return;
            }
            if (!table)
                table = store.m_Values.insert_or_assign(name, toml::table{}).first->second.as_table();
            table->insert_or_assign(key, value);
        }
        };
        return s_Operations;
    }
    const blackout::PreferenceTables& PreferenceStore::tables()
    {
        static constexpr blackout::PreferenceTables s_Tables{
            [](const char* const* path, std::size_t depth, blackout::Preference* values, std::size_t count)
        {
            instance().read(values, count, { path, depth });
        },
            [](const char* const* path, std::size_t depth, const blackout::Preference* values, std::size_t count)
        {
            instance().write(values, count, { path, depth });
        }
        };
        return s_Tables;
    }
    void PreferenceStore::load(const toml::table& source)
    {
        std::lock_guard lock(m_Mutex);
        m_Values = source;
    }
    void PreferenceStore::save(toml::table& target)
    {
        std::lock_guard lock(m_Mutex);
        // Keep preferences for absent modules. Existing host settings were already serialized.
        for (auto&& [key, value] : m_Values) target.insert(key, value);
    }
    void PreferenceStore::read(blackout::Preference* values, std::size_t count, blackout::PreferenceTables::Path path)
    {
        std::lock_guard lock(m_Mutex);
        const auto* table = &m_Values;
        for (auto key : path)
            if (!key || !(table = (*table)[key].as_table()))
                return;
        for (std::size_t i = 0; values && i < count; ++i)
        {
            auto& entry = values[i];
            if (!entry.Key)
                continue;
            auto node = (*table)[entry.Key];
            if (entry.Type == blackout::PreferenceType::Boolean)
                entry.Value = node.value_exact<bool>().value_or(entry.Value != 0);
            else if (entry.Type == blackout::PreferenceType::Floating)
                entry = blackout::Preference::floating(entry.Key, node.value<double>().value_or(entry.asFloat()));
            else
                entry.Value = node.value_exact<std::int64_t>().value_or(entry.Value);
        }
    }
    void PreferenceStore::write(const blackout::Preference* values, std::size_t count, blackout::PreferenceTables::Path path)
    {
        std::lock_guard lock(m_Mutex);
        auto* table = &m_Values;
        for (auto key : path)
        {
            if (!key)
                return;
            auto child = (*table)[key].as_table();
            if (!child)
                child = table->insert_or_assign(key, toml::table{}).first->second.as_table();
            table = child;
        }
        for (std::size_t i = 0; values && i < count; ++i)
        {
            const auto& entry = values[i];
            if (!entry.Key)
                continue;
            if (entry.Type == blackout::PreferenceType::Boolean)
                table->insert_or_assign(entry.Key, entry.Value != 0);
            else if (entry.Type == blackout::PreferenceType::Floating)
                table->insert_or_assign(entry.Key, entry.asFloat());
            else
                table->insert_or_assign(entry.Key, entry.Value);
        }
    }
}
