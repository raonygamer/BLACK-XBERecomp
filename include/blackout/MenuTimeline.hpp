#pragma once
#include <blackout/MenuFrame.hpp>
namespace blackout
{
    struct MenuTimeline
    {
        X86Context& CPU;
        std::uint32_t Frontend, FrameMilliseconds;
        const char* Page;
        bool RequestedPage;
        std::uint32_t (*Root)();
        std::uint32_t (*Member)(X86Context&, std::uint32_t, const char*);
        std::uint32_t (*Leaving)(std::uint32_t);
        int (*ReadInteger)(X86Context&, std::uint32_t, const char*);
        void (*Step)(X86Context&, std::uint32_t);
        std::uint32_t root() const
        {
            return Root();
        }
        std::uint32_t member(std::uint32_t clip, const char* key) const
        {
            return Member(CPU, clip, key);
        }
        std::uint32_t leaving() const
        {
            return Leaving(Frontend);
        }
        int readInteger(const char* key) const
        {
            return ReadInteger(CPU, Frontend, key);
        }
        void step() const
        {
            Step(CPU, FrameMilliseconds);
        }
    };
    struct MenuTimelineProvider
    {
        std::uint32_t (*Advance)(const MenuTimeline&, std::uint32_t elapsed);
        void (*Place)(const MenuFrame&);
        std::uint32_t advance(const MenuTimeline& timeline, std::uint32_t elapsed) const
        {
            return Advance(timeline, elapsed);
        }
        void place(const MenuFrame& frame) const
        {
            Place(frame);
        }
    };
    inline constexpr char MenuTimelineService[] = "menu.timeline.1";
}
