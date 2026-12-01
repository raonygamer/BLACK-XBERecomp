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
        std::string_view name;
        uint32_t offsets[3];
    };
    inline constexpr Icon icons[] = {
#include "common/prompt_icons.inc"
    };
    void ReadAlpha(const Icon& icon, int level, uint8_t* output, int stride);
    void PrepareUiAtlas();
    inline const Icon* Find(std::string_view name)
    {
        auto p = std::lower_bound(std::begin(icons), std::end(icons), name, [](const Icon& icon, std::string_view key)
        {
            return icon.name < key;
        });
        return p != std::end(icons) && p->name == name ? p : nullptr;
    }
    constexpr uint16_t first_code = 0xe000;
    inline std::string Glyph(const Icon& icon)
    {
        unsigned code = first_code + unsigned(&icon - icons);
        return { char(0xe0 | code >> 12), char(0x80 | ((code >> 6) & 63)), char(0x80 | (code & 63)) };
    }
    inline const Icon* FromCode(uint16_t code)
    {
        return code >= first_code && code < first_code + std::size(icons) ? &icons[code - first_code] : nullptr;
    }
    inline const Icon* Key(const std::string& key)
    {
        auto* icon = Find("K:" + key);
        return icon ? icon : Find("K:KEY");
    }
}
