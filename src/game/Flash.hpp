#pragma once
// The game's Flash player: the script's values and the clips on screen
#include <string.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <string>

#include "xdk/hle.h"

namespace flash
{

    constexpr uint32_t s_Player = 0x2EC988;
    constexpr uint32_t s_PlayerReady = 0x2ED408; // 1 once the player runs
    constexpr uint32_t s_PlayerMovies = 0x18;

    // value: +0 vtable
    constexpr uint32_t s_MembersMethod = 0x0C; // in the vtable
    constexpr uint32_t s_ValueFlags = 4;
    constexpr uint32_t s_ValueDefined = 0x10;
    constexpr uint32_t s_TypeShift = 25;
    constexpr uint32_t s_ValueNumber = 8; // an integer's or a float's

    // value types
    constexpr uint32_t s_Float = 6;
    constexpr uint32_t s_Integer = 7;
    constexpr uint32_t s_FirstClip = 0xC;
    constexpr uint32_t s_Sprite = 0xD;
    constexpr uint32_t s_TextField = 0xF;
    constexpr uint32_t s_Movie = 0x12;

    // clip: matrix a b c d x y, depth in 17 bits
    constexpr uint32_t s_ClipName = 0x08;
    constexpr uint32_t s_ClipMatrix = 0x0C;
    constexpr uint32_t s_ClipScaleX = s_ClipMatrix; // the matrix's a
    constexpr uint32_t s_ClipScaleY = 0x18;         // its d
    constexpr uint32_t s_ClipX = 0x1C;
    constexpr uint32_t s_ClipY = 0x20;
    constexpr uint32_t s_ClipColours = 0x24;
    constexpr uint32_t s_ColoursSize = 0x20;
    constexpr uint32_t s_ClipParent = 0x44;
    constexpr uint32_t s_ClipData = 0x48;
    constexpr uint32_t s_ClipNext = 0x50;
    constexpr uint32_t s_ClipDepth = 0x54;
    constexpr uint32_t s_ClipFlags = 0x58;
    constexpr uint32_t s_ClipShown = 0x100000;
    constexpr uint32_t s_ClipPlaced = 0x10000; // placed by the script

    // a sprite's data
    constexpr uint32_t s_DataCharacter = 0x0C; // read on every frame the clip plays (0x10E3B0)
    constexpr uint32_t s_DataFrame = 0x18;
    constexpr uint32_t s_DataFlags = 0x1C;
    constexpr uint32_t s_DataPlaying = 0x2000000;
    constexpr uint32_t s_DataChildren = 0x24;
    constexpr uint32_t s_NoData = 0xBAADF00D;

    // a text field's data
    constexpr uint32_t s_FieldString = 0x1C;
    constexpr uint32_t s_FieldFlags = 0x6C;

    // a value's members: {name, value} each
    constexpr uint32_t s_MemberSlots = 0;
    constexpr uint32_t s_MemberTable = 4;
    constexpr uint32_t s_MemberClass = 8;
    constexpr uint32_t s_MemberSize = 8;
    constexpr uint32_t s_NameText = 8;           // in a name
    constexpr uint32_t s_DeletedName = 0x2AC7EC; // the name of a deleted member

    inline uint32_t type(uint32_t value)
    {
        if (!value || !(kernel::R32(value + s_ValueFlags) & s_ValueDefined))
            return 0;
        return kernel::R32(value + s_ValueFlags) >> s_TypeShift;
    }

    inline bool isClip(uint32_t value)
    {
        return type(value) >= s_FirstClip && type(value) <= s_Movie;
    }

    inline const char* nameText(uint32_t name)
    {
        return static_cast<const char*>(kernel::HostPtr(name + s_NameText));
    }

    inline const char* name(uint32_t clip)
    {
        return nameText(kernel::R32(clip + s_ClipName));
    }

    inline int depth(uint32_t clip)
    {
        return int32_t(kernel::R32(clip + s_ClipDepth) << 15) >> 15;
    }

    inline uint32_t members(X86Context& ctx, uint32_t value)
    {
        if (!type(value))
            return 0;
        ctx.ecx = value;
        return kernel::CallGuest(ctx, kernel::R32(kernel::R32(value) + s_MembersMethod), {});
    }

    inline uint32_t find(uint32_t members, const char* name)
    {
        uint32_t slots = members ? kernel::R32(members + s_MemberSlots) : 0;
        uint32_t table = members ? kernel::R32(members + s_MemberTable) : 0;
        for (uint32_t i = 0; table && slots <= 0x1000 && i < slots; i++)
        {
            uint32_t key = kernel::R32(table + i * s_MemberSize);
            uint32_t value = kernel::R32(table + i * s_MemberSize + 4);
            if (key && key != s_DeletedName && _stricmp(nameText(key), name) == 0)
                return type(value) ? value : 0;
        }
        return 0;
    }

    inline uint32_t member(X86Context& ctx, uint32_t value, const char* name)
    {
        return find(members(ctx, value), name);
    }

    constexpr int s_MenuLevel = 4; // the level menu pages load at

    constexpr int s_LoadingLevel = 5; // Loading_screen in the retail frontend

