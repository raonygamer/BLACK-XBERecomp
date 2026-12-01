#include "mods/lifecycle/ModManager.hpp"
#include <blackout/ControllerInput.hpp>
#include <blackout/MenuSurface.hpp>
// The mouse on the game side.
// Play: raw counts turn the view in the player's look update.
// Menus: Flash pages whose script keeps the focused button, each button's neighbours and takes one input a tick.
// The cursor steps the focus to the button under it, a click confirms, the wheel steps up and down. In a row of
// options a click picks the value or arrow under it, the left button held on a slider drags it.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/Controller.hpp"
#include "common/Menu.hpp"
#include "common/MouseKeyboard.hpp"
#include "common/Options.hpp"
#include "common/input/InputCapture.hpp"
#include "core/log.h"
#include "d3d/RenderMarkers.hpp"
#include "game/Flash.hpp"
#include "game/Layout.hpp"
#include "game/MenuIcons.hpp"
#include "xdk/hle.h"
#include <blackout/ControllerMotion.hpp>
#include <chrono>

using namespace kernel;
using namespace layout;
using flash::find;
using flash::isClip;
using flash::member;
using flash::members;
using flash::type;

// degrees a count at sensitivity 1
constexpr float s_Degrees = 0.05f;

// the player's controller: yaw positive left, pitch positive down, in degrees
constexpr uint32_t s_ControllerYaw = 0x18;
constexpr uint32_t s_ControllerPitch = 0x1C;
constexpr uint32_t s_ControllerAimWanted = 0x45;
constexpr uint32_t s_ControllerAimHeld = 0x104;
constexpr uint32_t s_ControllerInvertY = 0x101; // the game's invert look, for the stick
// degrees a second at full stick, and the power the stick is raised to
constexpr uint32_t s_ControllerYawSpeed = 0xB8;
constexpr uint32_t s_ControllerPitchSpeed = 0xBC;
constexpr uint32_t s_ControllerCurve = 0xC8;
// the right stick this frame, turn left and turn up; the gun's sway reads them as player+0x5C8 and +0x5CC
constexpr uint32_t s_ControllerStickYaw = 0xD8;
constexpr uint32_t s_ControllerStickPitch = 0xDC;

// the stick deflection that turns as far through the game's curve, full the turn of a full stick
float Deflection(float degrees, float full, float curve)
{
    if (!(full > 0))
        return 0.0f;
    float x = std::min(std::fabs(degrees) / full, 1.0f);
    if (curve > 0)
        x = std::pow(x, 1.0f / curve);
    return std::copysign(x, degrees);
}

// esi the player's controller, xmm2 the stick's zoom scale: under 1 while zoomed in, and still easing back to 1 after
// the aim is let go, so the aim wanted decides when the aim sensitivities stop
bool Zoomed(const X86Context& ctx)
{
    return G<uint8_t>(ctx.esi + s_ControllerAimWanted) && ctx.xmm[2].f[0] < 1.0f;
}

// The gun sways with the right stick: while it rests, the stick that turns the view as fast as the mouse did
void UpdateSway(X86Context& ctx, float yaw, float pitch)
{
    uint32_t c = ctx.esi;
    if (G<float>(c + s_ControllerStickYaw) != 0 || G<float>(c + s_ControllerStickPitch) != 0)
        return;
    float frame = ctx.xmm[2].f[0] * G<float>(ctx.edi + s_TimerDt); // edi the world, xmm2 the stick's zoom scale
    float curve = G<float>(c + s_ControllerCurve);
    G<float>(c + s_ControllerStickYaw) = Deflection(yaw, frame * G<float>(c + s_ControllerYawSpeed), curve);
    G<float>(c + s_ControllerStickPitch) = Deflection(-pitch, frame * G<float>(c + s_ControllerPitchSpeed), curve);
}

