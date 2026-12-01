#pragma once
#include <cstdint>
struct X86Context;

namespace blackout
{
    // Measurements use the current menu font at unit height. Inset is in authored stage units.
    struct MenuFont
    {
        std::uint32_t (*Current)(X86Context&);
        float (*Measure)(std::uint32_t, const char*);
        float (*HorizontalInset)();
        std::uint32_t current(X86Context& cpu) const
        {
            return Current(cpu);
        }
        float measure(std::uint32_t font, const char* text) const
        {
            return Measure(font, text);
        }
        float horizontalInset() const
        {
            return HorizontalInset();
        }
    };
    inline constexpr char MenuFontService[] = "menu.font.1";
}
