// 2D is drawn 640x480 and shown as wide as the output. The game narrows its Flash menus itself; what its own 2D
// layer draws gets x' = x * narrow + anchor * spare width: HUD parts by their component's anchor, the rest 4:3 in
// the middle.
#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

#include "app/app.h"
#include "common/Aspect.hpp"
#include "common/Options.hpp"
#include "d3d/RenderMarkers.hpp"
#include "game/Layout.hpp"
#include "xdk/d3d8.h"
#include "xdk/hle.h"
#include <blackout/RetailFilmDefinition.hpp>
#include <blackout/RetailGameState.hpp>

using namespace kernel;
using namespace layout;

namespace
{

    constexpr uint32_t s_Anchors = 0x2AD968; // x, y share of the safe area per anchor id
    constexpr uint32_t s_AnchorSize = 8;
    constexpr uint32_t s_Taller = 0x2AD9BC; // frame height the game gives the middle anchors on a widescreen
    // return addresses
    constexpr uint32_t s_FromHUD = 0x13C02F;
    constexpr uint32_t s_FromFlash = 0x121E82;
    constexpr uint32_t s_FlashEnd = 0x121EE0;
    constexpr uint32_t s_FromHost = 0xFFFFFFF0;
    constexpr uint32_t s_TitleFade = 0xD71A0; // draw callback of the level title card's full screen rectangle
    constexpr float s_Off = -1;
    constexpr float s_Centre = 0.5f;

    float s_Anchor = s_Off;
    float s_Width = 640;
    float s_Height = 480;
    bool s_TitleCover = false;
    uint32_t s_HUD = 0; // the player's HUD while its list draws
    float s_Inset = 0;  // 640x480 pixels a sprite's uv is pulled in by at each edge

    // The game takes the screen's shape once at boot: its flag, the view and the Flash stage follow the output.
    // View width: the game's 1 on 4:3 and 1.2 on 16:9, past that the 16:9 height of view is kept
    void followOutput()
    {
        uint32_t display = R32(s_Display);
        uint32_t ui = R32(s_UI);
        if (!display)
            return;
        float k = game::narrow();
        G<uint8_t>(display + s_DisplayWidescreen) = game::wide();
        G<float>(display + s_DisplayViewWidth) = std::max(0.4f + 0.6f / k, 0.9f / k);
        G<float>(display + s_DisplayAspect) = game::aspect();
        G<float>(s_StageX) = 320 * (1 / k - 1);
        if (ui)
            G<float>(ui + s_StageScaleX) = float(int32_t(R32(display + s_DisplayWidth))) / 640 * k;
    }

    // An emitter's points, eax: x, y pairs, each drawn at itself plus the offset at [esp+4]. Moved for the call, not
    // in the vertex buffer: strips are joined there with copies of vertices. Centred, a point on a screen side stays
    template <typename F>
    void emit(X86Context& ctx, uint8_t* base, uint32_t count, F emit)
    {
        if (s_Anchor < 0)
            return emit(ctx, base);
        static std::vector<float> s_Saved;
        uint32_t points = ctx.eax;
        float offset = G<float>(R32(ctx.esp + 4));
        s_Saved.resize(count);
        for (uint32_t i = 0; i < count; i++)
        {
            float& x = G<float>(points + i * 8);
            float at = (s_Saved[i] = x) + offset;
            if (s_Anchor == s_Centre && (at <= 0 || at >= s_Width))
                continue;
            x = at * game::narrow() + s_Anchor * s_Width * (1 - game::narrow()) - offset;
        }
        emit(ctx, base);
        for (uint32_t i = 0; i < count; i++) G<float>(points + i * 8) = s_Saved[i];
    }

    // Upscaled, a sprite's outer pixels sample up to half a texel past its edge texels and the filter blends in what lies
    // next to it in the HUD texture (thin lines); its uv is pulled in to where 480p samples
    float pullIn(float from, float to, float length)
    {
        if (length <= 0)
            return from;
        return from + (to - from) / length * s_Inset;
    }

    // corner b's u and v lie across the quad from corner a's
    void insetQuads(const float* xy, float* uv, uint32_t quads)
    {
        for (uint32_t q = 0; q < quads; q++, xy += 4, uv += 4)
        {
            float w = std::fabs(xy[2] - xy[0]);
            float h = std::fabs(xy[3] - xy[1]);
            float u = uv[0];
            float v = uv[1];
            uv[0] = pullIn(u, uv[2], w);
            uv[1] = pullIn(v, uv[3], h);
            uv[2] = pullIn(uv[2], u, w);
            uv[3] = pullIn(uv[3], v, h);
        }
    }

