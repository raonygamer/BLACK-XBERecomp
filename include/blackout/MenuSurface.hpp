#pragma once
#include <blackout/NativeStage.hpp>
#include <cstdint>
namespace blackout
{
    inline constexpr char NativeStageService[] = "menu.native-stage.1";
    // Display-list adornments and pointer input follow the active movie surface.
    struct MenuSurface
    {
        float (*Opacity)();
        int (*Legend)(std::uint32_t);
        bool (*OwnsPointer)();
        float opacity() const
        {
            return Opacity();
        }
        int legend(std::uint32_t clip) const
        {
            return Legend(clip);
        }
        bool ownsPointer() const
        {
            return OwnsPointer();
        }
    };
    inline constexpr char MenuSurfaceService[] = "menu.surface.1";
}
