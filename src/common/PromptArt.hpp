#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace prompts
{
    struct Icon
    {
        std::string_view Name;
        uint32_t Offsets[3];
    };
    inline constexpr Icon Icons[] = {
#include "common/prompt_icons.inc"
    };
    void readAlpha(const Icon& icon, int level, uint8_t* output, int stride);
    void prepareUIAtlas();
    inline const Icon* find(std::string_view name)
    {
        auto p = std::lower_bound(std::begin(Icons), std::end(Icons), name, [](const Icon& icon, std::string_view key)
        {
            return icon.Name < key;
        });
        return p != std::end(Icons) && p->Name == name ? p : nullptr;
    }
    constexpr uint16_t s_FirstCode = 0xe000;
    inline std::string glyph(const Icon& icon)
    {
        unsigned code = s_FirstCode + unsigned(&icon - Icons);
        return { char(0xe0 | code >> 12), char(0x80 | ((code >> 6) & 63)), char(0x80 | (code & 63)) };
    }
    inline const Icon* fromCode(uint16_t code)
    {
        return code >= s_FirstCode && code < s_FirstCode + std::size(Icons) ? &Icons[code - s_FirstCode] : nullptr;
    }
    inline const Icon* key(const std::string& key)
    {
        auto* icon = find("K:" + key);
        return icon ? icon : find("K:KEY");
    }
}
