#pragma once
#include <blackout/ModAPI.hpp>
#include <blackout/NativeStage.hpp>

namespace blackout
{
    inline constexpr char ModsMenuService[] = "menu.mods.3";
    inline constexpr char ModsPresentationService[] = "menu.mods.presentation.3";

    // Strings and dependency pointers are borrowed for the duration of the callback.
    struct ModMenuEntry
    {
        const char *UUID, *ID, *Name, *Version, *Author, *Description, *Status, *DisableBlocker;
        const char* const* Dependencies;
        std::size_t DependencyCount;
        bool Enabled, RequiresRestart, PendingRestart, AlwaysActive, Bundled;
    };
    using ModVisitor = void (*)(void*, const ModMenuEntry&);
    using MenuLineWriter = void (*)(void*, const char*);

    struct ModsScene
    {
        static constexpr std::size_t DetailLines = 10;
        const NativeStage& Stage;
        float HorizontalInset;
        std::uint32_t Anchor, Focused, Selector, Backdrop;
        const float* BackdropBounds;
        bool Leaving;
        std::size_t RowCount;
        const std::uint32_t *Names, *Statuses, *Details;
        std::uint32_t Title, Toggle, Confirm, Back, Select, Import, Warning, Message, Restart, Cancel, AcceptRestart;
        std::size_t DetailOffset{};
    };
    struct SelectorWidths
    {
        float List, Actions;
    };

    struct ModsPresentation
    {
        SelectorWidths (*Draw)(const ModsScene&);
        void (*Describe)(const ModMenuEntry&, void*, MenuLineWriter);
        SelectorWidths draw(const ModsScene& scene) const
        {
            return Draw(scene);
        }
        void describe(const ModMenuEntry& mod, void* context, MenuLineWriter write) const
        {
            Describe(mod, context, write);
        }
    };
    struct ModsMenu
    {
        void (*Visit)(void*, ModVisitor);
        bool (*SetEnabled)(const char*, bool);
        // Pass a UTF-8 package path, or null to open the native picker. Cancellation returns zero.
        unsigned (*Import)(const char*, void*, MenuLineWriter);
        bool (*RequiresRestart)();
        bool (*Restart)();
        void visit(void* context, ModVisitor visitor) const
        {
            Visit(context, visitor);
        }
        bool setEnabled(const char* uuid, bool enabled) const
        {
            return SetEnabled(uuid, enabled);
        }
        unsigned importPackage(const char* path, void* context, MenuLineWriter error) const
        {
            return Import(path, context, error);
        }
        bool requiresRestart() const
        {
            return RequiresRestart();
        }
        bool restart() const
        {
            return Restart();
        }
        bool publishPresentation(const ModAPI& api, const ModsPresentation& presentation) const
        {
            return api.publishService(ModsPresentationService, &presentation);
        }
    };
}
