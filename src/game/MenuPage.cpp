#include "app/app.h"
#include "common/Translations.hpp"
#include "game/Flash.hpp"
#include "game/Layout.hpp"
#include "game/MenuIcons.hpp"
#include "game/ModuleScene.hpp"
#include "game/flash/ClipBounds.hpp"
#include "game/flash/TextBindings.hpp"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/MenuLayoutPass.hpp>
#include <blackout/MenuNavigation.hpp>
#include <blackout/MenuPage.hpp>
#include <blackout/MenuSurface.hpp>
#include <blackout/MenuTimeline.hpp>
#include <blackout/MovieInputPass.hpp>
#include <windows.h>

namespace
{
    using namespace kernel;
    using namespace layout;
    using Page = blackout::MenuPage;

    std::shared_ptr<const Page> findPage(uint32_t ui)
    {
        if (!ui)
            return {};
        constexpr size_t nameSize = s_PageName - s_TargetPage;
        char key[sizeof("menu.page.2.") + nameSize] = "menu.page.2.";
        auto name = static_cast<const char*>(HostPtr(ui + s_PageName));
        const size_t length = strnlen(name, nameSize);
        if (!length || length == nameSize)
            return {};
        for (size_t i = 0; i < length; ++i)
            key[sizeof("menu.page.2.") - 1 + i] = name[i] >= 'A' && name[i] <= 'Z' ? name[i] + ('a' - 'A') : name[i];
        return mods::service<Page>(key);
    }

    bool setString(X86Context& cpu, uint32_t object, const char* field, const char* value)
    {
        return object && flash::set(cpu, object, field, flash::string(cpu, value));
    }

    uint32_t duplicateClip(X86Context& cpu, uint32_t holder, const char* path, const char* name, const char* depth)
    {
        cpu.eax = flash::text(path);
        CallGuest(cpu, flash::s_Call, { flash::text("duplicateMovieClip"), 0, 2, flash::text(name), flash::text(depth) });
        auto clip = flash::member(cpu, holder, name);
        return flash::type(clip) == flash::s_Sprite ? clip : 0;
    }

    void runActions(X86Context& cpu)
    {
        CallGuest(cpu, flash::s_RunActions, { R32(flash::s_Player) });
    }

    struct StringTable
    {
        static constexpr uint32_t Current = 0x2D45D8, Lookup = 0x1F3A80, SetBinding = 0x11A4A0;
    };

    void setLocalizedText(X86Context& cpu, uint32_t binding, uint32_t stringID)
    {
        cpu.ecx = R32(StringTable::Current);
        cpu.ebx = CallGuest(cpu, StringTable::Lookup, { stringID });
        cpu.eax = binding;
        CallGuest(cpu, StringTable::SetBinding, {});
    }

    blackout::MenuScript pageScript(X86Context& cpu, uint32_t ui, uint32_t root)
    {
        const bool asked = R32(ui + s_PageAsked) == 1;
        return { cpu, root, asked ? static_cast<const char*>(HostPtr(ui + s_TargetPage)) : nullptr,
                 bool(R32(ui + s_PageLeaving)), inputTaken(ui) && R32(ui + s_MenuInput) == blackout::menu::Confirm,
                 flash::member, duplicateClip, setString, flash::button, flash::link, [](uint32_t clip)
        {
            return flash::findField(clip, nullptr);
        }, runActions, setLocalizedText, []
        {
            PostMessageW(static_cast<HWND>(app::Window()), WM_CLOSE, 0, 0);
        }, game::TextBindings::bind, [](blackout::FlashText field, const char* text, bool translated)
        {
            if (translated)
                game::TextBindings::write(field, app::ui(text).c_str());
            else
                game::TextBindings::write(field, text);
        }, flash::focus, flash::set, flash::method, [](X86Context& cpu)
        {
            cpu.eax = flash::text("_level4.MyMenu");
            CallGuest(cpu, flash::s_Call, { flash::text("PlayChangeSound"), 0, 0 });
        }, inputTaken(ui) ? R32(ui + s_MenuInput) : 0u, [](X86Context& cpu)
        {
            cpu.eax = flash::text("_level4.MyMenu");
            CallGuest(cpu, flash::s_Call, { flash::text("PlayBackSound"), 0, 0 });
        } };
    }

