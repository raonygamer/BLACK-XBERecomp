#include "FontMetrics.hpp"
#include "game/Flash.hpp"
#include "game/Layout.hpp"
#include <blackout/Padding.hpp>
#include <string_view>

namespace game
{
    namespace
    {
        // US retail font and glyph records used by the native text extent routine at 0xC3AF0.
        struct Glyph
        {
            blackout::Padding<8> BeforeWidth;
            float Width;
            blackout::Padding<4> BeforeLeft;
            float Left;
            blackout::Padding<4> BeforeAdvance;
            float Advance;
            std::uint16_t Code;
            blackout::Padding<2> BeforeSpaced;
            std::uint32_t Spaced;
            blackout::Padding<4> Tail;
        };
        struct Font
        {
            static constexpr std::uint32_t Find = 0x13CD0, MenuName = 0x28E63C;
            blackout::Padding<8> BeforeScale;
            float Scale;
            blackout::Padding<4> BeforeSpacing;
            float Spacing;
            blackout::Padding<8> BeforeLast;
            std::uint32_t Last, Buckets[128];

            const Glyph* glyph(std::uint16_t code) const
            {
                if (!Last)
                    return nullptr;
                auto last = static_cast<const Glyph*>(kernel::HostPtr(Last));
                const auto address = Buckets[code & 127];
                if (!address)
                    return last;
                auto current = static_cast<const Glyph*>(kernel::HostPtr(address));
                for (unsigned i = 0; current != last && i < 256; ++i, ++current)
                    if (current->Code == code)
                        return current;
                return last;
            }
        };
        static_assert(sizeof(Glyph) == layout::s_GlyphSize && offsetof(Glyph, Code) == layout::s_GlyphCode);
        static_assert(offsetof(Font, Last) == layout::s_FontLastGlyph && offsetof(Font, Buckets) == layout::s_FontGlyphs);

        std::uint16_t next(std::string_view& text)
        {
            unsigned first = static_cast<unsigned char>(text.front());
            text.remove_prefix(1);
            if (first < 128)
                return first;
            int count = first >= 0xF0 ? 3 : first >= 0xE0 ? 2
                                        : first >= 0xC0   ? 1
                                                          : 0;
            unsigned code = first & (0x7F >> (count + 1));
            if (!count || text.size() < std::size_t(count))
                return 0xFFFD;
            for (int i = 0; i < count; ++i)
            {
                unsigned next = static_cast<unsigned char>(text.front());
                if ((next & 0xC0) != 0x80)
                    return 0xFFFD;
                text.remove_prefix(1);
                code = (code << 6) | (next & 63);
            }
            return code <= 0xFFFF ? code : 0xFFFD;
        }
    }
    std::uint32_t FontMetrics::current(X86Context& cpu)
    {
        return kernel::CallGuest(cpu, Font::Find, { kernel::R32(layout::s_Game), Font::MenuName });
    }
    float FontMetrics::measure(std::uint32_t address, const char* text)
    {
        if (!address || !text || !*text)
            return 0;
        const auto& font = *static_cast<const Font*>(kernel::HostPtr(address));
        std::string_view remaining(text);
        auto glyph = font.glyph(next(remaining));
        if (!glyph)
            return 0;
        float x = -glyph->Left;
        while (!remaining.empty())
        {
            x += glyph->Advance;
            glyph = font.glyph(next(remaining));
        }
        return font.Scale * (x + glyph->Left + glyph->Width * (glyph->Spaced ? font.Spacing : 1.f));
    }
    const blackout::MenuFont& FontMetrics::service()
    {
        static constexpr blackout::MenuFont s_API{ current, measure, []
        {
            return kernel::G<float>(layout::s_StageX);
        } };
        return s_API;
    }
}
