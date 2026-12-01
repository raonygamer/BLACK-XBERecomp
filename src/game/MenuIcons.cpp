#include "game/MenuIcons.hpp"
#include "game/Flash.hpp"
#include "game/Layout.hpp"
#include <algorithm>
#include <cmath>

using namespace kernel;
using namespace layout;
namespace game
{
    namespace
    {
        struct IconAnchor
        {
            uint32_t Clip, Data, Parent;
            const prompts::Icon* Art;
            bool Binding;
        };
        std::vector<IconAnchor> s_Anchors;
        // Recording and presentation each own their frame on their respective threads.
        thread_local std::vector<MenuIcon> s_Visible;
        float s_Opacity = 1.f;

        bool resolveIcon(X86Context& ctx, const IconAnchor& anchor, MenuIcon& result)
        {
            const auto clip = anchor.Clip;
            const bool binding = anchor.Binding;
            float box[4];
            uint32_t ui = R32(s_UI), display = R32(s_Display);
            if (!ui || !display || !clipBox(ctx, clip, box, !binding))
                return false;
            float h = box[3] - box[1];
            float size = binding ? std::clamp(h, 12.f, 20.f) : std::min(box[2] - box[0], h);
            if (!(size > 0 && size < 150))
                return false;
            float x = binding ? box[0] - size - 2 : (box[0] + box[2] - size) * 0.5f;
            float y = (box[1] + box[3] - size) * 0.5f;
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
        static constexpr blackout::MenuGlyphs s_Glyphs{ [](X86Context& cpu, std::uint32_t clip, const char* icon)
        {
            if (!icon)
                return false;
            std::string_view name(icon);
            return placeMenuIcon(cpu, clip, name.starts_with("K:") ? prompts::key(std::string(name.substr(2))) : prompts::find(icon), true);
        } };
        return s_Glyphs;
    }
    void beginMenuIcons()
    {
        s_Anchors.clear();
    }
    bool placeMenuIcon(X86Context&, uint32_t clip, const prompts::Icon* art, bool binding)
    {
        if (!clip || !art)
            return false;
        s_Anchors.push_back({ clip, R32(clip + flash::s_ClipData), R32(clip + flash::s_ClipParent), art, binding });
        return true;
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
