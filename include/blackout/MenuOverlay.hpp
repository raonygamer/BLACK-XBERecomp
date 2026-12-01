#pragma once
#include <blackout/CaptionRenderer.hpp>
namespace blackout
{
    struct MenuOverlay
    {
        // Sample the live scene while the native display list has its interpolated transforms.
        void (*Sample)(const char* page, std::uint32_t root);
        bool (*Visible)(const char* page);
        void (*Draw)(const CaptionCanvas&, float fps, const char* page);
        void sample(const char* page, std::uint32_t root) const
        {
            Sample(page, root);
        }
        bool visible(const char* page) const
        {
            return Visible(page);
        }
        void draw(const CaptionCanvas& canvas, float fps, const char* page) const
        {
            Draw(canvas, fps, page);
        }
    };
    inline constexpr char MenuOverlayService[] = "menu.overlay.2";
}
