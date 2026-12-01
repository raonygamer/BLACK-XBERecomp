#include "game/ModuleScene.hpp"
#include "game/flash.h"
#include "game/layout.h"
#include "game/menu_icons.h"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/MenuDraw.hpp>
namespace
{
    struct DrawScope
    {
        std::shared_ptr<const blackout::MenuDrawProvider> Provider;
        ~DrawScope()
        {
            if (Provider)
                Provider->end();
        }
    };

    struct DisplayClock
    {
        static constexpr uint32_t LastTick = 0x2EC9C8, Interval = 0x24, Remainder = 0x30;
    };
}
X86_EXTERN_FUNC(__imp__sub_0010B400);
X86_FUNC(sub_0010B400)
{
    using namespace kernel;
    // Only the frontend's outer display-list draw. Other callers can draw nested clips.
    if (R32(ctx.esp) != 0x121EC6)
        return __imp__sub_0010B400(ctx, base);
    const auto page = flash::Level(flash::kMenuLevel);
    game::FinalizeMenuLayout(ctx, page);
    const DrawScope scope{ mods::Service<blackout::MenuDrawProvider>(blackout::MenuDrawService) };
    if (scope.Provider)
    {
        const auto movies = R32(ctx.ecx), head = movies ? R32(movies) : 0;
        const auto first = head ? R32(head + flash::kClipNext) : 0;
        const auto data = flash::Type(first) == flash::kMovie ? R32(first + flash::kClipData) : 0;
        const auto character = data && data != flash::kNoData ? R32(data + flash::kDataCharacter) : 0;
        const auto ui = R32(layout::kUi);
        const bool menu = ui && G<char>(ui + layout::kPageName);
        // Loading_screen is a separate movie and can draw while there is no active menu page.
        const auto loading = !menu ? flash::Level(flash::kLoadingLevel) : 0;
        const auto root = loading ? loading : (page ? page : (menu ? first : 0));
        scope.Provider->begin({ root, menu ? first : 0, R32(DisplayClock::LastTick), character ? R32(character + DisplayClock::Interval) : 0, data && data != flash::kNoData ? R32(data + DisplayClock::Remainder) : 0, game::IsMenuIconAnchor });
    }
    X86Context lookup = ctx;
    game::ResolveMenuIcons(lookup, page);
    game::SampleMenuOverlay(page);
    __imp__sub_0010B400(ctx, base);
}
