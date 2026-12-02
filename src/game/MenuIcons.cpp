#include "game/MenuIcons.hpp"
#include "game/Flash.hpp"
#include "game/Layout.hpp"
#include <algorithm>
#include <blackout/Padding.hpp>
#include <cmath>

using namespace kernel;
using namespace layout;

namespace game
{
    namespace
    {
        struct IconAnchor
        {
            uint32_t Clip, Data, Parent, Field;
            const prompts::Icon* Art;
        };

        std::vector<IconAnchor> s_Anchors;
        // Recording and presentation each own their frame on their respective threads.
        thread_local std::vector<MenuIcon> s_Visible;
        float s_Opacity = 1.f;

        struct LegendLine
        {
            float Left, Top, Width, Height;
        };

        struct LegendLayout
        {
            blackout::Padding<0x10> Header;
            uint32_t Line;
        };

        struct LegendField
        {
            blackout::Padding<0x20> Header;
            uint32_t Layout;
        };

        bool captionCenter(uint32_t field, float& x, float& y)
        {
            if (!field || flash::type(field) != flash::s_TextField)
                return false;
            const auto data = R32(field + flash::s_ClipData);
            if (!data)
                return false;
            const auto layout = R32(data + offsetof(LegendField, Layout));
            const auto address = layout ? R32(layout + offsetof(LegendLayout, Line)) : 0;
            if (!address)
                return false;
            const auto& line = *reinterpret_cast<const LegendLine*>(HostPtr(address));
            if (!(line.Height > 0 && line.Height < 256 && std::isfinite(line.Left) && std::isfinite(line.Top)))
                return false;
            x = line.Left;
            y = line.Top + line.Height * .5f;
            for (auto clip = field; clip; clip = R32(clip + flash::s_ClipParent))
            {
                const auto* m = reinterpret_cast<const float*>(HostPtr(clip + flash::s_ClipMatrix));
                const float oldX = x;
                x = m[0] * oldX + m[2] * y + m[4];
                y = m[1] * oldX + m[3] * y + m[5];
            }
            return std::isfinite(x) && std::isfinite(y);
        }

        bool resolveIcon(X86Context& ctx, const IconAnchor& anchor, MenuIcon& result)
        {
            const auto clip = anchor.Clip;
            float box[4];
            uint32_t ui = R32(s_UI), display = R32(s_Display);
            if (!ui || !display || !clipBox(ctx, clip, box))
                return false;
            float h = box[3] - box[1];
            float size = std::clamp(h, 12.f, 20.f);
            if (!(h > 0 && std::isfinite(h)))
                return false;
            float x = box[0] - size - 2;
            float y = (box[1] + box[3] - size) * 0.5f;
            float left{}, middle{};
            if (captionCenter(anchor.Field, left, middle))
            {
                x = left - size - 4.f;
                y = middle - size * .5f;
            }
            float sx = G<float>(ui + s_StageScaleX) / float(R32(display + s_DisplayWidth));
            float sy = G<float>(ui + s_StageScaleY) / float(R32(display + s_DisplayHeight));
            float inset = G<uint8_t>(display + s_DisplayWidescreen) ? G<float>(s_StageX) : 0;
            if (!(sx > 0 && sy > 0 && std::isfinite(sx) && std::isfinite(sy)))
                return false;
            float alpha = 1.f;
            for (uint32_t node = clip; node; node = R32(node + flash::s_ClipParent))
                alpha *= G<float>(node + flash::s_ClipColours);
            result = { anchor.Art, (x + inset) * sx, y * sy, size * sx, size * sy, std::clamp(std::min(s_Opacity, alpha), 0.f, 1.f) };
            return true;
        }

        void resolveTree(X86Context& ctx, uint32_t parent, std::vector<MenuIcon>& icons)
        {
            for (auto child = flash::firstChild(parent); child; child = R32(child + flash::s_ClipNext))
            {
                for (const auto& anchor : s_Anchors)
                {
                    if (anchor.Clip != child || anchor.Parent != parent || anchor.Data != R32(child + flash::s_ClipData))
                        continue;
                    MenuIcon icon{};
                    if (resolveIcon(ctx, anchor, icon))
                        icons.push_back(icon);
                }
                if (R32(child + flash::s_ClipFlags) & flash::s_ClipShown)
                    resolveTree(ctx, child, icons);
            }
        }
    }

    const blackout::MenuGlyphs& glyphs()
    {
        static constexpr blackout::MenuGlyphs s_Glyphs{ [](X86Context&, std::uint32_t clip, const char* icon)
        {
            if (!clip || !icon)
                return false;
            const std::string_view name(icon);
            const auto* art = name.starts_with("K:") ? prompts::key(std::string(name.substr(2))) : prompts::find(name);
            if (!art)
                return false;
            s_Anchors.push_back({ clip, R32(clip + flash::s_ClipData), R32(clip + flash::s_ClipParent), flash::findField(clip, nullptr), art });
            return true;
        } };
        return s_Glyphs;
    }

    void beginMenuIcons()
    {
        s_Anchors.clear();
    }

    void endMenuIcons(float opacity)
    {
        s_Opacity = opacity;
        if (opacity <= 0 || s_Anchors.empty())
            clearMenuIcons();
    }

    void resolveMenuIcons(X86Context& ctx, uint32_t root)
    {
        s_Visible.clear();
        if (root && s_Opacity > 0 && !s_Anchors.empty())
            resolveTree(ctx, root, s_Visible);
    }

    bool isMenuIconAnchor(uint32_t clip)
    {
        return std::ranges::find(s_Anchors, clip, &IconAnchor::Clip) != s_Anchors.end();
    }

    void clearMenuIcons()
    {
        s_Visible.clear();
    }

    void swapMenuIcons(std::vector<MenuIcon>& frame)
    {
        s_Visible.swap(frame);
    }

    const std::vector<MenuIcon>& menuIcons()
    {
        return s_Visible;
    }
}
