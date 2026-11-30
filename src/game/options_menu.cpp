// Recomp settings in the game's own options menus: RECOMP SETTINGS, MOUSE AND KEYBOARD and CONTROLLER buttons under
// the stock ones load the page again with the F10 panel's rows in their place. A row is two copies of a stock button
// clip, its name and its value; the name's copy stands in for the script's button object, so the script moves the
// focus and the cursor works. On the pause menu's options our buttons take the prompts' rows: the select prompt goes,
// copies of the confirm and back prompts sit side by side below.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <sstream>
#include "mods/menu/ModBrowser.hpp"
#include "mods/menu/MenuFade.hpp"
#include "mods/import/PackageImporter.hpp"
#include "app/app.h"
#include "app/Restart.hpp"
#include "common/options.h"
#include <iterator>
#include <string>
#include <vector>

#include "common/menu.h"
#include "common/controller.h"
#include "common/mouse_keyboard.h"
#include "common/translations.h"
#include "core/log.h"
#include "game/black_ops.h"
#include "game/flash.h"
#include "game/RowReveal.hpp"
#include "game/layout.h"
#include "game/menu_icons.h"
#include "xdk/hle.h"

using namespace kernel;
using namespace layout;
using app::rows::Row;
using flash::Button;
using flash::Find;
using flash::FindField;
using flash::Focus;
using flash::Link;
using flash::Member;
using flash::Members;
using flash::Method;
using flash::Set;
using flash::String;
using flash::Text;

