#include <algorithm>
#include <blackout/MovieDecorations.hpp>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>

#include "common/Controller.hpp"
#include "common/MouseKeyboard.hpp"
#include "common/Translations.hpp"
#include "game/Flash.hpp"
#include "game/MenuIcons.hpp"
#include "game/flash/TextBindings.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include "xdk/hle.h"
#include <blackout/PresentationServices.hpp>

using namespace kernel;

namespace
{

    constexpr uint32_t s_ResetTexts = 0xECA90; // every text on screen is made again from its string
    // a hint's "PRESS (A) :" strings, in the order the keyboard numbers the pad: A B X Y black white, the triggers,
    // dpad up down left right, start, back, the thumbs
    constexpr uint32_t s_Buttons[] = { 0x53773143, 0xCA7E60F9, 0x371C9983, 0x401BA915, 0x1C8B6988, 0xD7C11E04,
                                       0xDDC13733, 0xBCBBFDF2, 0xBB8906E1, 0xCA47AFA2, 0x53DFD8F1, 0xD4A32971,
                                       0x0A88862F, 0xDC57E320, 0x8D194B52, 0xB900C989 };
    constexpr uint32_t s_HintSize = 32; // the game expands a hint's button into this many characters
    // "hold (X) to pick up" takes its button from four glyph strings, of Y A B X
    constexpr uint32_t s_PickupGlyphs = 0x2AB72C;
    constexpr int s_PickupButtons[] = { 3, 0, 1, 2 };
    constexpr uint32_t s_KeySize = 16;

    std::mutex s_Lock;
    std::unordered_map<uint64_t, uint32_t> s_Hints;

} // namespace

// thiscall(id): the string of that id, UTF-8
X86_EXTERN_FUNC(__imp__sub_001F3A80);

X86_FUNC(sub_001F3A80)
{
    uint32_t id = R32(ctx.esp + 4);
    __imp__sub_001F3A80(ctx, base);
    if (uint32_t text = game::TextBindings::lookup(id))
    {
        ctx.eax = text;
        return;
    }
    if (!ctx.eax)
        return;
    const auto* button = std::find(std::begin(s_Buttons), std::end(s_Buttons), id);
    if (button == std::end(s_Buttons) || !mods::service("input.prompts.1"))
        return;
    const bool keyboard = input::keyboardActive();
    const int action = int(button - s_Buttons);
    std::string key = keyboard ? input::buttonKey(action) : controller::button(action).Label;
    if (key.empty())
        return;
    const auto art = keyboard ? prompts::key(key) : prompts::find(controller::button(action).Icon);
    if (art)
        key = prompts::glyph(*art);
    const std::string press = app::ui("PRESS");
    std::lock_guard lock(s_Lock);
    auto& hint = s_Hints[(uint64_t(id) << 16) | (keyboard ? 0u : static_cast<unsigned>(controller::activeDevice().Family) + 1)];
    if (!hint && !(hint = mem::AllocSystem(s_HintSize)))
        return;
    std::snprintf(static_cast<char*>(HostPtr(hint)), s_HintSize, "%s %s :", press.c_str(), key.c_str());
    ctx.eax = hint;
}

// the front end's tick, before the Flash player runs
void MenuPrompts(X86Context& ctx, uint8_t*)
{
    static int s_Was = -1;
    bool keyboard = input::keyboardActive();
    int device = !mods::service("input.prompts.1") ? (keyboard ? -3 : -2) : keyboard ? 0
                                                                                     : static_cast<int>(controller::activeDevice().Family) + 1;
    if (device != s_Was)
    {
        if (s_Was != -1 && R32(flash::s_PlayerReady) == 1 && R32(flash::s_Player))
        {
            X86Context saved = ctx;
            CallGuest(ctx, s_ResetTexts, {});
            ctx = saved;
        }
        s_Was = device;
    }
    game::beginMenuIcons();
    if (auto decorations = mods::service<blackout::MovieDecorations>(blackout::MovieDecorationsService))
    {
        auto scratch = ctx;
        decorations->place(scratch, flash::level(flash::s_MenuLevel));
    }
    static uint32_t s_Glyphs[4];
    static uint32_t s_Keys;
    if (!s_Keys && (s_Keys = mem::AllocSystem(4 * s_KeySize)))
        for (uint32_t i = 0; i < 4; i++) s_Glyphs[i] = R32(s_PickupGlyphs + i * 4);
    for (uint32_t i = 0; s_Keys && i < 4; i++)
    {
        int action = s_PickupButtons[i];
        std::string key = keyboard ? input::buttonKey(action) : mods::service("input.prompts.1") ? controller::button(action).Label
                                                                                                 : "";
        auto art = keyboard ? prompts::key(key) : prompts::find(controller::button(action).Icon);
        if (mods::service("input.prompts.1") && art && !key.empty())
            key = " " + prompts::glyph(*art) + " ";
        std::snprintf(static_cast<char*>(HostPtr(s_Keys + i * s_KeySize)), s_KeySize, "%s", key.c_str());
        W32(s_PickupGlyphs + i * 4, key.empty() ? s_Glyphs[i] : s_Keys + i * s_KeySize);
    }
}
