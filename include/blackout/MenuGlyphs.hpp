#pragma once
#include <cstdint>
struct X86Context;
namespace blackout
{
    struct MenuGlyphs
    {
        bool (*Place)(X86Context&, std::uint32_t clip, const char* icon);
        bool place(X86Context& cpu, std::uint32_t clip, const char* icon) const
        {
            return Place(cpu, clip, icon);
        }
    };
    inline constexpr char MenuGlyphsService[] = "menu.glyphs.1";
}
