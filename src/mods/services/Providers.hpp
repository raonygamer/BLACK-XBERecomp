#pragma once
#include <cstddef>
#include <cstdint>

namespace mods
{
    inline constexpr char KeyboardResponseService[] = "input.keyboard.response.1";
    struct KeyboardResponse
    {
        void (*MouseMotion)(float&, float&, bool);
        float (*WalkMultiplier)();
        bool (*HoldAim)();
        void mouseMotion(float& x, float& y, bool aiming) const
        {
            MouseMotion(x, y, aiming);
        }
        float walkMultiplier() const
        {
            return WalkMultiplier();
        }
        bool holdAim() const
        {
            return HoldAim();
        }
    };
    inline constexpr char FrontendService[] = "frontend.presentation.1";
    struct FrontendPresentation
    {
        uint32_t (*Advance)(uint32_t tick);
        bool (*Animations)();
        bool animations() const
        {
            return Animations();
        }
        uint32_t advance(uint32_t tick) const
        {
            return Advance(tick);
        }
    };
    struct ColourFilter
    {
        const float* (*Matrix)();
        const float* matrix() const
        {
            return Matrix();
        }
    };
    // Read the provider's selection once per update. The value is opaque to the host
    // and is passed back verbatim when building the output matrix.
    inline constexpr char AudioRoutingService[] = "audio.routing.1";
    struct AudioRouting
    {
        using Selection = std::uint32_t;
        Selection (*Read)();
        void (*Configure)(Selection, std::uint32_t destinations, float* matrix, bool& surround, bool& mono);
        Selection read() const
        {
            return Read();
        }
        void configure(Selection selection, std::uint32_t destinations, float* matrix, bool& surround, bool& mono) const
        {
            Configure(selection, destinations, matrix, surround, mono);
        }
    };
    inline constexpr char MoviePresentationService[] = "movie.presentation.1";
    struct MoviePresentation
    {
        bool (*Skip)(const char* name, std::size_t length);
        float (*FrameScale)(float nativeWidth, float& verticalScale);
        bool skip(const char* name, std::size_t length) const
        {
            return Skip(name, length);
        }
        float frameScale(float nativeWidth, float& verticalScale) const
        {
            return FrameScale(nativeWidth, verticalScale);
        }
    };
    struct FocusAudio
    {
        bool (*ShouldMute)(void* window);
        bool shouldMute(void* window) const
        {
            return ShouldMute(window);
        }
    };
    struct PromptPolicy
    {
        int (*Legend)(const char* key);
        int legend(const char* key) const
        {
            return Legend(key);
        }
    };
}
