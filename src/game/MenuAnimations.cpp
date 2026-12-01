#include "game/Flash.hpp"
#include "game/Layout.hpp"
#include "game/ModuleScene.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/MenuTimeline.hpp>

using namespace kernel;
using namespace layout;
namespace
{
    struct FlashClock
    {
        static constexpr uint32_t Step = 0x112520, ReadInteger = 0x120840, CharacterFrameMilliseconds = 0x24;
        static uint32_t frameMilliseconds()
        {
            auto player = R32(flash::s_Player);
            auto movies = player ? R32(player + flash::s_PlayerMovies) : 0;
            auto head = movies ? R32(movies) : 0;
            auto first = head ? R32(head + flash::s_ClipNext) : 0;
            if (flash::type(first) != flash::s_Movie)
                return 0;
            auto data = R32(first + flash::s_ClipData);
            auto character = data && data != flash::s_NoData ? R32(data + flash::s_DataCharacter) : 0;
            return character ? R32(character + CharacterFrameMilliseconds) : 0;
        }
    };
}
// Native hook immediately before the movie player consumes ECX milliseconds.
void MenuAnimations(X86Context& cpu, uint8_t*)
{
    const auto provider = mods::service<blackout::MenuTimelineProvider>(blackout::MenuTimelineService);
    if (!provider)
        return;
    const auto ui = cpu.ebp;
    const bool running = ui && R32(flash::s_PlayerReady) == 1 && R32(flash::s_Player) && R32(ui + s_PageReady) == s_PageRunning;
    X86Context scratch = cpu;
    const blackout::MenuTimeline timeline{ scratch, ui, running ? FlashClock::frameMilliseconds() : 0u, running ? static_cast<const char*>(HostPtr(ui + s_PageName)) : nullptr,
                                           running && R32(ui + s_PageAsked) != 0, []
    {
        return flash::level(flash::s_MenuLevel);
    }, flash::member, [](uint32_t frontend)
    {
        return R32(frontend + s_PageLeaving);
    }, [](X86Context& ctx, uint32_t frontend, const char* field)
    {
        ctx.eax = flash::s_MenuLevel;
        ctx.ecx = flash::text(field);
        return static_cast<int>(CallGuest(ctx, FlashClock::ReadInteger, { frontend }));
    }, [](X86Context& ctx, uint32_t ms)
    {
        CallGuest(ctx, FlashClock::Step, { ms });
    } };
    cpu.ecx = provider->advance(timeline, cpu.ecx);
}

// Frame scripts have placed their clips. Apply the layout before this frame is drawn.
X86_EXTERN_FUNC(__imp__sub_00112520);
X86_FUNC(sub_00112520)
{
    __imp__sub_00112520(ctx, base);
    X86Context lookup = ctx;
    uint32_t main = flash::member(lookup, flash::level(flash::s_MenuLevel), "Main");
    if (!main)
        return;
    game::placeMenuFrame(lookup, main);
    game::layoutMenuFrame(lookup, main);
}