namespace {

constexpr uint32_t kHashTable = 0x2AC908;
const char* const kCaptions[] = {"RECOMP SETTINGS", "MOUSE AND KEYBOARD", "CONTROLLER", "MODS"};
constexpr int kEntries = int(std::size(kCaptions));
constexpr int kSlots = 8;
constexpr int kDepth = 100;
constexpr int kEscape = 0x1B;
constexpr int kSettingsMode = 1;  // a page's mode: 0 our buttons, else the caption shown plus one
constexpr int kPrompts = 2;
constexpr int kModsMode = kEntries;
constexpr int kBlackOpsMode = kEntries + 1;
constexpr Row kRifle{app::rows::Kind::Value, 0, "ENABLE M16A2"};
constexpr Row kContinue{app::rows::Kind::Heading, 0, "CONTINUE"};

// the selection bar, Main.ButtonSelector: its parts by depth; once shown it stops on frame 10, its data's frame 9
constexpr int kBarRest = 9;
constexpr int kBarBox = 1;
constexpr int kBarLine = 5;
constexpr int kBarTick = 7;
constexpr int kBarScan = 11;
constexpr float kBarLeft = -5.0f;  // the box's left end and the left tick
constexpr float kTickGap = 10.0f;  // past the end of the widest value
constexpr float kNameGap = 12.0f;  // between the widest name and the values

// the rows' font, as the name entry's caret measures it
constexpr uint32_t kFindFont = 0x13CD0;   // stdcall (game object, name): a font
constexpr uint32_t kFontName = 0x28E63C;  // "Eurostile LT Std"
constexpr float kTextHeight = 15.0f;      // the stock buttons' text fields
constexpr float kTextLeft = 2.0f;         // the text field in its button's label clip

// the stock bar on frame 10: its box's x scale, the x of its right tick, right line and Scan
struct Bar {
    float box;
    float tick;
    float line;
    float scan;
};

// an options page of the game
struct Host {
    const char* page;
    const char* holder;        // the clip in Main its buttons are in, null for Main
    const char* button;        // a stock button, copied for ours
    const char* under;         // the clip our buttons go under, the first this far down
    float drop;
    const char* first;         // the first and last button objects of its ring
    const char* last;
    // the rows, from the stock button
    float pitch;
    float name_x;
    float value_x;
    float stage_x;             // first row origin on the authored 640-wide stage
    float scale;
    float lit;                 // the name's scale once focused, its HighlightFrame
    const char* hint;          // the string of a prompt our buttons take the place of
    const char* stock[14];     // what the rows take the place of
    Bar bar;
    // prompts our buttons push down, copied in a row below them: x of each and y, from the stock clip
    const char* prompts[kPrompts];
    float prompt_x[kPrompts];
    float prompt_y;
    bool flashes;  // TextAnim flashes a box on each stock row
};
constexpr Host kHosts[] = {
    {"OptionsMenuXbox", "TextAnim", "_level4.Main.TextAnim.ControllerSetup_Text", "Playerprofile_Text", 25.0f,
     "controllerButton", "Playerprofile", 25.0f, 0.0f, 185.0f, 301.0f, 0.9f, 1.1f, nullptr,
     {"ControllerSetup_Text", "SoundSetup_Text", "PictureSetup_Text", "Playerprofile_Text"},
     {1.0f, 245.0f, 445.0f, -5.0f}, {}, {}, 0.0f, true},
    {"PauseMenuOptionXbox", nullptr, "_level4.Main.ToggleCrouch", "ToggleCrouch", 222.0f,
     "toggleCrouchButton", "musicVolumeButton", 27.0f, 0.0f, 245.0f, 216.0f, 1.0f, 1.0f, "$FE_SELECT",
     {"ToggleCrouch", "ToggleCrouchOn_Text", "ToggleCrouchOff_Text", "InvertLook", "InvertLookOn_Text",
      "InvertLookOff_Text", "Vibration", "VibrationOn_Text", "VibrationOff_Text", "SFXVolume", "Sound_Volume",
      "MusicVolume", "Music_Volume"},
     {1.4f, 343.55f, 443.55f, 168.35f},
     // stage y 458 under the third button's bar (to 441), the screen ends at 480
     {"_level4.Main.ConfirmPrompt", "_level4.Main.BackPrompt"}, {-16.0f, 164.0f}, 306.0f, false},
};

// a text the page shows from here: its string id, the text, the data of the field showing it
struct Field {
    uint32_t id;
    uint32_t text;
    uint32_t data;
};
enum { kTitle, kEntry, kName = kEntry + kEntries, kValue = kName + kSlots, kBrowser = kValue + kSlots, kBrowserFields = 21, kFields = kBrowser + kBrowserFields };
constexpr uint32_t kFieldSize = 64;
Field g_fields[kFields];

struct Page {
    const Host* host = nullptr;
    int mode = -1;  // 0 the stock buttons and ours, 1 and 2 the rows of each caption
    bool failed = false;
    uint32_t first = 0;  // our first clip
    uint32_t lead = 0;   // the stock clip ours keep their places from
    uint32_t entry[kEntries] = {};
    uint32_t prompt[kPrompts] = {};
    game::RowReveal Reveal;
    uint32_t name[kSlots] = {};
    uint32_t value[kSlots] = {};
    size_t slots = 0;
    size_t top = 0;
    float flash_right = 0;
    float natural_column = 0;
    float value_x = 0;  // the values' column, past the widest name
    mods::ModBrowser Browser;
    mods::MenuFade Fade;
    uint32_t BrowserMain = 0;
    bool BackSent = false;
    uint32_t BrowserClips[kBrowserFields]{};
    uint32_t Backdrop = 0;
    float BackdropBounds[4]{};
    size_t ActionSlot = 0;
    bool ToggleHeld = true;
    bool ImportHeld = true;
    bool RestartHeld = true;
    bool ConfirmRestart = false;
    bool RestartRequested = false;
    bool WaitForConfirmRelease = false;
    uint32_t ReturnFocus = 0;
    std::string ImportMessage;
    std::deque<std::string> ModLabels;
    std::deque<Row> ModRows;
    std::vector<mods::ModInfo> Mods;
    std::vector<const Row*> rows;  // null restores the defaults
    int capture = 0;  // a key binding: 1 the keys come up, 2 the next key binds or Escape leaves, 3 they come up again
    controller::Capture pad_capture;
    size_t bind = 0;  // its row
};
bool g_restore_black_ops = false;
bool s_ImportedPackages = false;
Page g_page;     // game thread
uint32_t s_OpeningFromMain = 0;
int g_next = 0;  // the mode of the page being loaded
int g_last = 0;  // the mode before it, whose button takes the focus back
const Row* g_group = nullptr;  // the settings' category shown, null for the list of them

// the id of a string by its name
uint32_t Hash(const char* text) {
    uint32_t h = ~0u;
    for (; *text; text++) h = uint32_t(int32_t(h) >> 8) ^ R32(kHashTable + ((h ^ uint8_t(*text)) & 0xFF) * 4);
    return h;
}

// that field shows field n from now on
bool Show(X86Context& ctx, int n, uint32_t clip, const char* shows = nullptr, const char* text = nullptr) {
    Field& f = g_fields[n];
    char name[16];
    std::snprintf(name, sizeof(name), "$RC_%d", n);
    if (!f.text) {
        f.id = Hash(name + 1);
        f.text = mem::AllocSystem(kFieldSize);
        G<char>(f.text) = 0;
    }
    uint32_t field = FindField(clip, shows);
    if (!field) return false;
    f.data = R32(field + flash::kClipData);
    if (text) std::snprintf(static_cast<char*>(HostPtr(f.text)), kFieldSize, "%s", text);
    return Set(ctx, field, "variable", String(ctx, name));
}

void Write(Field& f, const std::string& text) {
    char* shown = static_cast<char*>(HostPtr(f.text));
    if (!f.data || std::strncmp(text.c_str(), shown, kFieldSize - 1) == 0) return;
    std::snprintf(shown, kFieldSize, "%s", text.c_str());
    // made again at the next draw
    W32(f.data + flash::kFieldFlags, (R32(f.data + flash::kFieldFlags) & ~1u) | 0x204);
}

// a copy of a stock clip beside it, stopped
uint32_t Copy(X86Context& ctx, uint32_t holder, const char* from, const char* name, int depth) {
    char number[12];
    std::snprintf(number, sizeof(number), "%d", depth);
    ctx.eax = Text(from);
    CallGuest(ctx, flash::kCall, {Text("duplicateMovieClip"), 0, 2, Text(name), Text(number)});
    uint32_t clip = Member(ctx, holder, name);
    if (flash::Type(clip) != flash::kSprite) return 0;
    uint32_t data = R32(clip + flash::kClipData);
    W32(data + flash::kDataFlags, R32(data + flash::kDataFlags) & ~flash::kDataPlaying);
    return clip;
}

void Hide(uint32_t clip) {
    if (flash::IsClip(clip)) W32(clip + flash::kClipFlags, R32(clip + flash::kClipFlags) & ~flash::kClipShown);
}

// ours keep their places from a stock clip, which the page slides and fades in: x, y, then its colours
void Follow(const Page& p, uint32_t selector = 0, uint32_t focus = 0) {
    const Host& h = *p.host;
    if (p.mode == kModsMode) {
        const float inset = G<float>(kStageX);
        const float left = 40.f - inset;
        if (p.Backdrop) {
            const auto& bounds = p.BackdropBounds;
            const float width = 640.f + 2*inset;
            const float scale = std::max(width/(bounds[2]-bounds[0]), 480.f/(bounds[3]-bounds[1]));
            mods::ModBrowser::Place(p.Backdrop, 320.f-scale*(bounds[0]+bounds[2])*.5f,
                                    240.f-scale*(bounds[1]+bounds[3])*.5f, scale);
        }
        const float right = 300.f;
        // Main fades the whole browser. The stock button has a later, separate row reveal.
        auto place = [&](uint32_t clip, float x, float y, float scale) {
            if (!clip) return;
            std::memcpy(HostPtr(clip + flash::kClipColours), HostPtr(p.lead + flash::kClipColours),
                        flash::kColoursSize);
            if (!p.Fade.leaving()) G<float>(clip + flash::kClipColours) = 1.f;
            mods::ModBrowser::Place(clip, x, y, scale);
            if (selector && clip == focus) mods::ModBrowser::Place(selector, x, y, scale);
        };
        for (size_t i = 0; i < p.slots; ++i) {
            place(p.name[i], left, 108.f + 27.f*i, 1.f);
            place(p.value[i], right - 80.f, 108.f + 27.f*i, .78f);
        }
        place(p.BrowserClips[0], left, 31.f, 1.45f);
        for (size_t i = 0; i < mods::ModBrowser::DetailLines; ++i)
            place(p.BrowserClips[1+i], right, 108.f + i*20.f, i ? .9f : 1.1f);
        place(p.BrowserClips[11], right+25.f, 336.f, 1.f);
        place(p.BrowserClips[12], right, 393.f, .9f);
        place(p.BrowserClips[13], right, 421.f, .9f);
        place(p.BrowserClips[14], right+25.f, 365.f, .9f);
        place(p.BrowserClips[15], left+25.f, 393.f, .9f);
        place(p.BrowserClips[16], left, 454.f, .75f);
        place(p.BrowserClips[17], left, 420.f, .75f);
        place(p.BrowserClips[18], right+25.f, 454.f, .9f);
        place(p.BrowserClips[19], right, 169.f, 1.f);
        place(p.BrowserClips[20], right, 196.f, 1.f);
        // Flash colour transforms store alpha, red, green and blue multipliers.
        auto warning = p.BrowserClips[16] + flash::kClipColours;
        G<float>(warning+4) = 2.3f;
        G<float>(warning+8) = 1.55f;
        G<float>(warning+12) = .3f;
        return;
    }
    auto follow = [&p](uint32_t clip, float x, float y) {
        if (!clip) return;
        G<float>(clip + flash::kClipX) = G<float>(p.lead + flash::kClipX) + x;
        G<float>(clip + flash::kClipY) = G<float>(p.lead + flash::kClipY) + y;
        std::memcpy(HostPtr(clip + flash::kClipColours), HostPtr(p.lead + flash::kClipColours), flash::kColoursSize);
    };
    for (int i = 0; i < kEntries; i++) follow(p.entry[i], 0.0f, h.drop + (h.hint ? 19.f : h.pitch) * float(i));
    for (int i = 0; i < kPrompts; i++) follow(p.prompt[i], h.prompt_x[i], h.prompt_y);
    for (int i = 0; i < kSlots; i++) {
        follow(p.name[i], h.name_x, h.pitch * float(i));
        follow(p.value[i], p.value_x, h.pitch * float(i));
    }
}

void Sound(X86Context& ctx) {
    ctx.eax = Text("_level4.MyMenu");
    CallGuest(ctx, flash::kCall, {Text("PlayChangeSound"), 0, 0});
}

// the prompts our buttons push down: each hidden, a copy in its place below
bool MovePrompts(X86Context& ctx, uint32_t holder) {
    Page& p = g_page;
    for (int i = 0; i < kPrompts; i++) {
        const char* from = p.host->prompts[i];
        if (!from) continue;
        char name[16];
        std::snprintf(name, sizeof(name), "RC_P%d", i);
        if (!(p.prompt[i] = Copy(ctx, holder, from, name, kDepth + kEntries + i))) return false;
        Hide(Member(ctx, holder, std::strrchr(from, '.') + 1));
    }
    return true;
}

// our buttons under the stock ones, in their ring
bool Entries(X86Context& ctx, uint32_t root, uint32_t holder) {
    Page& p = g_page;
    const Host& h = *p.host;
    uint32_t top = Member(ctx, root, h.first);
    uint32_t above = Member(ctx, root, h.last);
    p.lead = Member(ctx, holder, h.under);
    if (!top || !above || !flash::IsClip(p.lead)) return false;
    for (int i = 0; i < kEntries; i++) {
        char name[16];
        std::snprintf(name, sizeof(name), "RC_E%d", i);
        if (!(p.entry[i] = Copy(ctx, holder, h.button, name, kDepth + i))) return false;
        if (!Show(ctx, kEntry + i, p.entry[i], nullptr, app::Ui(kCaptions[i]).c_str())) return false;
    }
    if (!MovePrompts(ctx, holder)) return false;
    p.first = p.entry[0];
    Follow(p);
    CallGuest(ctx, flash::kRunActions, {R32(flash::kPlayer)});
    for (int i = 0; i < kEntries; i++) {
        if (!Button(ctx, p.entry[i], top)) return false;
        if (!Set(ctx, p.entry[i], "actionSelectPage", String(ctx, h.page))) return false;
        Link(ctx, above, p.entry[i]);
        above = p.entry[i];
    }
    Link(ctx, above, top);
    if (!h.hint) return true;
    for (uint32_t clip = FindField(holder, h.hint); clip; clip = R32(clip + flash::kClipParent))
        if (R32(clip + flash::kClipParent) == holder) Hide(clip);
    return true;
}

// every page shows a list of its categories first
bool Grouped(int mode) { return mode != 0; }

// a grouped page's categories, each a row
bool Listing(const Page& p) { return p.mode != kModsMode && p.mode != kBlackOpsMode && Grouped(p.mode) && !g_group; }

// the rows of the page's mode
void Fill(Page& p) {
    p.rows.clear();
    if (p.mode == kModsMode) {
        p.Mods = mods::List();
        auto add = [&](std::string label) {
            p.ModLabels.push_back(std::move(label));
            p.ModRows.push_back({app::rows::Kind::Heading, 0, p.ModLabels.back().c_str()});
            p.rows.push_back(&p.ModRows.back());
        };
        for (const auto& mod : p.Mods) add(mod.Name);
        if (p.Mods.empty()) add("NO MODS INSTALLED");
        p.slots = std::min(p.slots, p.rows.size());
        return;
    }
    if (p.mode == kBlackOpsMode) {
        p.rows = {&kRifle, &kContinue};
        p.slots = p.rows.size();
        return;
    }
    size_t count = 0;
    const Row* list = app::rows::Page(p.mode - 1, &count);
    bool listing = Listing(p);
    bool inside = !g_group;
    for (size_t i = 0; i < count; i++) {
        if (!app::rows::Visible(list[i])) continue;
        bool heading = list[i].kind == app::rows::Kind::Heading;
        if (g_group && heading) inside = &list[i] == g_group;
        if (heading == listing && inside) p.rows.push_back(&list[i]);
    }
    bool defaults = !Grouped(p.mode) || listing;
    if (p.mode > kSettingsMode && defaults) p.rows.push_back(nullptr);
    p.slots = std::min(p.slots, p.rows.size());
    p.top = 0;
}

float ValueColumn(X86Context& ctx, const Page& p);

// the panel's rows in place of the stock buttons
bool Rows(X86Context& ctx, uint32_t root, uint32_t holder, uint32_t menu) {
    Page& p = g_page;
    const Host& h = *p.host;
    uint32_t like = Member(ctx, root, h.first);
    uint32_t nothing = Method(ctx, like, "Select");
    p.lead = Member(ctx, holder, std::strrchr(h.button, '.') + 1);
    if (!nothing || !flash::IsClip(p.lead)) return false;
    p.slots = kSlots;
    Fill(p);
    for (size_t i = 0; i < p.slots; i++) {
        char name[16];
        std::snprintf(name, sizeof(name), "RC_N%d", int(i));
        p.name[i] = Copy(ctx, holder, h.button, name, kDepth + int(i));
        name[3] = 'V';
        p.value[i] = Copy(ctx, holder, h.button, name, kDepth + kSlots + int(i));
        if (!p.name[i] || !p.value[i]) return false;
        for (uint32_t clip : {p.name[i], p.value[i]}) {
            G<float>(clip + flash::kClipScaleX) = h.scale;
            G<float>(clip + flash::kClipScaleY) = h.scale;
        }
        if (!Show(ctx, kName + int(i), p.name[i]) || !Show(ctx, kValue + int(i), p.value[i])) return false;
    }
    if (p.mode == kModsMode) {
        auto main = Member(ctx, root, "Main");
        for (int i = 0; i < kBrowserFields; ++i) {
            char name[16];
            std::snprintf(name, sizeof(name), "RC_MOD%d", i);
            uint32_t clip = 0;
            if (i == 12 || i == 13) {
                const char* promptName = i == 12 ? "ConfirmPrompt" : "BackPrompt";
                clip = Member(ctx, main, promptName);
                if (clip && !Show(ctx, kBrowser+i, Member(ctx, clip, "Text"))) clip = 0;
            }
            if (!clip) {
                clip = Copy(ctx, holder, h.button, name, kDepth + 3*kSlots + i);
                if (!clip || !Show(ctx, kBrowser + i, clip)) return false;
            }
            p.BrowserClips[i] = clip;
        }
        // Depth 122 holds the right Options panel. Its first child is the textured background.
        auto panel = flash::ChildAtDepth(main, 122);
        auto artwork = flash::ChildAtDepth(panel, 1);
        if (flash::Type(panel) == flash::kSprite && !*flash::Name(panel) && artwork) {
            mods::ModBrowser::Place(artwork, 0, 0, 1);
            game::ClipBox(ctx, artwork, p.BackdropBounds, true);
            if (p.BackdropBounds[2] > p.BackdropBounds[0] && p.BackdropBounds[3] > p.BackdropBounds[1]) {
                p.Backdrop = artwork;
                for (auto part = flash::FirstChild(panel); part; part = R32(part+flash::kClipNext))
                    if (part != artwork) Hide(part);
            }
        }
        auto selector = Member(ctx, main, "ButtonSelector");
        auto clearChrome = [&](uint32_t container, uint32_t keep) {
            for (auto part = flash::FirstChild(container); part; part = R32(part + flash::kClipNext)) {
                if (part == keep || part == selector || (p.Backdrop && part == panel) || std::ranges::find(p.name, part) != std::end(p.name) ||
                    std::ranges::find(p.value, part) != std::end(p.value) ||
                    std::ranges::find(p.BrowserClips, part) != std::end(p.BrowserClips)) continue;
                Hide(part);
            }
        };
        if (holder != main) clearChrome(main, holder);
        clearChrome(holder, 0);
    }
    p.first = p.name[0];
    p.natural_column = p.value_x = ValueColumn(ctx, p);
    Follow(p);
    CallGuest(ctx, flash::kRunActions, {R32(flash::kPlayer)});
    for (size_t i = 0; i < p.slots; i++) {
        // a confirm on a button with no action is a back
        if (!Button(ctx, p.name[i], like)) return false;
        // a category loads the page again, with its rows
        bool set = Listing(p) ? Set(ctx, p.name[i], "actionSelectPage", String(ctx, h.page))
                              : Set(ctx, p.name[i], "actionSelectFunction", nothing);
        if (!set) return false;
        if (i) Link(ctx, p.name[i - 1], p.name[i]);
    }
    if (p.mode == kModsMode) {
        for (int field : {11, 19, 20}) {
            auto action = p.BrowserClips[field];
            if (!Button(ctx, action, like) || !Set(ctx, action, "actionSelectFunction", nothing)) return false;
        }
    }
    for (const char* stock : h.stock)
        if (stock) Hide(Member(ctx, holder, stock));
    Show(ctx, kTitle, holder, "$FE_OPTIONS");
    // back is the options page, not its own back
    Set(ctx, menu, "mfuncFunctionBack", 0);
    Set(ctx, menu, "mstrPageBack", String(ctx, p.mode == kBlackOpsMode ? "Difficulty" : h.page));
    Focus(ctx, p.name[0]);
    return true;
}

std::string NameText(const Row* row) { return app::Ui(row ? row->label : "RESTORE DEFAULTS"); }

// what row i of the page shows as its value
std::string ValueText(const Page& p, size_t i) {
    if (p.mode == kModsMode)
        return i < p.Mods.size() ? app::Ui(p.Mods[i].Enabled ? "ON" : "OFF") : "";
    const Row* row = p.rows[i];
    if ((p.capture == 1 || p.capture == 2) && p.bind == i) return app::Ui(row->kind == app::rows::Kind::PadBind ? "PRESS A BUTTON" : "PRESS A KEY");
    if (row == &kRifle) return app::Ui(game::BlackOpsRifleEnabled() ? "ON" : "OFF");
    if (!row || row->kind == app::rows::Kind::Heading) return " ";
    std::string value = app::rows::Value(*row);
    // key names as they are
    if (row->kind == app::rows::Kind::Bind && value != "UNBOUND") return value;
    return app::Ui(value);
}

uint32_t Glyph(uint32_t font, uint16_t code) {
    uint32_t glyph = R32(font + kFontGlyphs + (code & 0x7F) * 4);
    uint32_t last = R32(font + kFontLastGlyph);
    if (!glyph) return last;
    for (int left = 256; G<uint16_t>(glyph + kGlyphCode) != code && glyph != last && left; left--) glyph += kGlyphSize;
    return glyph;
}

// UTF-8 text's characters, as the font codes its glyphs
std::vector<uint16_t> Codes(const std::string& text) {
    std::vector<uint16_t> codes;
    for (size_t i = 0; i < text.size(); i++) {
        uint8_t c = uint8_t(text[i]);
        if (c >= 0xE0 && i + 2 < text.size()) {
            codes.push_back(uint16_t((c & 0x0F) << 12 | (text[i + 1] & 0x3F) << 6 | (text[i + 2] & 0x3F)));
            i += 2;
        } else if (c >= 0xC0 && i + 1 < text.size()) {
            codes.push_back(uint16_t((c & 0x1F) << 6 | (text[i + 1] & 0x3F)));
            i++;
        } else {
            codes.push_back(c);
        }
    }
    return codes;
}

// a text's width at a height of 1, as 0xC3AF0
float Measure(uint32_t font, const std::string& text) {
    std::vector<uint16_t> codes = Codes(text);
    if (!font || codes.empty()) return 0.0f;
    uint32_t glyph = Glyph(font, codes[0]);
    float x = -G<float>(glyph + kGlyphLeft);
    for (size_t i = 1; i < codes.size(); i++) {
        x += G<float>(glyph + kGlyphAdvance);
        glyph = Glyph(font, codes[i]);
    }
    float spacing = R32(glyph + kGlyphSpaced) ? G<float>(font + kFontSpacing) : 1.0f;
    float end = x + G<float>(glyph + kGlyphLeft) + G<float>(glyph + kGlyphWidth) * spacing;
    return G<float>(font + kFontScale) * end;
}

// the stock column, further right when a focused name would run into it
float ValueColumn(X86Context& ctx, const Page& p) {
    const Host& h = *p.host;
    uint32_t font = CallGuest(ctx, kFindFont, {R32(kGame), kFontName});
    float widest = 0.0f;
    for (const Row* row : p.rows) widest = std::max(widest, Measure(font, NameText(row)));
    float name_end = h.name_x + (kTextLeft + widest * kTextHeight) * h.scale * h.lit;
    bool has_icons = std::any_of(p.rows.begin(), p.rows.end(), [](const Row* r) {
        return r && (r->kind == app::rows::Kind::Bind || r->kind == app::rows::Kind::PadBind);
    });
    return std::max(h.value_x, name_end + kNameGap + (has_icons ? 24.f : 0.f));
}

// Reserve the highlighted width for every row so the column and selector stay still as focus moves.
float FitRows(X86Context& ctx, Page& p) {
    const Host& h = *p.host;
    uint32_t font = CallGuest(ctx, kFindFont, {R32(kGame), kFontName});
    float widest = 0;
    for (size_t i = 0; i < p.rows.size(); ++i) widest = std::max(widest, Measure(font, ValueText(p, i)));
    float width = p.natural_column + (kTextLeft + widest*kTextHeight) * h.scale*h.lit;
    float room = 640.f + G<float>(kStageX) - h.stage_x - 16.f;
    float fit = std::clamp((room - kTickGap) / std::max(1.f, width), 0.1f, 1.f);
    p.value_x = p.natural_column * fit;
    for (size_t i = 0; i < p.slots; ++i) {
        for (uint32_t clip : {p.name[i], p.value[i]}) {
            G<float>(clip + flash::kClipScaleX) = h.scale * fit;
            G<float>(clip + flash::kClipScaleY) = h.scale * fit;
        }
    }
    return std::min(room, std::max(h.bar.tick, width*fit + kTickGap));
}

// the bar on the focused row reaches right, past the values, its ends and line as stock
void StretchBar(X86Context& ctx, const Page& p, uint32_t root, float right) {
    const Bar& stock = p.host->bar;
    uint32_t bar = Member(ctx, Member(ctx, root, "Main"), "ButtonSelector");
    if (flash::Type(bar) != flash::kSprite) return;
    uint32_t data = R32(bar + flash::kClipData);
    if (!data || data == flash::kNoData || R32(data + flash::kDataFrame) != kBarRest) return;
    float stretch = (right - kBarLeft) / (stock.tick - kBarLeft);
    int left = 256;
    for (uint32_t part = flash::FirstChild(bar); part && left; part = R32(part + flash::kClipNext), left--) {
        int depth = flash::Depth(part);
        if (depth == kBarBox) G<float>(part + flash::kClipScaleX) = stock.box * stretch;
        if (depth == kBarLine) G<float>(part + flash::kClipX) = stock.line + right - stock.tick;
        if (depth == kBarTick) G<float>(part + flash::kClipX) = right;
        if (depth == kBarScan) {
            G<float>(part + flash::kClipScaleX) = stretch;
            G<float>(part + flash::kClipX) = kBarLeft + (stock.scan - kBarLeft) * stretch;
        }
    }
}

// Delete on a binding row
void Clear(X86Context& ctx, const Row* row) {
    if (!row || row->kind != app::rows::Kind::Bind) return;
    std::string was = app::rows::Value(*row);
    input::Unbind(size_t(row->id));
    if (app::rows::Value(*row) != was) Sound(ctx);
}

const Host* FindHost(const char* name) {
    for (const Host& h : kHosts)
        if (std::strcmp(name, h.page) == 0) return &h;
    return nullptr;
}

bool PendingRestart(const Page& page) {
    return s_ImportedPackages || std::ranges::any_of(page.Mods, &mods::ModInfo::PendingRestart);
}

void UpdateModBrowser(X86Context& ctx, Page& page, size_t slot);

// the page's clips made again: the stock buttons and ours, or the rows of the mode asked for
void Build(X86Context& ctx, const Host& host, uint32_t root, uint32_t holder, uint32_t menu) {
    Page& p = g_page;
    p = {};
    for (Field& f : g_fields) f.data = 0;
    p.host = &host;
    p.mode = &host == &kHosts[0] && game::TakeBlackOpsPage() ? kBlackOpsMode : g_next;
    g_next = 0;
    // back from a category is its list
    const Row* back = nullptr;
    if (!p.mode && Grouped(g_last) && g_group) {
        back = g_group;
        g_group = nullptr;
        p.mode = g_last;
    }
    p.failed = !(p.mode ? Rows(ctx, root, holder, menu) : Entries(ctx, root, holder));
    if (p.mode == kModsMode && !p.failed) {
        UpdateModBrowser(ctx, p, 0);
        p.BrowserMain = Member(ctx, root, "Main");
        s_OpeningFromMain = 0;
        const auto now = mods::MenuFade::Clock::now();
        p.Fade.enter(game::Opt().menu_animations, now);
        G<float>(p.BrowserMain + flash::kClipColours) = p.Fade.opacity(now);
    }
    if (p.mode == kModsMode && p.failed) {
        if (auto main = Member(ctx, root, "Main")) G<float>(main + flash::kClipColours) = 1.f;
    }
    const char* shown = p.mode == kBlackOpsMode ? "BLACK OPS" : p.mode ? kCaptions[p.mode - 1] : "buttons";
    LOGI("options menu: %s, %s%s", host.page, shown, p.failed ? ", failed" : "");
    if (!p.failed && !p.mode && g_last) Focus(ctx, p.entry[g_last - 1]);
    size_t at = size_t(std::find(p.rows.begin(), p.rows.end(), back) - p.rows.begin());
    if (!p.failed && back && at < p.slots) Focus(ctx, p.name[at]);
    g_last = p.mode == kBlackOpsMode ? 0 : p.mode;
}

// the key binding's next step, see Page::capture
void UpdateCapture(uint32_t ui, uint32_t id) {
    Page& p = g_page;
    int vk = input::PressedKey();
    const Row& row = *p.rows[p.bind];
    if (row.kind == app::rows::Kind::PadBind) {
        int physical = p.pad_capture.Poll(vk == kEscape);
        if (physical >= 0) app::rows::SetPadBinding(row.id, physical);
        if (p.pad_capture.done) p.capture = 0;
        W32(ui + kMenuInput, 0);
        return;
    }
    if (p.capture == 2 && vk) {
        if (vk != kEscape) input::Bind(size_t(p.rows[p.bind]->id), vk);
        p.capture = 3;
    } else if (p.capture != 2 && !vk) {
        p.capture = p.capture == 1 ? 2 : 0;
    } else if (id == kInputBack) {
        p.capture = 0;  // a controller's back
    }
    W32(ui + kMenuInput, 0);
}

// past either end the rows scroll, then go round; false off the ends
bool UpdateScroll(X86Context& ctx, size_t slot, uint32_t id) {
    Page& p = g_page;
    size_t hidden = p.rows.size() - p.slots;
    if (id == kInputUp && slot == 0) {
        if (p.top) {
            p.top--;
        } else {
            p.top = hidden;
            Focus(ctx, p.name[p.slots - 1]);
        }
        return true;
    }
    if (id == kInputDown && slot == p.slots - 1) {
        if (p.top < hidden) {
            p.top++;
        } else {
            p.top = 0;
            Focus(ctx, p.name[0]);
        }
        return true;
    }
    return false;
}

// left, right or confirm on a row: a value steps, a binding listens, the last restores
void ApplyRowInput(size_t slot, uint32_t id, bool locked) {
    Page& p = g_page;
    const Row* row = p.rows[p.top + slot];
    bool value = row && row->kind == app::rows::Kind::Value;
    bool changes = id >= kInputLeft && id <= kInputConfirm;
    if (value && changes) {
        if (!locked) app::rows::Value(*row, id == kInputLeft ? -1 : 1);
    } else if (id == kInputConfirm && row && row->kind == app::rows::Kind::Heading) {
        g_group = row;
        g_next = p.mode;
    } else if (id == kInputConfirm && row) {
        p.pad_capture = {};
        p.capture = 1;
        p.bind = p.top + slot;
    } else if (id == kInputConfirm) {
        app::rows::Defaults(p.mode - 1);
    }
}

void UpdateRow(X86Context& ctx, uint32_t ui, size_t slot, uint32_t id, bool clear) {
    const Row* row = g_page.rows[g_page.top + slot];
    if (g_page.mode == kModsMode) {
        auto& page = g_page;
        bool held = input::ModToggleHeld();
        bool quick = held && !page.ToggleHeld;
        page.ToggleHeld = held;
        const bool importing = input::ModImportHeld();
        const bool openPicker = importing && !page.ImportHeld && InputTaken(ui);
        page.ImportHeld = importing;
        if (openPicker) {
            W32(ui + kMenuInput, 0);
            try {
                auto path = mods::ChoosePackage();
                if (!path.empty()) {
                    unsigned count = mods::ImportPackage(path, app::ExeDir() / "mods");
                    page.ImportMessage = std::to_string(count) + (count == 1 ? " MOD IMPORTED" : " MODS IMPORTED");
                    s_ImportedPackages = true;
                    Sound(ctx);
                }
            } catch (const std::exception& error) {
                page.ImportMessage = error.what();
                LOGE("Mods: import failed: %s", error.what());
            }
            return;
        }
        if (page.Mods.empty()) return;
        auto& mod = page.Mods[page.top + slot];
        page.Browser.focus(mod.UUID);
        if (quick || (id == kInputConfirm && page.Browser.Actions)) {
            if (mods::SetEnabled(mod.UUID, !mod.Enabled)) Sound(ctx);
        } else if (id == kInputConfirm) {
            page.ActionSlot = slot;
            page.Browser.Actions = true;
            Focus(ctx, page.BrowserClips[11]);
            Sound(ctx);
        } else if (id == kInputBack && page.Browser.Actions) {
            page.Browser.resetActions();
            Focus(ctx, page.name[slot]);
            Sound(ctx);
        } else if (page.Browser.Actions && (id == kInputDown || id == kInputUp)) {
            page.Browser.scroll(id == kInputDown);
        } else if (!UpdateScroll(ctx, slot, id)) return;
        W32(ui + kMenuInput, 0);
        return;
    }
    if (g_page.mode == kBlackOpsMode) {
        if (id == kInputBack) g_restore_black_ops = true;
        if (row == &kRifle && (id == kInputLeft || id == kInputRight || id == kInputConfirm)) {
            game::ToggleBlackOpsRifle();
            if (id != kInputConfirm) Sound(ctx);
        } else if (row == &kContinue && id == kInputConfirm) {
            game::StartBlackOpsMission(ctx);
        }
        return;
    }
    if (clear) Clear(ctx, row);
    bool value = row && row->kind == app::rows::Kind::Value;
    bool locked = row && !app::rows::Enabled(*row);  // greyed in the panel
    bool edge = UpdateScroll(ctx, slot, id);
    if (edge) {
        W32(ui + kMenuInput, 0);
    } else {
        ApplyRowInput(slot, id, locked);
    }
    bool stepped = value && !locked && (id == kInputLeft || id == kInputRight);
    if (edge || stepped) Sound(ctx);
}

// the title, the rows' names and values
void UpdateTexts(X86Context& ctx, const Page& p) {
    // a value lights up with its name: a clip's matrix, then its colours
    constexpr uint32_t kMatrixAndColours = 0x38;
    Write(g_fields[kTitle], app::Ui(p.mode == kBlackOpsMode ? "BLACK OPS" : g_group ? g_group->label : kCaptions[p.mode - 1]));
    for (size_t i = 0; i < p.slots; i++) {
        const Row* row = p.rows[p.top + i];
        Write(g_fields[kName + i], NameText(row));
        Write(g_fields[kValue + i], ValueText(p, p.top + i));
        if (row && mods::Service("input.prompts.1") && !(p.capture && p.bind == p.top+i)) {
            const prompts::Icon* art = nullptr;
            if (row->kind == app::rows::Kind::PadBind) art = prompts::Find(controller::Button(row->id).icon);
            if (row->kind == app::rows::Kind::Bind) {
                std::string key = app::rows::Value(*row);
                if (key != "UNBOUND") art = prompts::Key(key.substr(0, key.find('/')));
            }
            if (art) game::PlaceMenuIcon(ctx, p.value[i], art, true);
        }
        uint32_t from = flash::FirstChild(p.name[i]);
        uint32_t to = flash::FirstChild(p.value[i]);
        if (!from || !to) continue;
        std::memcpy(HostPtr(to + flash::kClipMatrix), HostPtr(from + flash::kClipMatrix), kMatrixAndColours);
    }
}

void UpdateModBrowser(X86Context& ctx, Page& page, size_t slot) {
    page.Mods = mods::List();
    const bool keyboard = input::KeyboardActive();
    auto write = [](size_t line, const std::string& text) { Write(g_fields[kBrowser + line], text); };
    auto legend = [&](size_t line, const char* label, const char* key, int button) {
        auto clip = page.BrowserClips[line];
        write(line, app::Ui(label));
        // Authored legends have a Button child. MenuPrompts renders it using the active device.
        if (!*label || Member(ctx, clip, "Button")) return;
        const auto* art = keyboard ? prompts::Key(key) :
            prompts::Find(button == 8 ? "xbox-dpad-ud" : controller::PhysicalButton(button).icon);
        game::PlaceMenuIcon(ctx, clip, art, true);
    };
    write(0, app::Ui("MODS"));
    const bool pending = PendingRestart(page);
    legend(18, pending && !page.ConfirmRestart ? "RESTART GAME" : "", "R", 4);
    legend(15, page.ConfirmRestart ? "" : "IMPORT", "I", 2);
    write(19, page.ConfirmRestart ? app::Ui("CANCEL") : "");
    write(20, page.ConfirmRestart ? app::Ui("RESTART") : "");
    write(16, pending ? app::Ui("Some mod changes require a restart") : "");
    write(17, page.ImportMessage);
    legend(13, "BACK", "BACKSPACE", 1);
    legend(14, page.Browser.Actions && page.Browser.canScroll() ? "SCROLL" : "SELECT", "LURD", 8);
    for (size_t i = 0; i < page.slots; ++i) {
        auto index = page.top + i;
        std::string name = index < page.Mods.size() ? page.Mods[index].Name : "NO MODS INSTALLED";
        Write(g_fields[kName + i], name);
        Write(g_fields[kValue + i], ValueText(page, index));
    }
    if (page.ConfirmRestart) {
        write(1, app::Ui("Restart the game now?"));
        for (size_t i = 2; i <= 11; ++i) write(i, "");
        legend(12, "CONFIRM", "ENTER", 0);
        return;
    }
    if (slot >= page.slots || page.top + slot >= page.Mods.size()) {
        for (size_t i = 1; i <= 12; ++i) write(i, "");
        return;
    }
    const auto& mod = page.Mods[page.top + slot];
    page.Browser.focus(mod.UUID);
    page.Browser.update(mod);
    for (size_t i = 0; i < mods::ModBrowser::DetailLines; ++i) write(1+i, page.Browser.detail(i));
    const char* action = mod.Enabled ? "DISABLE" : "ENABLE";
    if (mod.DisableBlocker.empty())
        legend(11, action, page.Browser.Actions ? "ENTER" : "T", page.Browser.Actions ? 0 : 3);
    else write(11, app::Ui("IN USE"));
    legend(12, "CONFIRM", "ENTER", 0);
}

void Tick(X86Context& ctx, uint32_t ui) {
    // read every tick, so a Delete that answers a capture is not a fresh press once it ends
    bool clear = input::TakeDeletePress();
    Page& p = g_page;
    const char* name = static_cast<const char*>(HostPtr(ui + kPageName));
    if (g_restore_black_ops && _stricmp(name, "Difficulty") == 0 && R32(ui + kPageReady) == kPageRunning) {
        uint32_t black = Member(ctx, flash::Level(flash::kMenuLevel), "blackPoint");
        if (black && Member(ctx, black, "actionSelectFunction")) {
            Focus(ctx, black);
            g_restore_black_ops = false;
        }
    }
    const Host* host = FindHost(name);
    bool running = host && R32(flash::kPlayerReady) == 1 && R32(flash::kPlayer) && R32(ui + kPageReady) == kPageRunning;
    if (!running) {
        if (*name && !host) {
            g_next = g_last = 0;
            g_group = nullptr;
        }
        p = {};
        return;
    }
    uint32_t going = R32(ui + kPageLeaving);
    bool leaving = going || R32(ui + kPageAsked) == 1;
    uint32_t root = flash::Level(flash::kMenuLevel);
    uint32_t holder = Member(ctx, root, "Main");
    uint32_t menu = Member(ctx, root, "MyMenu");
    if (host->holder) holder = Member(ctx, holder, host->holder);
    if (!holder || !menu) return;
    if (p.failed) {
        if (going == 1) p = {};
        return;
    }
    if (p.mode < 0 || Member(ctx, holder, p.mode ? "RC_N0" : "RC_E0") != p.first) {
        if (!leaving) Build(ctx, *host, root, holder, menu);
        return;
    }
    if (leaving) {
        if (p.mode == kModsMode) p.Fade.leave(mods::MenuFade::Clock::now());
        else if (going == 1) p = {};
        return;
    }
    Follow(p);
    uint32_t id = InputTaken(ui) ? R32(ui + kMenuInput) : 0;
    if (p.mode == kModsMode) {
        const auto now = mods::MenuFade::Clock::now();
        if (p.WaitForConfirmRelease) {
            if (id == kInputConfirm || id == kInputBack) {
                W32(ui + kMenuInput, kNoInput);
                id = kNoInput;
            } else if (InputTaken(ui)) {
                p.WaitForConfirmRelease = false;
            }
        }
        const bool held = input::ModRestartHeld();
        const bool ask = held && !p.RestartHeld && InputTaken(ui) && PendingRestart(p);
        p.RestartHeld = held;
        if (p.ConfirmRestart || (ask && !p.Fade.leaving())) {
            auto focus = Member(ctx, menu, "mFocusButton");
            if (!p.ConfirmRestart) {
                p.ReturnFocus = focus;
                p.ConfirmRestart = true;
                Focus(ctx, p.BrowserClips[19]);
                Sound(ctx);
            } else if (!p.RestartRequested) {
                if (id == kInputBack || (id == kInputConfirm && focus == p.BrowserClips[19])) {
                    p.ConfirmRestart = false;
                    p.WaitForConfirmRelease = true;
                    Focus(ctx, p.ReturnFocus);
                    Sound(ctx);
                } else if (id == kInputConfirm && focus == p.BrowserClips[20]) {
                    p.RestartRequested = app::RestartGame();
                    if (!p.RestartRequested) {
                        p.ImportMessage = app::Ui("Could not restart the game");
                        p.ConfirmRestart = false;
                        Focus(ctx, p.ReturnFocus);
                    }
                } else if (id == kInputUp || id == kInputDown) {
                    auto choice = p.BrowserClips[id == kInputDown ? 20 : 19];
                    if (focus != choice) {
                        Focus(ctx, choice);
                        Sound(ctx);
                    }
                }
            }
            W32(ui + kMenuInput, kNoInput);
            const size_t slot = p.Browser.Actions ? p.ActionSlot :
                std::find(p.name, p.name + p.slots, p.ReturnFocus) - p.name;
            UpdateModBrowser(ctx, p, slot);
            if (p.ConfirmRestart) StretchBar(ctx, p, root, 160.f);
            return;
        }
        if (id == kInputBack && !p.Browser.Actions) p.Fade.leave(now);
        G<float>(p.BrowserMain + flash::kClipColours) = p.Fade.opacity(now);
        if (p.Fade.leaving()) {
            if (!p.BackSent) {
                auto button = Member(ctx, menu, "mFocusButton");
                size_t slot = std::find(p.name, p.name + p.slots, button) - p.name;
                UpdateModBrowser(ctx, p, slot);
            }
            // Give the stock script one Back after the outgoing page has become transparent.
            const bool dispatch = !p.BackSent && InputTaken(ui) && p.Fade.opacity(now) == 0.f;
            W32(ui + kMenuInput, dispatch ? kInputBack : kNoInput);
            p.BackSent |= dispatch;
            return;
        }
    }
    uint32_t focus = Member(ctx, menu, "mFocusButton");
    if (!p.mode) {
        const uint32_t* at = std::find(std::begin(p.entry), std::end(p.entry), focus);
        if (id == kInputConfirm && at != std::end(p.entry)) {
            g_next = int(at - p.entry) + 1;
            if (g_next == kModsMode) s_OpeningFromMain = Member(ctx, root, "Main");
            g_group = nullptr;
        }
        return;
    }
    size_t slot = size_t(std::find(p.name, p.name + p.slots, focus) - p.name);
    if (p.mode == kModsMode && p.Browser.Actions && focus == p.BrowserClips[11]) slot = p.ActionSlot;
    if (p.capture) {
        UpdateCapture(ui, id);
    } else if (slot < p.slots) {
        UpdateRow(ctx, ui, slot, id, clear);
    }
    if (p.mode == kModsMode) {
        // The authored selector tracks the focused native button. Its right tick ends after the status column.
        const float listWidth = 300.f - (40.f - G<float>(kStageX)) - 18.f;
        StretchBar(ctx, p, root, p.Browser.Actions ? 160.f : listWidth);
        if (!p.Browser.Actions) {
            focus = Member(ctx, menu, "mFocusButton");
            slot = size_t(std::find(p.name, p.name + p.slots, focus) - p.name);
        }
        UpdateModBrowser(ctx, p, slot);
        return;
    }
    if (slot < p.slots) {
        float right = FitRows(ctx, p);
        Follow(p);
        StretchBar(ctx, p, root, right);
        p.flash_right = right;
    }
    UpdateTexts(ctx, p);
}

}  // namespace

