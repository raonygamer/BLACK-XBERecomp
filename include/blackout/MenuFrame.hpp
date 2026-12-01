#pragma once
#include <cstddef>
#include <cstdint>

struct X86Context;
namespace blackout
{
    struct ClipBounds
    {
        float Left{}, Top{}, Right{}, Bottom{};
        bool valid() const
        {
            return Right > Left && Bottom > Top;
        }
    };
    // All handles and row arrays are borrowed for the current native display-list pass.
    struct MenuFrame
    {
        X86Context& CPU;
        std::uint32_t Root, Main;
        std::uint32_t (*Member)(X86Context&, std::uint32_t, const char*);
        bool (*SetMember)(X86Context&, std::uint32_t, const char*, std::uint32_t);
        std::uint32_t (*Duplicate)(X86Context&, std::uint32_t, const char*, const char*, const char*);
        ClipBounds (*ParentBounds)(X86Context&, std::uint32_t);
        bool (*StageBounds)(X86Context&, std::uint32_t, float*, bool);
        std::uint32_t member(std::uint32_t clip, const char* key) const
        {
            return Member(CPU, clip, key);
        }
        bool setMember(std::uint32_t clip, const char* key, std::uint32_t value) const
        {
            return SetMember(CPU, clip, key, value);
        }
        std::uint32_t duplicate(std::uint32_t holder, const char* path, const char* name, const char* depth) const
        {
            return Duplicate(CPU, holder, path, name, depth);
        }
        ClipBounds parentBounds(std::uint32_t clip) const
        {
            return ParentBounds(CPU, clip);
        }
        bool stageBounds(std::uint32_t clip, float* bounds, bool ignoreVisibility = false) const
        {
            return StageBounds(CPU, clip, bounds, ignoreVisibility);
        }
    };
    struct MenuRowLayout
    {
        std::uint32_t Holder{};
        const std::uint32_t* Rows{};
        std::size_t Count{};
        int FlashDepth{ -1 };
        float Width{ 1 };
        bool StageSpace{}, Ordered{};
    };
    struct MenuFrameProvider
    {
        void (*Layout)(const MenuFrame&, const MenuRowLayout&);
        void layout(const MenuFrame& frame, const MenuRowLayout& rows) const
        {
            Layout(frame, rows);
        }
    };
    inline constexpr char MenuFrameService[] = "menu.frame.1";
}
