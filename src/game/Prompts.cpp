#include <algorithm>
#include <blackout/MenuSurface.hpp>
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
    constexpr uint32_t s_HintSize = 32;  // the game expands a hint's button into this many characters
    constexpr float s_IconWidth = 28.0f; // a prompt's text starts this far right of its icon's left edge
    // "hold (X) to pick up" takes its button from four glyph strings, of Y A B X
    constexpr uint32_t s_PickupGlyphs = 0x2AB72C;
    constexpr int s_PickupButtons[] = { 3, 0, 1, 2 };
    constexpr uint32_t s_KeySize = 16;

    std::mutex s_Lock;
    std::unordered_map<uint64_t, uint32_t> s_Hints;

    // a prompt is a clip of a "Button" icon and a "Text": on the keyboard the icon goes and the text takes its place
    int legend(uint32_t prompt, uint32_t text)
    {
        std::string id = flash::name(prompt);
        if (auto field = flash::findField(text, nullptr))
        {
            auto data = R32(field + flash::s_ClipData);
            id += flash::nameText(R32(data + flash::s_FieldString));
        }
        auto policy = mods::service<mods::PromptPolicy>("input.prompts.1");
        return policy ? policy->legend(id.c_str()) : -1;
    }

    void refreshPrompts(X86Context& ctx, uint32_t clip, bool keyboard, int depth, const blackout::MenuSurface* surface)
    {
        int left = 4096;
        for (uint32_t child = flash::firstChild(clip); child && left; child = R32(child + flash::s_ClipNext), left--)
        {
            uint32_t icon = 0;
            uint32_t text = 0;
            for (uint32_t part = flash::firstChild(child); part && left; part = R32(part + flash::s_ClipNext), left--)
            {
                if (!flash::isClip(part))
                    continue;
                if (_stricmp(flash::name(part), "Button") == 0)
                    icon = part;
                if (_stricmp(flash::name(part), "Text") == 0)
                    text = part;
            }
            // Retail navigation legends draw the arrows as a group of anonymous
            // sprites beside the text. Confirm and Back use a named Button instead.
            if (!icon && text && legend(child, text) == 8)
            {
                const auto* art = keyboard ? "K:UP+DOWN" : "xbox-dpad-ud";
                if (game::glyphs().place(ctx, text, art))
                    for (auto part = flash::firstChild(child); part; part = R32(part + flash::s_ClipNext))
                        if (flash::depth(part) < flash::depth(text) && !*flash::name(part))
                            W32(part + flash::s_ClipFlags, R32(part + flash::s_ClipFlags) & ~flash::s_ClipShown);
                continue;
            }
            if (!icon || !text)
            {
                if (depth < 8)
                    refreshPrompts(ctx, child, keyboard, depth + 1, surface);
                continue;
            }
            const int customButton = surface ? surface->legend(child) : -1;
            if (customButton < 0 && !mods::service("input.prompts.1"))
            {
                bool shown = R32(icon + flash::s_ClipFlags) & flash::s_ClipShown;
                if (shown == keyboard)
                {
                    W32(icon + flash::s_ClipFlags, R32(icon + flash::s_ClipFlags) ^ flash::s_ClipShown);
                    G<float>(text + flash::s_ClipX) += keyboard ? -s_IconWidth : s_IconWidth;
                    W32(text + flash::s_ClipFlags, R32(text + flash::s_ClipFlags) | flash::s_ClipPlaced);
                }
                continue;
            }
            int button = customButton >= 0 ? customButton : legend(child, text);
            if (button < 0)
                continue;
            const char* art = keyboard
                                  ? (button == 1 ? (customButton == 1 ? "K:BACKSPACE" : "K:ESCAPE") : button == 8 ? "K:UP+DOWN"
                                                                                                                  : "K:ENTER")
                                  : (button == 8 ? "xbox-dpad-ud" : controller::physicalButton(button).Icon);
            auto flags = R32(icon + flash::s_ClipFlags);
            if (game::glyphs().place(ctx, text, art))
                W32(icon + flash::s_ClipFlags, flags & ~flash::s_ClipShown);
        }
    }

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
    auto& hint = s_Hints[(uint64_t(id) << 16) | (keyboard ? 0u : unsigned(prompts::find(controller::deviceIcon()) - prompts::Icons + 1))];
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
                                                                                     : int(prompts::find(controller::deviceIcon()) - prompts::Icons + 1);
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
    X86Context saved = ctx;
    auto surface = mods::service<blackout::MenuSurface>(blackout::MenuSurfaceService);
    refreshPrompts(ctx, flash::level(flash::s_MenuLevel), keyboard, 0, surface.get());
    ctx = saved;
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