void LayoutOptionsFlashes(X86Context& ctx, uint32_t main) {
    Page& p = g_page;
    // The next Options movie can render before Rows has replaced its stock buttons.
    if (g_next == kModsMode && s_OpeningFromMain && main != s_OpeningFromMain && game::Opt().menu_animations) {
        G<float>(main + flash::kClipColours) = 0.f;
        return;
    }
    if (p.mode == kModsMode && p.first && !p.failed) {
        if (main != p.BrowserMain) return;
        auto bar = Member(ctx, main, "ButtonSelector");
        if (!p.Fade.leaving()) {
            auto holder = p.host->holder ? Member(ctx, main, p.host->holder) : main;
            if (!holder || Member(ctx, holder, "RC_N0") != p.first) return;
            // The Options timeline moves the parent clips after the input tick has placed the rows.
            // Resolve stage positions against the frame that will actually be drawn.
            auto menu = Member(ctx, flash::Level(flash::kMenuLevel), "MyMenu");
            Follow(p, bar, Member(ctx, menu, "mFocusButton"));
            if (p.host->flashes) {
                G<float>(holder + flash::kClipColours) = 1.f;
                for (auto part = flash::FirstChild(holder); part; part = R32(part + flash::kClipNext)) {
                    if (std::ranges::find(p.name, part) == std::end(p.name) &&
                        std::ranges::find(p.value, part) == std::end(p.value) &&
                        std::ranges::find(p.BrowserClips, part) == std::end(p.BrowserClips)) Hide(part);
                }
            }
        }
        if (!p.Fade.leaving() && p.host->flashes) {
            auto holder = Member(ctx,main,p.host->holder);
            const float listWidth = 300.f - (40.f-G<float>(kStageX)) - 18.f;
            p.Reveal.update(ctx,holder,true,{p.name,p.slots},9,(listWidth-kBarLeft)/(p.host->bar.tick-kBarLeft),true);
        }
        G<float>(main + flash::kClipColours) = p.Fade.opacity(mods::MenuFade::Clock::now());
        for (auto part = flash::FirstChild(bar); part; part = R32(part + flash::kClipNext))
            if (flash::Depth(part) != kBarBox) Hide(part);
        return;
    }
    auto holder = Member(ctx,main,"TextAnim");
    const bool textAnim = holder != 0;
    if (!holder) holder = main;
    auto root = flash::Level(flash::kMenuLevel);
    if (p.host && p.first && !p.failed && Member(ctx,holder,p.mode ? "RC_N0" : "RC_E0")==p.first) {
        auto rows = p.mode ? std::vector<uint32_t>(p.name,p.name+p.slots) : game::MenuRows(ctx,root,holder);
        float scale = p.flash_right ? (p.flash_right-kBarLeft)/(p.host->bar.tick-kBarLeft) : 1.f;
        p.Reveal.update(ctx,holder,textAnim,rows,p.host->flashes ? 9 : -1,scale);
    } else if (mods::Service("frontend.timing.1")) {
        static game::RowReveal s_NativeReveal;
        auto rows = game::MenuRows(ctx,root,holder);
        s_NativeReveal.update(ctx,holder,textAnim,rows,-1,1.f);
    }
}

