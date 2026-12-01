#pragma once
namespace blackout
{
    struct PreferenceStringTable
    {
        using Visitor = void (*)(void*, const char* key, const char* value);
        void (*Visit)(const char* table, void* context, Visitor visitor);
        void (*Set)(const char* table, const char* key, const char* value);
        void visit(const char* table, void* context, Visitor visitor) const
        {
            Visit(table, context, visitor);
        }
        // Passing null removes this key and preserves the other entries in the table.
        void set(const char* table, const char* key, const char* value) const
        {
            Set(table, key, value);
        }
    };
    inline constexpr char PreferenceStringTableService[] = "settings.preferences.string_table.1";
}
