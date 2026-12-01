#include "game/ModuleScene.hpp"
#include "game/flash.h"
#include "game/layout.h"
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
            auto player = R32(flash::kPlayer);
            auto movies = player ? R32(player + flash::kPlayerMovies) : 0;
            auto head = movies ? R32(movies) : 0;
            auto first = head ? R32(head + flash::kClipNext) : 0;
            if (flash::Type(first) != flash::kMovie)
                return 0;
            auto data = R32(first + flash::kClipData);
            auto character = data && data != flash::kNoData ? R32(data + flash::kDataCharacter) : 0;
            return character ? R32(character + CharacterFrameMilliseconds) : 0;
        }
    };
}
// Native hook immediately before the movie player consumes ECX milliseconds.
void MenuAnimations(X86Context& cpu, uint8_t*)
{
    const auto provider = mods::Service<blackout::MenuTimelineProvider>(blackout::MenuTimelineService);
    if (!provider)
        return;
    const auto ui = cpu.ebp;
    const bool running = ui && R32(flash::kPlayerReady) == 1 && R32(flash::kPlayer) && R32(ui + kPageReady) == kPageRunning;
    X86Context scratch = cpu;
    const blackout::MenuTimeline timeline{ scratch, ui, running ? FlashClock::frameMilliseconds() : 0u, running ? static_cast<const char*>(HostPtr(ui + kPageName)) : nullptr,
                                           running && R32(ui + kPageAsked) != 0, []
    {
        return flash::Level(flash::kMenuLevel);
    }, flash::Member, [](uint32_t frontend)
    {
        return R32(frontend + kPageLeaving);
    }, [](X86Context& ctx, uint32_t frontend, const char* field)
    {
        ctx.eax = flash::kMenuLevel;
        ctx.ecx = flash::Text(field);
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
    uint32_t main = flash::Member(lookup, flash::Level(flash::kMenuLevel), "Main");
    if (!main)
        return;
    game::PlaceMenuFrame(lookup, main);
    game::LayoutMenuFrame(lookup, main);
}
