#include "game/Flash.hpp"
#include "game/flash/TextBindings.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/MovieDecorations.hpp>

X86_EXTERN_FUNC(__imp__sub_001F3A80);

X86_FUNC(sub_001F3A80)
{
    const auto id = kernel::R32(ctx.esp + sizeof(std::uint32_t));
    __imp__sub_001F3A80(ctx, base);
    if (const auto text = game::TextBindings::lookup(id))
        ctx.eax = text;
}

void MenuPrompts(X86Context& ctx, uint8_t*)
{
    if (auto decorations = mods::service<blackout::MovieDecorations>(blackout::MovieDecorationsService))
    {
        auto scratch = ctx;
        decorations->place(scratch, flash::level(flash::s_MenuLevel));
    }
}
