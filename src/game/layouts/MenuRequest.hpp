#pragma once
#include <algorithm>
#include <blackout/GPointer.hpp>
#include <blackout/Padding.hpp>
#include <string_view>
namespace retail
{
    // The US executable stages a page name here before its Flash player transitions.
    struct MenuRequest
    {
        static const blackout::GPointer<blackout::GPointer<MenuRequest>> Current;
        blackout::Padding<0x3820> Unknown;
        char TargetPage[32];
        blackout::Padding<0x3884 - 0x3840> BeforeRequest;
        std::uint32_t Requested;
        bool open(std::string_view page)
        {
            if (page.empty() || page.size() >= sizeof(TargetPage))
                return false;
            std::ranges::copy(page, TargetPage);
            TargetPage[page.size()] = '\0';
            Requested = 1;
            return true;
        }
    };
    inline constexpr blackout::GPointer<blackout::GPointer<MenuRequest>> MenuRequest::Current{ 0x2D199C };
    static_assert(offsetof(MenuRequest, TargetPage) == 0x3820 && offsetof(MenuRequest, Requested) == 0x3884);
}
