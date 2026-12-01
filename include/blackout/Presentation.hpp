#pragma once
#include <cstdint>
namespace blackout
{
    enum class WindowMode : std::uint32_t
    {
        Fullscreen,
        Borderless,
        Windowed
    };
    struct WindowPlacement
    {
        const char* Monitor;
        WindowMode Mode;
        std::uint32_t Width, Height;
    };
    struct Presentation
    {
        void (*PlaceWindow)(const WindowPlacement&);
        void (*ConfigureFrame)(std::uint32_t renderPercent, std::uint32_t fpsCap, bool vsync, bool hdr);
        bool (*SupportsHDR)();
        void placeWindow(const WindowPlacement& placement) const
        {
            PlaceWindow(placement);
        }
        void configureFrame(std::uint32_t renderPercent, std::uint32_t fpsCap, bool vsync, bool hdr) const
        {
            ConfigureFrame(renderPercent, fpsCap, vsync, hdr);
        }
        bool supportsHDR() const
        {
            return SupportsHDR();
        }
    };
    inline constexpr char PresentationService[] = "window.presentation.1";
}
