#include <blackout/GPointer.hpp>
#include <blackout/GameImage.hpp>
#include <blackout/GuestProbe.hpp>
#include <blackout/ModAPI.hpp>
#include <blackout/ServiceRef.hpp>
#include <string_view>

namespace
{
    // US default.xbe: the reload animation starts its blur in the first block and carries on at the second
    constexpr std::uint32_t s_BeginBlur = 0x17B239;
    constexpr std::uint32_t s_AfterBlur = 0x17B3AA;
    constexpr char s_GuestSHA1[] = "c5bfed25449c8212d7a976f15246e87ead57713f";

    bool supported(const blackout::ModAPI& api)
    {
        blackout::ServiceRef<blackout::GameImage> image(api, blackout::GameImageService);
        return image && std::string_view(image->GuestSHA1) == s_GuestSHA1;
    }
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*)
{
    if (!blackout::compatible(api) || !blackout::bindGuestMemory(*api) || !supported(*api))
        return false;
    // returning false skips to the alternate address instead of running the block
    static constexpr blackout::GuestProbe s_SkipBlur{ [](X86Context&)
    {
        return false;
    } };
    return s_SkipBlur.install(*api, s_BeginBlur, s_AfterBlur) != 0;
}
