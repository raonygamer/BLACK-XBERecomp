#include <blackout/MenuSurface.hpp>
// Button legends on keyboard and mouse: a menu prompt's icon goes and its text leads with the key, "(ENTER) confirm".
// Texts naming the pad's buttons name the keys, a hint in play the key bound to its button. A change of device sets
// the texts on screen again. Texts naming the console name the PC, whatever the device.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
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

namespace game
{
    uint32_t saveName(uint32_t id); // profile_messages.cpp
}

namespace
{

    constexpr uint32_t s_ResetTexts = 0xECA90; // every text on screen is made again from its string
    // string ids
    constexpr uint32_t s_Confirm = 0xE0CA7C5F;
    constexpr uint32_t s_Back = 0x64199B75;
    constexpr uint32_t s_Backspace = 0x32D594BD;
    constexpr uint32_t s_PressStart[] = { 0x2FCCE936, 0x905E4EE0, 0x661A3A37 };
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

    void replace(std::string& text, std::string_view from, std::string_view to)
    {
        for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
            text.replace(at, from.size(), to);
    }

    // the console in each language's wording, a phrase before its words: each is only in its own language
    constexpr std::string_view s_ConsoleWords[][2] = {
        { "XBOX CONSOLE", "PC" },
        { "XBOX HARD DISK", "HARD DISK" },
        { "la console Xbox", "le PC" },
        { "disque dur Xbox", "disque dur" },
        { "La Xbox", "Le PC" },
        { "DIE XBOX-KONSOLE", "DEN PC" },
        { "DIE XBOX-FESTPLATTE", "DIE FESTPLATTE" },
        { "DIE XBOX HAT", "DER PC HAT" },
        { "disco rigido di Xbox", "disco rigido" },
        { "spegnere Xbox", "spegnere il PC" },
        { "Xbox non", "Il PC non" },
        { "LA CONSOLA XBOX", "EL PC" },
        { "DISCO DE MEMORIA DE XBOX", "DISCO DE MEMORIA" },
        { "XBOX NO TIENE", "EL PC NO TIENE" },
        { "XBOX", "PC" },
        { "Xbox", "PC" },
    };

    // a string as this PC words it, on the keyboard with its keys; empty when it stays
    std::string wording(uint32_t id, const std::string& pad, bool keyboard)
    {
        std::string text = pad;
        for (const auto& [from, to] : s_ConsoleWords) replace(text, from, to);
        if ((keyboard || mods::service("input.prompts.1")) && std::find(std::begin(s_PressStart), std::end(s_PressStart), id) != std::end(s_PressStart))
        {
            const char* start = keyboard ? "ENTER" : controller::physicalButton(12).Label;
            replace(text, "start", start);
            replace(text, "START", start);
        }
        else if (keyboard)
        {
            // the font's A and B button glyphs
            replace(text, "\xC2\xB2", "ENTER");
            replace(text, "\xC2\xB9", "ESC");
        }
        return text == pad ? std::string() : text;
    }

    std::mutex s_Lock;
    // string id, and in bit 0 the keyboard, to its wording in guest memory, 0 for none
    std::unordered_map<uint64_t, uint32_t> s_Wordings;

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
                const auto* art = keyboard ? prompts::key("LURD") : prompts::find("xbox-dpad-ud");
                if (game::placeMenuIcon(ctx, text, art, true))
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
            const prompts::Icon* art = keyboard
                                           ? prompts::key(button == 1 ? (customButton == 1 ? "BACKSPACE" : "ESCAPE") : button == 8 ? "LURD"
                                                                                                                                   : "ENTER")
                                           : prompts::find(button == 8 ? "xbox-dpad-ud" : controller::physicalButton(button).Icon);
            auto flags = R32(icon + flash::s_ClipFlags);
            if (game::placeMenuIcon(ctx, keyboard ? text : icon, art, keyboard))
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
    if (uint32_t name = game::saveName(id))
    {
        ctx.eax = name;
        return;
    }
    if (!ctx.eax)
        return;
    bool keyboard = input::keyboardActive();
    std::lock_guard lock(s_Lock);
    auto [it, fresh] = s_Wordings.try_emplace((uint64_t(id) << 16) | (keyboard ? 0u : unsigned(prompts::find(controller::deviceIcon()) - prompts::Icons + 1)) | (mods::service("input.prompts.1") ? 0x8000u : 0u), 0);
    const uint32_t* button = std::find(std::begin(s_Buttons), std::end(s_Buttons), id);
    if ((keyboard || mods::service("input.prompts.1")) && button != std::end(s_Buttons))
    {
        // follows the bindings: worded at every ask
        int action = int(button - s_Buttons);
        std::string key = keyboard ? input::buttonKey(action) : controller::button(action).Label;
        auto art = keyboard ? prompts::key(key) : prompts::find(controller::button(action).Icon);
        if (mods::service("input.prompts.1") && art && !key.empty())
            key = prompts::glyph(*art);
        if (key.empty() || (!it->second && !(it->second = mem::AllocSystem(s_HintSize))))
            return;
        std::string press = app::ui("PRESS");
        std::snprintf(static_cast<char*>(HostPtr(it->second)), s_HintSize, "%s %s :", press.c_str(), key.c_str());
    }
    else if (fresh)
    {
        std::string text = wording(id, ReadCString(ctx.eax, 1024), keyboard);
        if (!text.empty() && (it->second = mem::AllocSystem(uint32_t(text.size() + 1))))
            std::memcpy(HostPtr(it->second), text.c_str(), text.size() + 1);
    }
    if (it->second)
        ctx.eax = it->second;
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
            key = prompts::glyph(*art);
        std::snprintf(static_cast<char*>(HostPtr(s_Keys + i * s_KeySize)), s_KeySize, "%s", key.c_str());
        W32(s_PickupGlyphs + i * 4, key.empty() ? s_Glyphs[i] : s_Keys + i * s_KeySize);
    }
}