    // the movie at a level
    inline uint32_t level(int level)
    {
        uint32_t player = kernel::R32(s_Player);
        uint32_t movies = player ? kernel::R32(player + s_PlayerMovies) : 0;
        for (uint32_t clip = movies ? kernel::R32(movies) : 0; clip; clip = kernel::R32(clip + s_ClipNext))
            if (depth(clip) == level)
                return type(clip) == s_Movie ? clip : 0;
        return 0;
    }

    // a sprite's first child, the rest follow at kClipNext
    inline uint32_t firstChild(uint32_t clip)
    {
        if (type(clip) != s_Sprite && type(clip) != s_Movie)
            return 0;
        uint32_t data = kernel::R32(clip + s_ClipData);
        uint32_t list = data && data != s_NoData ? kernel::R32(data + s_DataChildren) : 0;
        uint32_t head = list ? kernel::R32(list) : 0;
        return head ? kernel::R32(head + s_ClipNext) : 0;
    }

    inline uint32_t childAtDepth(uint32_t parent, int targetDepth)
    {
        for (uint32_t part = firstChild(parent); part; part = kernel::R32(part + s_ClipNext))
            if (depth(part) == targetDepth)
                return part;
        return 0;
    }

    // the script: calls into it and its members set from here
    constexpr uint32_t s_Interpreter = 0x562C08;
    constexpr uint32_t s_SetMember = 0x100DB0;  // eax value or 0 to delete, edx name, ecx 0; (interpreter, object, 1, 0, 1)
    constexpr uint32_t s_NewString = 0xF5600;   // cdecl (text): a string value
    constexpr uint32_t s_Call = 0x101420;       // eax object path; cdecl (function, result, count, texts...)
    constexpr uint32_t s_CallValues = 0x101260; // the same, its arguments values
    constexpr uint32_t s_RunActions = 0x10F180; // (player): the frame actions waiting, a new clip's stop() among them

    // a name the player may keep: +0 its handle, +4 uses, length, room and hash, +12 the text
    inline uint32_t keptName(const char* text)
    {
        static std::map<std::string, uint32_t> s_Names;
        uint32_t& at = s_Names[text];
        if (!at)
        {
            uint32_t length = uint32_t(std::strlen(text));
            at = mem::AllocSystem(length + 13);
            kernel::W32(at, at + 4);
            kernel::G<uint16_t>(at + 4) = 0x4000;
            kernel::G<uint16_t>(at + 6) = uint16_t(length);
            kernel::G<uint16_t>(at + 8) = uint16_t(length);
            kernel::G<uint16_t>(at + 10) = 0;
            std::memcpy(kernel::HostPtr(at + 12), text, length + 1);
        }
        return at;
    }

    inline uint32_t text(const char* text)
    {
        return keptName(text) + 12;
    }

    inline uint32_t string(X86Context& ctx, const char* value)
    {
        return kernel::CallGuest(ctx, s_NewString, { text(value) });
    }

    inline bool set(X86Context& ctx, uint32_t object, const char* name, uint32_t value)
    {
        ctx.eax = value;
        ctx.edx = keptName(name);
        ctx.ecx = 0;
        return kernel::CallGuest(ctx, s_SetMember, { s_Interpreter, object, 1, 0, 1 }) & 0xFF;
    }

    // a text field in a clip, the one showing that string or the first
    inline uint32_t findField(uint32_t clip, const char* shows, int depth = 0)
    {
        int left = 256;
        for (uint32_t child = firstChild(clip); child && left; child = kernel::R32(child + s_ClipNext), left--)
        {
            uint32_t data = type(child) == s_TextField ? kernel::R32(child + s_ClipData) : 0;
            const char* name = data ? nameText(kernel::R32(data + s_FieldString)) : nullptr;
            if (data && (!shows || std::strcmp(name, shows) == 0))
                return child;
            if (uint32_t found = depth < 4 ? findField(child, shows, depth + 1) : 0)
                return found;
        }
        return 0;
    }

    // a method of a script object's class or of one that extends
    inline uint32_t method(X86Context& ctx, uint32_t object, const char* name)
    {
        for (int up = 0; up < 4; up++)
        {
            uint32_t entries = members(ctx, object);
            if (!entries)
                break;
            object = kernel::R32(entries + s_MemberClass);
            if (uint32_t found = find(members(ctx, object), name))
                return found;
        }
        return 0;
    }

    // a clip the page's script takes for one of its button objects, such as like
    inline bool button(X86Context& ctx, uint32_t clip, uint32_t like)
    {
        uint32_t frame = member(ctx, like, "HighlightFrame");
        uint32_t on = method(ctx, like, "HighLight");
        uint32_t off = method(ctx, like, "UnHighLight");
        return frame && on && off && set(ctx, clip, "movieClip", clip) && set(ctx, clip, "HighlightFrame", frame) &&
               set(ctx, clip, "HighLight", on) && set(ctx, clip, "UnHighLight", off);
    }

    inline void link(X86Context& ctx, uint32_t above, uint32_t below)
    {
        set(ctx, above, "buttonDown", below);
        set(ctx, below, "buttonUp", above);
    }

    inline void focus(X86Context& ctx, uint32_t button)
    {
        ctx.eax = text("_level4.MyMenu");
        kernel::CallGuest(ctx, s_CallValues, { text("SetFocusButton"), 0, 1, button });
    }

} // namespace flash
