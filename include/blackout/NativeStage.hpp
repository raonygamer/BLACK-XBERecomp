#pragma once
#include <cstdint>

namespace blackout
{
    // Borrowed operations on live Flash clips during native display-list layout.
    struct NativeStage
    {
        void (*Place)(std::uint32_t clip, float x, float y, float scale);
        void (*CopyColour)(std::uint32_t clip, std::uint32_t source, bool copyAlpha);
        void (*Tint)(std::uint32_t clip, float red, float green, float blue);
        void place(std::uint32_t clip, float x, float y, float scale) const
        {
            Place(clip, x, y, scale);
        }
        void copyColour(std::uint32_t clip, std::uint32_t source, bool copyAlpha) const
        {
            CopyColour(clip, source, copyAlpha);
        }
        void tint(std::uint32_t clip, float red, float green, float blue) const
        {
            Tint(clip, red, green, blue);
        }
    };
}
