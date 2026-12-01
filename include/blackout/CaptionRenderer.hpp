#pragma once
#include <blackout/HUDLayer.hpp>
namespace blackout
{
    using CaptionCanvas = HUDCanvas;
    struct CaptionRenderer
    {
        bool (*Prepare)();
        void (*Draw)(const CaptionCanvas&);

        bool prepare() const
        {
            return Prepare();
        }
        void draw(const CaptionCanvas& canvas) const
        {
            Draw(canvas);
        }
    };
    inline constexpr char CaptionService[] = "hud.caption-layout.2";
}