// ebp the front end, after the cursor's input and before the Flash player runs the page's script
void OptionsMenu(X86Context& ctx, uint8_t*) {
    X86Context saved = ctx;
    Tick(ctx, ctx.ebp);
    // Icon art is submitted outside Flash and must also stay hidden while the incoming movie is masked.
    const bool pendingBrowser = g_next == kModsMode && s_OpeningFromMain &&
        Member(ctx, flash::Level(flash::kMenuLevel), "Main") != s_OpeningFromMain;
    const float opacity = pendingBrowser ? 0.f : g_page.BrowserMain ? g_page.Fade.opacity(mods::MenuFade::Clock::now()) : 1.f;
    game::EndMenuIcons(opacity);
    ctx = saved;
}

namespace game {

int ModBrowserLegend(uint32_t clip) {
    if (g_page.mode != kModsMode || !clip) return -1;
    if (clip == g_page.BrowserClips[12]) return 0;
    if (clip == g_page.BrowserClips[13]) return 1;
    if (clip == g_page.BrowserClips[14]) return 8;
    return -1;
}

// mouse.cpp: a key binding takes the next click
bool OptionsCapturing() { return g_page.mode == kModsMode || g_page.capture != 0; }

// prompts.cpp's string lookup: a text of the page by its string id, 0 for none
uint32_t OptionsText(uint32_t id) {
    for (const Field& f : g_fields)
        if (f.text && f.id == id) return f.text;
    return 0;
}

}  // namespace game
