#include "TextBindings.hpp"
#include "game/Flash.hpp"
#include <atomic>
#include <cstdio>
#include <forward_list>

namespace game
{
    namespace
    {
        struct StringTable
        {
            static constexpr std::uint32_t HashTable = 0x2AC908;
            static constexpr std::size_t Capacity = 256;

            static std::uint32_t hash(const char* name)
            {
                std::uint32_t hash = ~0u;
                for (; *name; ++name)
                    hash = std::uint32_t(std::int32_t(hash) >> 8) ^ kernel::R32(HashTable + ((hash ^ std::uint8_t(*name)) & 255) * 4);
                return hash;
            }
        };

        struct Entry
        {
            std::string Name;
            std::uint32_t ID, Buffer;
            const Entry* Next;
        };

        // Only the menu thread adds bindings. Guest string lookups can run on other
        // threads and may retain the returned pointer after its source scene closes.
        std::forward_list<Entry> s_Entries;
        std::atomic<const Entry*> s_First{};
    }

    blackout::FlashText TextBindings::bind(X86Context& cpu, std::uint32_t clip, const char* originalVariable, const char* variable)
    {
        if (!variable || variable[0] != '$' || !variable[1])
            return {};
        const auto field = flash::findField(clip, originalVariable);
        if (!field)
            return {};
        const auto id = StringTable::hash(variable + 1);
        const Entry* entry = s_First.load(std::memory_order_relaxed);
        while (entry && entry->ID != id) entry = entry->Next;
        if (entry && entry->Name != variable)
            return {};
        if (!entry)
        {
            auto buffer = mem::AllocSystem(StringTable::Capacity);
            if (!buffer)
                return {};
            kernel::G<char>(buffer) = 0;
            entry = &s_Entries.emplace_front(variable, id, buffer, s_First.load(std::memory_order_relaxed));
            s_First.store(entry, std::memory_order_release);
        }
        if (!flash::set(cpu, field, "variable", flash::string(cpu, variable)))
            return {};
        return { entry->Buffer, kernel::R32(field + flash::s_ClipData) };
    }

    void TextBindings::write(blackout::FlashText field, const char* text)
    {
        if (!field || !text)
            return;
        auto* shown = static_cast<char*>(kernel::HostPtr(field.Buffer));
        if (!std::strncmp(text, shown, StringTable::Capacity - 1))
            return;
        std::snprintf(shown, StringTable::Capacity, "%s", text);
        auto& flags = kernel::G<std::uint32_t>(field.FieldData + flash::s_FieldFlags);
        flags = (flags & ~1u) | 0x204;
    }

    std::uint32_t TextBindings::lookup(std::uint32_t id)
    {
        for (auto* entry = s_First.load(std::memory_order_acquire); entry; entry = entry->Next)
            if (entry->ID == id)
                return entry->Buffer;
        return 0;
    }
}

X86_EXTERN_FUNC(__imp__sub_001F3A80);

X86_FUNC(sub_001F3A80)
{
    const auto id = kernel::R32(ctx.esp + sizeof(std::uint32_t));
    __imp__sub_001F3A80(ctx, base);
    if (const auto text = game::TextBindings::lookup(id))
        ctx.eax = text;
}