// esi the player's controller. The game adds the stick, clamps the pitch and wraps the yaw after this.
void MouseLook(X86Context& ctx, uint8_t*)
{
    if (input::InputCapture::blocksGame())
        return;
    float yaw = 0.0f;
    float pitch = 0.0f;
    float dx;
    float dy;
    if (input::takeMouse(dx, dy, Zoomed(ctx)))
    {
        yaw -= dx * s_Degrees;
        pitch += dy * s_Degrees;
    }
    if (auto motion = mods::service<blackout::CameraMotion>(blackout::CameraMotionService))
    {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        const auto turn = motion->take(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
        if (!input::InputCapture::blocksGame())
        {
            yaw += turn.Yaw;
            pitch += G<uint8_t>(ctx.esi + s_ControllerInvertY) ? -turn.Pitch : turn.Pitch;
            if (turn.Recenter)
                G<float>(ctx.esi + s_ControllerPitch) = 0.f;
        }
    }
    if (yaw == 0.0f && pitch == 0.0f)
        return;
    yaw = std::remainder(yaw, 360.0f);
    G<float>(ctx.esi + s_ControllerYaw) += yaw;
    G<float>(ctx.esi + s_ControllerPitch) += pitch;
    UpdateSway(ctx, yaw, pitch);
}

// false with the keyboard or mouse used last or the option off: no pull of the view to a target, no shots bent to one
bool AimAssist(X86Context&, uint8_t*)
{
    if (input::keyboardActive())
        return false;
    auto response = mods::service<blackout::ControllerInput>(blackout::ControllerInputService);
    return !response || response->aimAssist();
}

// the look update: xmm3 the stick's yaw speed, xmm0 its pitch speed, before the zoom scale and frame time
void StickLook(X86Context& ctx, uint8_t*)
{
    if (input::keyboardActive())
        return;
    if (auto response = mods::service<blackout::ControllerInput>(blackout::ControllerInputService))
        response->look(ctx.xmm[3].f[0], ctx.xmm[0].f[0], Zoomed(ctx));
}

// the game drops the aim of a weapon whose zoom is 1 each frame (0x1BB143)
static bool CanAim(uint32_t weapon)
{
    uint32_t data = R32(weapon + s_WeaponData);
    return data && G<float>(data + s_DataAimZoom) != 1.0f;
}

constexpr uint32_t s_HoldAimWeapon = 0x18; // esp offset of the weapon at the hook

// ebx the player's controller past the game's toggle aim, scopes and all.
// A toggle on a weapon that cannot aim would stay on and aim the next weapon.
void HoldAim(X86Context& ctx, uint8_t*)
{
    auto aim = controller::readAimTrigger();
    if (!input::keyboardActive() && aim.Zoom >= 0)
    {
        G<uint8_t>(ctx.ebx + s_ControllerAimWanted) = aim.Pressed && CanAim(R32(ctx.esp + s_HoldAimWeapon));
        return;
    }
    bool hold = false;
    if (input::keyboardActive())
    {
        const auto response = mods::service<mods::KeyboardResponse>(mods::KeyboardResponseService);
        hold = !response || response->holdAim();
    }
    else if (auto response = mods::service<blackout::ControllerInput>(blackout::ControllerInputService))
        hold = response->holdAim();
    if (!hold && CanAim(R32(ctx.esp + s_HoldAimWeapon)))
        return;
    G<uint8_t>(ctx.ebx + s_ControllerAimWanted) = G<uint8_t>(ctx.ebx + s_ControllerAimHeld);
}

namespace game
{
}

namespace
{

    constexpr float s_Pad = 6.0f; // around a value's or an arrow's clip, some are a few pixels across
    constexpr size_t s_MaxNodes = 64;
    constexpr const char* s_ButtonLinks[] = { "buttonUp", "buttonDown", "buttonLeft", "buttonRight" };
    constexpr const char* s_ValueLinks[] = { "upPoint", "downPoint", "leftPoint", "rightPoint" };
    constexpr const char* s_FilmPages[] = { "FMVPlayer", "BootSequence", "IntroCredits", "BlackIntroSequence" };

    float number(uint32_t value)
    {
        if (type(value) == flash::s_Integer)
            return float(int32_t(R32(value + flash::s_ValueNumber)));
        if (type(value) == flash::s_Float)
            return G<float>(value + flash::s_ValueNumber);
        return 0.0f;
    }

    // the page while it takes input
    uint32_t page(uint32_t ui)
    {
        bool input = inputTaken(ui) && !R32(ui + s_PageLeaving);
        return input ? flash::level(flash::s_MenuLevel) : 0;
    }

} // namespace

namespace
{
    bool over(X86Context& ctx, uint32_t clip, float x, float y, float pad = 0.0f, float* across = nullptr)
    {
        float box[4];
        if (!isClip(clip) || !game::clipBox(ctx, clip, box))
            return false;
        if (across)
            *across = (x - box[0]) / std::max(box[2] - box[0], 1.0f);
        return x >= box[0] - pad && x <= box[2] + pad && y >= box[1] - pad && y <= box[3] + pad;
    }

    // a button or value that can be reached from the first and the first input on the way there
    struct Node
    {
        uint32_t Object;
        uint32_t Members;
        uint32_t Step;
    };

    bool listed(const Node* list, size_t count, uint32_t object)
    {
        return std::any_of(list, list + count, [object](const Node& n)
        {
            return n.Object == object;
        });
    }

    size_t reach(X86Context& ctx, uint32_t start, const char* const* links, Node* list)
    {
        size_t count = 0;
        list[count++] = { start, members(ctx, start), kNoInput };
        for (size_t i = 0; i < count; i++)
        {
            for (uint32_t d = 0; d < 4; d++)
            {
                uint32_t next = find(list[i].Members, links[d]);
                if (!next || count == s_MaxNodes || listed(list, count, next))
                    continue;
                list[count++] = { next, members(ctx, next), i ? list[i].Step : kInputUp + d };
            }
        }
        return count;
    }

    // the value of a row of values (on, off; the map's levels) under the cursor
    uint32_t valueAt(X86Context& ctx, uint32_t values, float x, float y)
    {
        uint32_t active = member(ctx, values, "mActive");
        if (!active)
            return 0;
        Node nodes[s_MaxNodes];
        size_t count = reach(ctx, active, s_ValueLinks, nodes);
        for (size_t i = 0; i < count; i++)
            if (over(ctx, find(nodes[i].Members, "movieClip"), x, y, s_Pad))
                return nodes[i].Object;
        return 0;
    }

    // the cursor on the stage this tick
    struct Pointer
    {
        float X = 0;
        float Y = 0;
        bool Down = false;
        bool Click = false;
        bool Moved = false;
    };

    // what the cursor is on: the button to focus, then the value to pick in its row or the input to give it
    struct Aim
    {
        uint32_t Button = 0;
        uint32_t Values = 0;
        uint32_t Value = 0;
        uint32_t Then = kNoInput;
    };

    Aim point(X86Context& ctx, const Node* buttons, size_t count, uint32_t map, const Pointer& p)
    {
        float x = p.X;
        float y = p.Y;
        bool click = p.Click;
        bool clips = false;
        for (size_t i = 0; i < count; i++)
        {
            uint32_t button = buttons[i].Object;
            uint32_t clip = find(buttons[i].Members, "movieClip");
            uint32_t options = find(buttons[i].Members, "mChoiceList");
            uint32_t members = flash::members(ctx, options);
            clips |= isClip(clip);
            if (uint32_t value = valueAt(ctx, options, x, y))
                return { button, options, click ? value : 0 };
            if (over(ctx, find(members, "mLeftAnimation"), x, y, s_Pad))
            {
                return { button, 0, 0, click ? kInputLeft : kNoInput };
            }
            if (over(ctx, find(members, "mRightAnimation"), x, y, s_Pad))
            {
                return { button, 0, 0, click ? kInputRight : kNoInput };
            }
            if (over(ctx, find(members, "mMovieClip"), x, y))
                return { button };
            // a row of options has no action of its own, confirm would back out of the page
            if (over(ctx, clip, x, y))
                return { button, 0, 0, click && !options ? kInputConfirm : kNoInput };
        }
        if (uint32_t value = click ? valueAt(ctx, map, x, y) : 0)
            return { buttons[0].Object, map, value };
        // a page of one button with nothing to point at takes a click anywhere
        if (click && !clips)
            return { buttons[0].Object, 0, 0, kInputConfirm };
        return {};
    }

    // the left button held on the focused row's slider: a step toward the cursor
    uint32_t slide(X86Context& ctx, uint32_t row, float x, float y)
    {
        uint32_t slider = members(ctx, find(row, "mChoiceList"));
        uint32_t value = find(slider, "mValue");
        float across;
        float step = number(find(slider, "mChange"));
        if (!value || !(step > 0) || !over(ctx, find(slider, "mMovieClip"), x, y, 0.0f, &across))
            return kNoInput;
        float off = across * 100.0f - number(value);
        if (off >= step / 2)
            return kInputRight;
        if (off <= -step / 2)
            return kInputLeft;
        return kNoInput;
    }

    Aim s_Aim;
    uint32_t s_LoggedPage = 0; // the menu the last log line was for

    // the step from the aimed value's row's active value to the aimed value, none when it is not in reach
    uint32_t valueStep(X86Context& ctx)
    {
        Node values[s_MaxNodes];
        uint32_t active = member(ctx, s_Aim.Values, "mActive");
        size_t n = active ? reach(ctx, active, s_ValueLinks, values) : 0;
        const Node* value = std::find_if(values, values + n, [](const Node& v)
        {
            return v.Object == s_Aim.Value;
        });
        return value != values + n ? value->Step : kNoInput;
    }

    // the input toward the aim: a step of the focus to its button, then its value or input; an aim given or lost ends
    uint32_t applyAim(X86Context& ctx, const Node* buttons, size_t count, uint32_t focus)
    {
        const Node* at = std::find_if(buttons, buttons + count, [](const Node& n)
        {
            return n.Object == s_Aim.Button;
        });
        if (!s_Aim.Button || at == buttons + count)
        {
            s_Aim = {};
            return kNoInput;
        }
        if (s_Aim.Button != focus)
            return at->Step;
        if (s_Aim.Value)
        {
            uint32_t input = valueStep(ctx);
            if (!input)
                s_Aim = {};
            return input;
        }
        uint32_t input = s_Aim.Then;
        s_Aim = {};
        return input;
    }

    // a page's script objects: the page, its MyMenu and the focused button
    struct MenuPage
    {
        const char* Name;
        uint32_t Root;
        uint32_t List;
        uint32_t Focus;
    };

    // the input the cursor gives the page this tick
    uint32_t cursorInput(X86Context& ctx, const MenuPage& page, const Pointer& p)
    {
        Node buttons[s_MaxNodes];
        size_t count = reach(ctx, page.Focus, s_ButtonLinks, buttons);
        if (page.List != s_LoggedPage)
            LOGI("menu cursor: page %s, %zu buttons", page.Name, count);
        s_LoggedPage = page.List;
        // a click's aim holds while the cursor stays on its button
        if (p.Moved || p.Click)
        {
            Aim over = point(ctx, buttons, count, member(ctx, page.Root, "MyMap"), p);
            if (p.Click || over.Button != s_Aim.Button)
                s_Aim = over;
        }
        uint32_t input = applyAim(ctx, buttons, count, page.Focus);
        if (!input && p.Down)
            input = slide(ctx, buttons[0].Members, p.X, p.Y);
        return input;
    }

    bool isMenuPage(const char* name)
    {
        auto film = [name](const char* page)
        {
            return _strnicmp(name, page, std::strlen(page)) == 0;
        };
        return *name && std::none_of(std::begin(s_FilmPages), std::end(s_FilmPages), film);
    }

    // the cursor from the output onto the 640 stage; false until the page has a scale
    bool updateStagePosition(uint32_t ui, Pointer& p)
    {
        uint32_t display = R32(s_Display);
        float sx = G<float>(ui + s_StageScaleX);
        float sy = G<float>(ui + s_StageScaleY);
        if (!display || !(sx > 0) || !(sy > 0))
            return false;
        float inset = G<uint8_t>(display + s_DisplayWidescreen) ? G<float>(s_StageX) : 0.0f;
        p.X = p.X * float(int32_t(R32(display + s_DisplayWidth))) / sx - inset;
        p.Y = p.Y * float(int32_t(R32(display + s_DisplayHeight))) / sy;
        return true;
    }

    void menu(X86Context& ctx, uint32_t ui)
    {
        static bool s_Held;
        static float s_SeenX;
        static float s_SeenY;
        const char* name = static_cast<const char*>(HostPtr(ui + s_PageName));
        bool menu = isMenuPage(name);
        input::setMenu(menu);
        static bool s_PausedScene = false;
        uint32_t game_object = R32(s_Game);
        bool in_level = game_object && R32(game_object + s_GameState) != game_object + s_FrontEnd;
        // Keep the snapshot while navigating pause subpages, release it on resume
        // or when the native state returns to the front end.
        s_PausedScene = in_level && menu && (s_PausedScene || _strnicmp(name, "Pause", 5) == 0);
        d3d::pauseScene(s_PausedScene);
        int wheel = input::takeWheel();
        Pointer p;
        auto surface = mods::service<blackout::MenuSurface>(blackout::MenuSurfaceService);
        bool pointer = menu && !input::capturingKey() && !(surface && surface->ownsPointer()) && input::cursor(p.X, p.Y, p.Down);
        p.Click = p.Down && !s_Held;
        s_Held = p.Down;
        // waiting for a player's Start the game takes the pad that pressed: a click presses A on it
        if (pointer && R32(ui + s_WaitsForStart))
        {
            if (p.Click)
                input::tapConfirm();
            s_Aim = {};
            return;
        }
        uint32_t root = pointer ? page(ui) : 0;
        uint32_t list = member(ctx, root, "MyMenu");
        uint32_t focus = member(ctx, list, "mFocusButton");
        if (!focus || !updateStagePosition(ui, p))
        {
            s_Aim = {};
            return;
        }
        p.Moved = p.X != s_SeenX || p.Y != s_SeenY;
        s_SeenX = p.X;
        s_SeenY = p.Y;
        // the pad or the keys act this tick
        if (R32(ui + s_MenuInput))
        {
            s_Aim = {};
            return;
        }
        uint32_t input = kNoInput;
        if (p.Moved || p.Down || s_Aim.Button)
            input = cursorInput(ctx, { name, root, list, focus }, p);
        if (!input && wheel)
            input = wheel > 0 ? kInputUp : kInputDown;
        if (input)
            W32(ui + s_MenuInput, input);
    }

} // namespace

// ebp the front end, after it took the pad's menu input and before the Flash player runs the page's script
void MenuCursor(X86Context& ctx, uint8_t*)
{
    X86Context saved = ctx;
    menu(ctx, ctx.ebp);
    ctx = saved;
}