    // the point of a 4 point strip sharing point i's other coordinate, -1 if none
    int partner(const float* uv, int i, int axis)
    {
        int other = 1 - axis;
        for (int j = 0; j < 4; j++)
        {
            bool shares = uv[j * 2 + other] == uv[i * 2 + other];
            if (shares && uv[j * 2 + axis] != uv[i * 2 + axis])
                return j;
        }
        return -1;
    }

    // a rotated sprite: each point's u moves toward the point sharing its v, and v toward the one sharing its u
    void insetStrip(const float* xy, float* uv)
    {
        float in[8];
        std::copy(uv, uv + 8, in);
        for (int i = 0; i < 4; i++)
        {
            for (int axis = 0; axis < 2; axis++)
            {
                int j = partner(in, i, axis);
                if (j < 0)
                    continue;
                float length = std::hypot(xy[j * 2] - xy[i * 2], xy[j * 2 + 1] - xy[i * 2 + 1]);
                uv[i * 2 + axis] = pullIn(in[i * 2 + axis], in[j * 2 + axis], length);
            }
        }
    }

    // An emitter's uv pairs at [esp+0xC], put back after the call: the game's own tables hold them
    struct SavedUv
    {
        float* UV;
        std::vector<float> Saved;
        SavedUv(X86Context& ctx, uint32_t pairs) :
            UV(&G<float>(R32(ctx.esp + 0xC))),
            Saved(UV, UV + pairs * 2)
        {
        }
        ~SavedUv()
        {
            std::copy(Saved.begin(), Saved.end(), UV);
        }
    };

} // namespace

// textured quads and solid quads, two corners each
X86_EXTERN_FUNC(__imp__sub_000D6C00);

namespace
{

    enum class Film
    {
        None,
        Shown,
        Logos,
        Menu
    };
    Film s_Film = Film::None;

    Film currentFilm()
    {
        auto game = R32(retail::Game::Current.address());
        if (!game)
            return Film::Shown;
        auto film = G<retail::Game>(game).Frontend.FilmIndex;
        if (retail::FilmDefinition::background(static_cast<const retail::FilmDefinition*>(HostPtr(retail::FilmDefinition::Table.address())), film))
            return Film::Menu;
        return film == retail::FilmDefinition::Logo ? Film::Logos : Film::Shown;
    }

    // corners are x, y pairs: x (axis 0) or y (axis 1) scaled about the middle
    void scaleQuad(float* q, int axis, float scale)
    {
        float middle = (q[axis] + q[axis + 2]) / 2;
        q[axis] = middle + (q[axis] - middle) * scale;
        q[axis + 2] = middle + (q[axis + 2] - middle) * scale;
    }

} // namespace

// The film quad covers the frame, shown as wide as the output. A menu's film stays stretched, no wider than 16:9.
// Filled, a film is made taller about the middle so it fills the screen, top and bottom cut; else narrowed to 4:3.
// The EA intro is always 4:3: filling cuts its text
bool DrawHudGlyphs(X86Context& ctx);
X86_FUNC(sub_000D6C00)
{
    if (DrawHudGlyphs(ctx))
        return;
    uint32_t quads = R32(ctx.esp + 8);
    if (s_Film == Film::None && s_Inset > 0)
    {
        SavedUv uv(ctx, quads * 2);
        insetQuads(&G<float>(ctx.eax), uv.UV, quads);
        return emit(ctx, base, quads * 2, __imp__sub_000D6C00);
    }
    if (s_Film == Film::None || !game::wide())
        return emit(ctx, base, quads * 2, __imp__sub_000D6C00);
    float* q = &G<float>(ctx.eax);
    float saved[4] = { q[0], q[1], q[2], q[3] };
    if (s_Film == Film::Menu)
        scaleQuad(q, 0, std::min(1.0f, 16.0f / 9.0f / game::aspect()));
    else
    {
        float horizontal = game::narrow();
        float vertical = 1.f;
        if (s_Film == Film::Shown)
            if (auto presentation = mods::service<mods::MoviePresentation>(mods::MoviePresentationService))
                horizontal = presentation->frameScale(horizontal, vertical);
        scaleQuad(q, 0, horizontal);
        if (vertical != 1.f)
            scaleQuad(q, 1, vertical);
    }
    __imp__sub_000D6C00(ctx, base);
    std::copy(saved, saved + 4, q);
}
X86_EXTERN_FUNC(__imp__sub_001217C0);
X86_FUNC(sub_001217C0)
{
    s_Film = currentFilm();
    __imp__sub_001217C0(ctx, base);
    s_Film = Film::None;
}
X86_EXTERN_FUNC(__imp__sub_000D6AA0);
X86_FUNC(sub_000D6AA0)
{
    emit(ctx, base, R32(ctx.esp + 8) * 2, __imp__sub_000D6AA0);
}
// textured strip
X86_EXTERN_FUNC(__imp__sub_000D6850);
X86_FUNC(sub_000D6850)
{
    uint32_t points = R32(ctx.esp + 8);
    if (points != 4 || s_Inset <= 0)
        return emit(ctx, base, points, __imp__sub_000D6850);
    SavedUv uv(ctx, points);
    insetStrip(&G<float>(ctx.eax), uv.UV);
    emit(ctx, base, points, __imp__sub_000D6850);
}

