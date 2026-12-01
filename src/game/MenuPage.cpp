#include "app/app.h"
#include "common/translations.h"
#include "game/ModuleScene.hpp"
#include "game/flash.h"
#include "game/flash/ClipBounds.hpp"
#include "game/flash/TextBindings.hpp"
#include "game/layout.h"
#include "game/menu_icons.h"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/MenuLayoutPass.hpp>
#include <blackout/MenuPage.hpp>
#include <blackout/MenuSurface.hpp>
#include <blackout/MenuTimeline.hpp>
#include <windows.h>

namespace
{
    using namespace kernel;
    using namespace layout;
    using Page = blackout::MenuPage;

    std::shared_ptr<const Page> FindPage(uint32_t ui)
    {
        if (!ui)
            return {};
        constexpr size_t nameSize = kPageName - kTargetPage;
        char key[sizeof("menu.page.2.") + nameSize] = "menu.page.2.";
        auto name = static_cast<const char*>(HostPtr(ui + kPageName));
        const size_t length = strnlen(name, nameSize);
        if (!length || length == nameSize)
            return {};
        for (size_t i = 0; i < length; ++i)
            key[sizeof("menu.page.2.") - 1 + i] = name[i] >= 'A' && name[i] <= 'Z' ? name[i] + ('a' - 'A') : name[i];
        return mods::Service<Page>(key);
    }

    bool SetString(X86Context& cpu, uint32_t object, const char* field, const char* value)
    {
        return object && flash::Set(cpu, object, field, flash::String(cpu, value));
    }

    uint32_t DuplicateClip(X86Context& cpu, uint32_t holder, const char* path, const char* name, const char* depth)
    {
        cpu.eax = flash::Text(path);
        CallGuest(cpu, flash::kCall, { flash::Text("duplicateMovieClip"), 0, 2, flash::Text(name), flash::Text(depth) });
        auto clip = flash::Member(cpu, holder, name);
        return flash::Type(clip) == flash::kSprite ? clip : 0;
    }

    void RunActions(X86Context& cpu)
    {
        CallGuest(cpu, flash::kRunActions, { R32(flash::kPlayer) });
    }

    struct StringTable
    {
        static constexpr uint32_t Current = 0x2D45D8, Lookup = 0x1F3A80, SetBinding = 0x11A4A0;
    };

    void SetLocalizedText(X86Context& cpu, uint32_t binding, uint32_t stringID)
    {
        cpu.ecx = R32(StringTable::Current);
        cpu.ebx = CallGuest(cpu, StringTable::Lookup, { stringID });
        cpu.eax = binding;
        CallGuest(cpu, StringTable::SetBinding, {});
    }
    blackout::MenuScript Script(X86Context& cpu, uint32_t ui, uint32_t root)
    {
        const bool asked = R32(ui + kPageAsked) == 1;
        return { cpu, root, asked ? static_cast<const char*>(HostPtr(ui + kTargetPage)) : nullptr,
                 bool(R32(ui + kPageLeaving)), InputTaken(ui) && R32(ui + kMenuInput) == kInputConfirm,
                 flash::Member, DuplicateClip, SetString, flash::Button, flash::Link, [](uint32_t clip)
        {
            return flash::FindField(clip, nullptr);
        }, RunActions, SetLocalizedText, []
        {
            PostMessageW(static_cast<HWND>(app::Window()), WM_CLOSE, 0, 0);
        }, game::TextBindings::bind, [](blackout::FlashText field, const char* text, bool translated)
        {
            if (translated)
                game::TextBindings::write(field, app::Ui(text).c_str());
            else
                game::TextBindings::write(field, text);
        }, flash::Focus, flash::Set, flash::Method, [](X86Context& cpu)
        {
            cpu.eax = flash::Text("_level4.MyMenu");
            CallGuest(cpu, flash::kCall, { flash::Text("PlayChangeSound"), 0, 0 });
        }, InputTaken(ui) ? R32(ui + kMenuInput) : 0u, [](X86Context& cpu)
        {
            cpu.eax = flash::Text("_level4.MyMenu");
            CallGuest(cpu, flash::kCall, { flash::Text("PlayBackSound"), 0, 0 });
        } };
    }

    blackout::MenuFrame Frame(X86Context& cpu, std::uint32_t main)
    {
        return { cpu, flash::Level(flash::kMenuLevel), main, flash::Member, flash::Set, DuplicateClip, game::ParentBounds, game::ClipBox };
    }

}

void game::FinalizeMenuLayout(X86Context& cpu, std::uint32_t root)
{
    auto pass = mods::Service<blackout::MenuLayoutPass>(blackout::MenuLayoutPassService);
    if (root && pass && pass->pending())
    {
        X86Context scratch = cpu;
        if (auto main = flash::Member(scratch, root, "Main"))
            pass->commit(Frame(scratch, main));
    }
}

void game::PlaceMenuFrame(X86Context& cpu, std::uint32_t main)
{
    if (auto provider = mods::Service<blackout::MenuTimelineProvider>(blackout::MenuTimelineService))
        provider->place(Frame(cpu, main));
}
void game::LayoutMenuFrame(X86Context& cpu, std::uint32_t main, const blackout::MenuRowLayout& rows)
{
    if (auto provider = mods::Service<blackout::MenuFrameProvider>(blackout::MenuFrameService))
        provider->layout(Frame(cpu, main), rows);
}

bool game::UpdateModuleScene(X86Context& cpu)
{
    auto provider = mods::Service<blackout::NativeSceneProvider>(blackout::NativeSceneService);
    if (!provider || !provider->active())
        return false;
    auto ui = cpu.ebp;
    if (!ui || R32(ui + kPageReady) != kPageRunning || R32(flash::kPlayerReady) != 1)
        return false;
    auto root = flash::Level(flash::kMenuLevel);
    if (!root)
        return false;
    X86Context scratch = cpu;
    const auto result = provider->tick(static_cast<const char*>(HostPtr(ui + kPageName)), Script(scratch, ui, root));
    if (result == blackout::SceneResult::Consume)
        W32(ui + kMenuInput, 0);
    return result != blackout::SceneResult::Pass;
}

// These names are imports of existing recompiled code DLLs.
void ExitMenu(X86Context& cpu, uint8_t*)
{
    using namespace kernel;
    using namespace layout;
    const auto ui = cpu.ebp;
    if (!ui || R32(ui + kPageReady) != kPageRunning || R32(flash::kPlayerReady) != 1)
        return;
    auto page = FindPage(ui);
    if (!page || !page->Tick)
        return;
    auto root = flash::Level(flash::kMenuLevel);
    if (!root)
        return;
    X86Context scratch = cpu;
    const auto script = Script(scratch, ui, root);
    if (page->Tick(script))
        W32(ui + kMenuInput, 0);
}

void ExitMenuSounds(X86Context& cpu, uint8_t*)
{
    using namespace kernel;
    auto page = FindPage(R32(layout::kUi));
    if (page && page->Sound)
        W32(cpu.esp + 4, page->Sound(R32(cpu.esp + 4)));
}

// Compatibility entry point for the input hook emitted by the recompiler.
void OptionsMenu(X86Context& cpu, std::uint8_t*)
{
    auto saved = cpu;
    game::UpdateModuleScene(cpu);
    auto surface = mods::Service<blackout::MenuSurface>(blackout::MenuSurfaceService);
    game::EndMenuIcons(surface ? surface->opacity() : 1.f);
    cpu = saved;
}
