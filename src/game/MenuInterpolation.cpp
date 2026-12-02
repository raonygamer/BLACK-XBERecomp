#include "game/Flash.hpp"
#include "game/Layout.hpp"
#include "game/MenuIcons.hpp"
#include "game/ModuleScene.hpp"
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
    const auto page = flash::level(flash::s_MenuLevel);
    game::finalizeMenuLayout(ctx, page);
    const DrawScope scope{ mods::service<blackout::MenuDrawProvider>(blackout::MenuDrawService) };
    auto sprites = mods::service<blackout::MovieSprites>(blackout::MovieSpritesService);
    if (scope.Provider)
    {
        const auto movies = R32(ctx.ecx), head = movies ? R32(movies) : 0;
        const auto first = head ? R32(head + flash::s_ClipNext) : 0;
        const auto data = flash::type(first) == flash::s_Movie ? R32(first + flash::s_ClipData) : 0;
        const auto character = data && data != flash::s_NoData ? R32(data + flash::s_DataCharacter) : 0;
        const auto ui = R32(layout::s_UI);
        const bool menu = ui && G<char>(ui + layout::s_PageName);
        // Loading_screen is a separate movie and can draw while there is no active menu page.
        const auto loading = !menu ? flash::level(flash::s_LoadingLevel) : 0;
        const auto root = loading ? loading : (page ? page : (menu ? first : 0));
        scope.Provider->begin({ root, menu ? first : 0, R32(DisplayClock::LastTick), character ? R32(character + DisplayClock::Interval) : 0, data && data != flash::s_NoData ? R32(data + DisplayClock::Remainder) : 0, sprites ? sprites->IsAnchor : +[](std::uint32_t)
        {
            return false;
        } });
    }
    X86Context lookup = ctx;
    game::collectSprites(lookup, page, sprites.get());
    game::sampleMenuOverlay(page);
    __imp__sub_0010B400(ctx, base);
}