    blackout::MenuFrame frame(X86Context& cpu, std::uint32_t main)
    {
        return { cpu, flash::level(flash::s_MenuLevel), main, flash::member, flash::set, duplicateClip, game::parentBounds, game::clipBox };
    }

}

void game::finalizeMenuLayout(X86Context& cpu, std::uint32_t root)
{
    auto pass = mods::service<blackout::MenuLayoutPass>(blackout::MenuLayoutPassService);
    if (root && pass && pass->pending())
    {
        X86Context scratch = cpu;
        if (auto main = flash::member(scratch, root, "Main"))
            pass->commit(frame(scratch, main));
    }
}

void game::placeMenuFrame(X86Context& cpu, std::uint32_t main)
{
    if (auto provider = mods::service<blackout::MenuTimelineProvider>(blackout::MenuTimelineService))
        provider->place(frame(cpu, main));
}

void game::layoutMenuFrame(X86Context& cpu, std::uint32_t main, const blackout::MenuRowLayout& rows)
{
    if (auto provider = mods::service<blackout::MenuFrameProvider>(blackout::MenuFrameService))
        provider->layout(frame(cpu, main), rows);
}

bool game::updateModuleScene(X86Context& cpu)
{
    auto provider = mods::service<blackout::NativeSceneProvider>(blackout::NativeSceneService);
    if (!provider || !provider->active())
        return false;
    auto ui = cpu.ebp;
    if (!ui || R32(ui + s_PageReady) != s_PageRunning || R32(flash::s_PlayerReady) != 1)
        return false;
    auto root = flash::level(flash::s_MenuLevel);
    if (!root)
        return false;
    X86Context scratch = cpu;
    const auto result = provider->tick(static_cast<const char*>(HostPtr(ui + s_PageName)), pageScript(scratch, ui, root));
    if (result == blackout::SceneResult::Consume)
        W32(ui + s_MenuInput, 0);
    return result != blackout::SceneResult::Pass;
}

// These names are imports of existing recompiled code DLLs.
void MenuCursor(X86Context& cpu, uint8_t*)
{
    if (auto input = mods::service<blackout::MovieInputPass>(blackout::MovieInputPassService))
    {
        auto scratch = cpu;
        input->tick({ frame(scratch, 0), flash::members, flash::find });
    }
}

void ExitMenu(X86Context& cpu, uint8_t*)
{
    using namespace kernel;
    using namespace layout;
    const auto ui = cpu.ebp;
    if (!ui || R32(ui + s_PageReady) != s_PageRunning || R32(flash::s_PlayerReady) != 1)
        return;
    auto page = findPage(ui);
    if (!page || !page->Tick)
        return;
    auto root = flash::level(flash::s_MenuLevel);
    if (!root)
        return;
    X86Context scratch = cpu;
    const auto script = pageScript(scratch, ui, root);
    if (page->Tick(script))
        W32(ui + s_MenuInput, 0);
}

void ExitMenuSounds(X86Context& cpu, uint8_t*)
{
    using namespace kernel;
    auto page = findPage(R32(layout::s_UI));
    if (page && page->Sound)
        W32(cpu.esp + 4, page->Sound(R32(cpu.esp + 4)));
}

// Compatibility entry point for the input hook emitted by the recompiler.
void OptionsMenu(X86Context& cpu, std::uint8_t*)
{
    auto saved = cpu;
    game::updateModuleScene(cpu);
    auto sprites = mods::service<blackout::MovieSprites>(blackout::MovieSpritesService);
    if (!sprites || !sprites->visible())
        game::clearSprites();
    cpu = saved;
}
