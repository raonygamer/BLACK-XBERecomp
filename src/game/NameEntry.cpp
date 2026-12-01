// Profile names on the keyboard: on the VirtualKeyboard page a typed character goes into the page script's name at
// its caret as the page's own keys put one in, within stringMaxLength; Backspace, Space and Enter call the page's
// BackSpace, DoSpace and DONE. Only what the keys offer types: small letters, digits and the ASCII symbols.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "common/MouseKeyboard.hpp"
#include "game/Flash.hpp"
#include "game/Layout.hpp"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;

namespace
{

    constexpr uint32_t s_GetVariableText = 0x101720; // eax path; cdecl (out): the value as text, no size limit
    constexpr uint32_t s_SetVariableText = 0x101790; // cdecl (path, text): a string value

    constexpr char s_Page[] = "VirtualKeyboard";
    constexpr char s_Symbols[] = "()&_^%\\/@#[]$;:'\"<>?!-*+={},.";
    constexpr uint32_t s_TextSize = 256;

    uint32_t s_Texts = 0; // three guest texts of kTextSize: two arguments and a result
    std::u16string s_Typed;

    uint32_t put(int slot, const std::string& text)
    {
        uint32_t at = s_Texts + slot * s_TextSize;
        std::snprintf(static_cast<char*>(HostPtr(at)), s_TextSize, "%s", text.c_str());
        return at;
    }

    std::string get(X86Context& ctx, const char* name)
    {
        uint32_t out = s_Texts + 2 * s_TextSize;
        G<uint8_t>(out) = 0;
        ctx.eax = put(0, std::string("_level4.") + name);
        CallGuest(ctx, s_GetVariableText, { out });
        return static_cast<const char*>(HostPtr(out));
    }

    void call(X86Context& ctx, const char* function)
    {
        ctx.eax = put(0, "_level4");
        CallGuest(ctx, flash::s_Call, { put(1, function), 0, 0 });
    }

    void insert(X86Context& ctx, uint32_t ui, char c)
    {
        std::string name = get(ctx, "FINALRESULTSTRING");
        if (name == "undefined")
            name.clear();
        if (name.size() >= size_t(std::atoi(get(ctx, "stringMaxLength").c_str())))
            return;
        size_t caret = std::min(size_t(std::max(std::atoi(get(ctx, "stringIndex").c_str()), 0)), name.size());
        name.insert(caret, 1, c);
        CallGuest(ctx, s_SetVariableText, { put(0, "_level4.FINALRESULTSTRING"), put(1, name) });
        // the page steps stringIndex itself, a number; the game takes one call a tick and UpdateString sends the caret too
        call(ctx, "CursorForward");
        W32(ui + s_CallWaits, 0);
        call(ctx, "UpdateString");
    }

    void type(X86Context& ctx, uint32_t ui, char16_t c)
    {
        if (c == u'\b')
            return call(ctx, "BackSpace");
        if (c == u' ')
            return call(ctx, "DoSpace");
        if (c == u'\r')
            return call(ctx, "DONE");
        if (c > 0x7F)
            return;
        char ascii = char(std::tolower(int(c)));
        bool offered = std::isalnum(static_cast<unsigned char>(ascii)) || (ascii && std::strchr(s_Symbols, ascii));
        if (offered)
            insert(ctx, ui, ascii);
    }

    bool onPage(uint32_t ui)
    {
        if (R32(flash::s_PlayerReady) != 1 || !R32(flash::s_Player))
            return false;
        if (R32(ui + s_PageReady) != s_PageRunning || R32(ui + s_PageLeaving))
            return false;
        return std::strcmp(static_cast<const char*>(HostPtr(ui + s_PageName)), s_Page) == 0;
    }

} // namespace

// ebp the front end, before the Flash player runs the page's script; one character a tick, as the page's calls to the
// game take one a tick
void NameEntry(X86Context& ctx, uint8_t*)
{
    bool on = onPage(ctx.ebp);
    input::setTextEntry(on);
    if (!on)
    {
        s_Typed.clear();
        return;
    }
    s_Typed += input::takeChars();
    if (s_Typed.empty() || R32(ctx.ebp + s_CallWaits))
        return;
    if (!s_Texts)
        s_Texts = mem::AllocSystem(3 * s_TextSize);
    if (!s_Texts)
        return;
    X86Context saved = ctx;
    type(ctx, ctx.ebp, s_Typed.front());
    s_Typed.erase(0, 1);
    ctx = saved;
}