// Begin. Left alone: the Flash player's, the host's, a smaller target's
X86_EXTERN_FUNC(__imp__sub_000D99A0);
X86_FUNC(sub_000D99A0)
{
    uint32_t from = R32(ctx.esp);
    uint32_t display = R32(s_Display);
    followOutput();
    __imp__sub_000D99A0(ctx, base);
    if (from == s_FromFlash || from == s_FromHost)
        d3d::hud(true);
    if (from == s_FromFlash)
        d3d::flashOverlay(true);
    std::lock_guard<std::recursive_mutex> lock(d3d::Lock());
    uint32_t width = d3d::State().viewport.w;
    bool screen = display && width == R32(display) && from != s_FromFlash && from != s_FromHost;
    s_Anchor = screen && game::wide() ? s_Centre : s_Off;
    s_Width = float(width);
    s_Height = float(d3d::State().viewport.h);
    bool native = from != s_FromFlash && from != s_FromHost;
    s_Inset = native ? std::max(0.0f, 0.5f - 0.5f / app::RenderScale(480)) : 0;
}

// End
X86_EXTERN_FUNC(__imp__sub_000D3740);
X86_FUNC(sub_000D3740)
{
    const auto caller = R32(ctx.esp);
    s_Anchor = s_Off;
    s_Inset = 0;
    __imp__sub_000D3740(ctx, base);
    // The movie background also resets the 2D state inside the frontend draw.
    if (caller == s_FlashEnd)
        d3d::flashOverlay(false);
    if (caller == s_FlashEnd || caller == s_FromHost)
        d3d::hud(false);
}

// HUD and its components
constexpr uint32_t s_HUDList = 0x40;
constexpr uint32_t s_HUDComponents = 0xA0;
constexpr uint32_t s_ComponentFrame = 4;
constexpr uint32_t s_ComponentNext = 8;
constexpr uint32_t s_ComponentAnchor = 0x10;
// list item and its frame
constexpr uint32_t s_ItemFrame = 0x40;
constexpr uint32_t s_ItemCallback = 0x44;
constexpr uint32_t s_FrameHeight = 0xC;

// List draw, ecx the list
X86_EXTERN_FUNC(__imp__sub_000DA4B0);
X86_FUNC(sub_000DA4B0)
{
    bool hud = R32(ctx.esp) == s_FromHUD;
    s_HUD = hud ? ctx.ecx - s_HUDList : 0;
    if (hud)
    {
        s_TitleCover = false;
        d3d::hud(true);
    }
    __imp__sub_000DA4B0(ctx, base);
    if (hud)
    {
        using clock = std::chrono::steady_clock;
        game::PlayerHUDUntil = s_TitleCover ? clock::time_point{} : clock::now() + std::chrono::milliseconds(200);
        d3d::hud(false);
    }
    s_HUD = 0;
}

// A list's item before it draws, ebx. Hidden, the HUD draws only the title card's fade: false skips the callback
bool HudItem(X86Context& ctx, uint8_t*)
{
    if (s_HUD && game::HideHUD && R32(ctx.ebx + s_ItemCallback) != s_TitleFade)
        return false;
    if (s_HUD && R32(ctx.ebx + s_ItemCallback) == s_TitleFade)
    {
        // First callback argument is the resolved rectangle followed by its colour.
        uint32_t rect = R32(ctx.esp);
        if (G<float>(rect + 8) >= 0.9f * s_Width && G<float>(rect + 12) >= 0.9f * s_Height &&
            G<float>(rect + 28) > 0.5f)
            s_TitleCover = true;
    }
    uint32_t frame = R32(ctx.ebx + s_ItemFrame);
    float anchor = s_Centre;
    for (uint32_t c = s_HUD ? R32(s_HUD + s_HUDComponents) : 0; c; c = R32(c + s_ComponentNext))
    {
        if (R32(c + s_ComponentFrame) != frame)
            continue;
        anchor = G<float>(s_Anchors + R32(c + s_ComponentAnchor) * s_AnchorSize);
        if (float& height = G<float>(frame + s_FrameHeight); height == G<float>(s_Taller))
            height = 1;
    }
    if (s_Anchor != s_Off)
        s_Anchor = anchor;
    return true;
}
