#pragma once
#include <blackout/FlashText.hpp>
#include <blackout/ModAPI.hpp>

namespace blackout
{
    // Valid only during the native menu tick. Clip handles belong to the current Flash scene.
    struct MenuScript
    {
        X86Context& CPU;
        std::uint32_t Root;
        const char* RequestedPage;
        bool Leaving, ConfirmPressed;
        std::uint32_t (*Member)(X86Context&, std::uint32_t, const char*);
        std::uint32_t (*DuplicateClip)(X86Context&, std::uint32_t, const char*, const char*, const char*);
        bool (*SetString)(X86Context&, std::uint32_t, const char*, const char*);
        bool (*MakeButton)(X86Context&, std::uint32_t, std::uint32_t);
        void (*Link)(X86Context&, std::uint32_t, std::uint32_t);
        std::uint32_t (*FindTextField)(std::uint32_t);
        void (*RunActions)(X86Context&);
        void (*SetLocalizedText)(X86Context&, std::uint32_t, std::uint32_t);
        void (*RequestExit)();
        FlashText (*BindText)(X86Context&, std::uint32_t clip, const char* originalVariable, const char* variable);
        void (*WriteText)(FlashText, const char*, bool translated);
        void (*SetFocus)(X86Context&, std::uint32_t);
        bool (*SetMember)(X86Context&, std::uint32_t, const char*, std::uint32_t);
        std::uint32_t (*Method)(X86Context&, std::uint32_t, const char*);
        void (*ChangeSound)(X86Context&);
        std::uint32_t Input;
        FlashText bindText(std::uint32_t clip, const char* originalVariable, const char* variable) const
        {
            return BindText(CPU, clip, originalVariable, variable);
        }
        void writeText(FlashText field, const char* text, bool translated = false) const
        {
            WriteText(field, text, translated);
        }
        void setFocus(std::uint32_t button) const
        {
            SetFocus(CPU, button);
        }
        bool setMember(std::uint32_t clip, const char* key, std::uint32_t value) const
        {
            return SetMember(CPU, clip, key, value);
        }
        std::uint32_t method(std::uint32_t object, const char* name) const
        {
            return Method(CPU, object, name);
        }
        void changeSound() const
        {
            ChangeSound(CPU);
        }

        std::uint32_t member(std::uint32_t parent, const char* name) const
        {
            return Member(CPU, parent, name);
        }
        std::uint32_t duplicateClip(std::uint32_t parent, const char* path, const char* name, const char* depth) const
        {
            return DuplicateClip(CPU, parent, path, name, depth);
        }
        bool setString(std::uint32_t clip, const char* field, const char* value) const
        {
            return SetString(CPU, clip, field, value);
        }
        bool makeButton(std::uint32_t clip, std::uint32_t like) const
        {
            return MakeButton(CPU, clip, like);
        }
        void link(std::uint32_t above, std::uint32_t below) const
        {
            Link(CPU, above, below);
        }
        std::uint32_t findTextField(std::uint32_t clip) const
        {
            return FindTextField(clip);
        }
        void runActions() const
        {
            RunActions(CPU);
        }
        void setLocalizedText(std::uint32_t binding, std::uint32_t stringID) const
        {
            SetLocalizedText(CPU, binding, stringID);
        }
        void requestExit() const
        {
            RequestExit();
        }
        void (*PlayBackSound)(X86Context&);
        void playBackSound() const
        {
            PlayBackSound(CPU);
        }
    };

    enum class SceneResult
    {
        Pass,
        Own,
        Consume
    };
    struct NativeSceneProvider
    {
        bool (*Active)();
        SceneResult (*Tick)(const char* page, const MenuScript& script);
        bool active() const
        {
            return Active();
        }
        SceneResult tick(const char* page, const MenuScript& script) const
        {
            return Tick(page, script);
        }
    };
    inline constexpr char NativeSceneService[] = "menu.scene.1";
    // Publish under menu.page.2.<lowercase native page name>. Returning true consumes the input.
    struct MenuPage
    {
        bool (*Tick)(const MenuScript&);
        std::uint32_t (*Sound)(std::uint32_t);
    };
}
