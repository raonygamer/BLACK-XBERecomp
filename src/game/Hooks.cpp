#include <blackout/CameraProjection.hpp>
// Hooks for default.xbe
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

#include "app/app.h"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/MovieCommands.hpp>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "common/Options.hpp"
#include "core/input.h"
#include "d3d/RenderMarkers.hpp"
#include "game/Layout.hpp"
#include "xdk/d3d8.h"
#include "xdk/hle.h"
#include "xdk/layout.h"
#include <blackout/RetailFilmDefinition.hpp>
#include <blackout/RetailGameState.hpp>
#include <blackout/RetailWeaponInstance.hpp>
#include <windows.h>

using namespace kernel;
using namespace layout;
namespace game
{
}

namespace d3d
{
    void viewScale(float xy);
    void nearDepth(float plane);
}

namespace
{

    constexpr uint32_t s_Device = SYM(D3D_Device);
    constexpr uint32_t s_InitDefaultState = 0x271710;

    void writeFloat(uint32_t va, float f)
    {
        std::memcpy(HostPtr(va), &f, 4);
    }

    // what the library's vertical blank interrupt does that the game sees: count, event, callback
    void verticalBlank(X86Context& ctx)
    {
        uint32_t info = mem::AllocSystem(12);
        auto next = std::chrono::steady_clock::now();
        for (;;)
        {
            // the film decoder paces on the count: it stands still through a focus pause
            while (game::FocusPaused)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                next = std::chrono::steady_clock::now();
            }
            next += std::chrono::microseconds(16667);
            std::this_thread::sleep_until(next);
            uint32_t count = R32(s_Device + XDK_CDevice_VBlankCount) + 1;
            W32(s_Device + XDK_CDevice_VBlankCount, count);
            ObjectRef event = FromPointer(s_Device + XDK_CDevice_VBlankEvent);
            SetEvent(*event);
            if (uint32_t callback = R32(s_Device + XDK_CDevice_VBlankCallback))
            {
                W32(info, count);
                W32(info + 4, R32(s_Device + XDK_CDevice_SwapCount));
                W32(info + 8, 0);
                CallGuest(ctx, callback, { info });
            }
            // the game clears the event itself before each wait, which the host object does not see
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ResetEvent(*event);
        }
    }

} // namespace

// the viewport as D3DDevice_SetViewport stores it, for the game's own readers
void StoreViewport(X86Context&, uint8_t*)
{
    std::lock_guard<std::recursive_mutex> lock(d3d::Lock());
    const gpu::Viewport& v = d3d::State().viewport;
    uint32_t p = s_Device + XDK_CDevice_Viewport;
    W32(p, v.x);
    W32(p + 4, v.y);
    W32(p + 8, v.w);
    W32(p + 12, v.h);
    writeFloat(p + 16, v.min_z);
    writeFloat(p + 20, v.max_z);
}

// D3DDevice_GetViewportOffsetAndScale
X86_EXTERN_FUNC(__imp__sub_0026E9C0);
X86_FUNC(sub_0026E9C0)
{
    StoreViewport(ctx, base);
    __imp__sub_0026E9C0(ctx, base);
}

// device fields the library's init sets and the game or its inlined library code reads, then the default states
void AfterCreateDevice(X86Context& ctx, uint8_t* base)
{
    if (ctx.eax)
        return;
    W32(s_Device + XDK_CDevice_VertexShader, SYM(D3D_FvfShader));
    W32(s_Device + XDK_CDevice_AutoDepth, R32(s_Device + XDK_CDevice_Depth));
    writeFloat(s_Device + XDK_CDevice_BackBufferScale, 1.0f);
    writeFloat(s_Device + XDK_CDevice_BackBufferScale + 4, 1.0f);
    W32(s_Device + XDK_CDevice_DisplayFlags, 0x400000 | (app::Widescreen() ? 0x10000 : 0)); // 60 Hz, widescreen
    W32(s_Device + XDK_CDevice_VBlankEvent, 0x00040000);                                    // notification event
    W32(s_Device + XDK_CDevice_VBlankEvent + 4, 1);
    StoreViewport(ctx, base);
    uint32_t ecx = ctx.ecx;
    uint32_t edx = ctx.edx;
    CallGuest(ctx, s_InitDefaultState, {});
    ctx.eax = 0;
    ctx.ecx = ecx;
    ctx.edx = edx;
    static bool s_Started = false;
    if (!s_Started)
        StartHostThread("vertical blank", verticalBlank);
    s_Started = true;
}

// The Flash menus and HUD tick in milliseconds, 33 a call: the real ones, the part of one carried over
void MenuTick(X86Context& ctx, uint8_t*)
{
    const uint32_t session = R32(s_Game);
    const bool gameplay = session && R32(s_World) && R32(session + s_GameState) != session + s_FrontEnd;
    mods::tick(gameplay, GetForegroundWindow() == app::Window(), gameplay ? G<uint8_t>(session + 0x2020C) : -1);
    using clock = std::chrono::steady_clock;
    static clock::time_point s_Last;
    static float s_Carry;
    auto now = clock::now();
    const float elapsed = s_Last == clock::time_point{} ? G<float>(s_GameFrameTime) : std::chrono::duration<float>(now - s_Last).count();
    // Allow a slow frontend frame to catch up, while bounding a resume after suspension.
    const float limit = !gameplay && mods::service(mods::FrontendService) ? .25f : G<float>(s_GameFrameTime);
    s_Carry += std::min(elapsed, limit) * 1000.f;
    s_Last = now;
    ctx.eax = uint32_t(s_Carry);
    s_Carry -= float(ctx.eax);
}

// weapon
constexpr uint32_t s_WeaponOwner = 0xF0;
// player
constexpr uint32_t s_PlayerForward = 0xF0;
constexpr uint32_t s_PlayerEye = 0x100;
static thread_local blackout::Projection s_Projection{};

void FieldOfView(X86Context& ctx, uint8_t*)
{
    auto& fov = ctx.xmm[1].f[0];
    s_Projection = { fov };
    if (auto modifier = mods::service<blackout::CameraProjection>(blackout::CameraProjectionService))
    {
        const auto& weapon = *static_cast<const retail::WeaponInstance*>(HostPtr(ctx.ecx));
        const auto optics = weapon.Optics.address();
        float aimedZoom = optics ? static_cast<const retail::WeaponOptics*>(HostPtr(optics))->Zoom : 1.f;
        modifier->transform(ctx.xmm[0].f[0], aimedZoom, s_Projection);
        fov = s_Projection.FieldOfView;
    }
}

constexpr uint32_t s_CameraFOV = 0x750;
constexpr uint32_t s_CameraTangent = 0x16A0;

static float GameViewShare(float fov)
{
    return fov == s_Projection.FieldOfView ? s_Projection.CullingScale : 1.f;
}

// LOD, draw distance and particle count compares scale with the camera's tangent (ebx camera): they keep the
// game's own view, a wider one drops models and effects in front of the player
void LodTangent(X86Context& ctx, uint8_t*)
{
    G<float>(ctx.ebx + s_CameraTangent) *= GameViewShare(G<float>(ctx.ebx + s_CameraFOV));
}

// The list of the first person models, gun, arms and muzzle mesh: drawn at the viewmodel setting.
// Wider than the game's 70 it shows parts nearer than the near plane, which are kept
X86_EXTERN_FUNC(__imp__sub_00176F60);
X86_FUNC(sub_00176F60)
{
    uint32_t first = R32(s_Display) + s_DisplayDrawLists;
    uint32_t index = ctx.esi >= first && (ctx.esi - first) % s_DrawListSize == 0 ? (ctx.esi - first) / s_DrawListSize : UINT32_MAX;
    static thread_local uint32_t s_CurrentList = UINT32_MAX;
    uint32_t previous_list = s_CurrentList;
    s_CurrentList = index;
    d3d::drawList(index);
    bool list = index == s_GunDrawList;
    bool scale = list && s_Projection.ModelScale != 1;
    bool keep_near = list && s_Projection.ModelNearPlane > 0;
    if (scale)
        d3d::viewScale(s_Projection.ModelScale);
    if (keep_near)
        d3d::nearDepth(s_Projection.ModelNearPlane);
    __imp__sub_00176F60(ctx, base);
    if (scale)
        d3d::viewScale(1);
    if (keep_near)
        d3d::nearDepth(0);
    s_CurrentList = previous_list;
    d3d::drawList(previous_list);
}

static uint32_t Player()
{
    return R32(s_World) + s_WorldPlayer;
}

// What sits on the gun follows its picture: across the player's view a point or an axis grows by the same share,
// its depth stays
static void OnGun(uint32_t at, bool point)
{
    float* v = &G<float>(at);
    const float* forward = &G<float>(Player() + s_PlayerForward);
    const float* eye = &G<float>(Player() + s_PlayerEye);
    float d[3];
    float depth = 0;
    for (int i = 0; i < 3; i++)
    {
        d[i] = v[i] - (point ? eye[i] : 0);
        depth += d[i] * forward[i];
    }
    for (int i = 0; i < 3; i++) v[i] += (s_Projection.ModelScale - 1) * (d[i] - forward[i] * depth);
}

constexpr uint32_t s_MatrixPosition = 48; // the last of a matrix's four rows

// A locator's matrix moved onto the gun's picture, as a copy: the game's own stays where bullets start
static uint32_t Follow(uint32_t matrix, uint32_t owner, bool axes)
{
    if (s_Projection.ModelScale == 1 || matrix == 0x5655C0 || owner != Player())
        return matrix;
    static uint32_t s_Copy = mem::AllocSystem(64, 16);
    std::memcpy(HostPtr(s_Copy), HostPtr(matrix), 64);
    for (uint32_t row = axes ? 0 : s_MatrixPosition; row < 64; row += 16) OnGun(s_Copy + row, row == s_MatrixPosition);
    return s_Copy;
}

constexpr uint32_t s_EffectOwner = 0x44;

// the muzzle flash sprite, drawn with the matrix
void FlashSprite(X86Context& ctx, uint8_t*)
{
    ctx.eax = Follow(ctx.eax, Player(), true);
}
// effects that follow a locator of their owner (edi)
void GunEffect(X86Context& ctx, uint8_t*)
{
    ctx.eax = Follow(ctx.eax, ctx.edi, false);
}
// effects that start at one
void GunEffectStart(X86Context& ctx, uint8_t*)
{
    ctx.edx = Follow(ctx.edx, R32(ctx.ebx + s_EffectOwner), false);
}

// bullet and its shot
constexpr uint32_t s_BulletShot = 0x70;
constexpr uint32_t s_ShotWeapon = 4;

// esi a bullet that missed, eax where its tracer starts
void TracerStart(X86Context& ctx, uint8_t*)
{
    uint32_t shot = R32(ctx.esi + s_BulletShot);
    uint32_t weapon = shot ? R32(shot + s_ShotWeapon) : 0;
    if (s_Projection.ModelScale == 1 || !weapon || R32(weapon + s_WeaponOwner) != Player())
        return;
    static uint32_t s_Copy = mem::AllocSystem(16, 16);
    std::memcpy(HostPtr(s_Copy), HostPtr(ctx.eax), 16);
    ctx.eax = s_Copy;
    OnGun(s_Copy, true);
}

constexpr uint32_t s_FromTracerA = 0x1DBAAB; // return addresses of the two tracers
constexpr uint32_t s_FromTracerB = 0x1DC4D4;

// The player's muzzle matrix: moved for the two tracers that start from it
X86_EXTERN_FUNC(__imp__sub_001D2860);
X86_FUNC(sub_001D2860)
{
    uint32_t from = R32(ctx.esp);
    uint32_t out = R32(ctx.esp + 4);
    __imp__sub_001D2860(ctx, base);
    if (s_Projection.ModelScale != 1 && (from == s_FromTracerA || from == s_FromTracerB))
        OnGun(out + s_MatrixPosition, true);
}

constexpr uint32_t s_ViewportFOV = 0x6C; // a copy of the camera's

// eax the viewport, xmm1 one over its view window width: particle fades scale with it. A wide view ends the
// fade in before the 0.08 near plane and smoke, fire and trails go
void ParticleView(X86Context& ctx, uint8_t*)
{
    ctx.xmm[1].f[0] /= GameViewShare(G<float>(ctx.eax + s_ViewportFOV));
}

// The next guest instruction takes &frontend.Player from EBP. Queue the
// request on that exact player so its tick owns stop, teardown and callbacks.
void SkipVideo(X86Context& ctx, uint8_t*)
{
    auto commands = mods::service<blackout::MovieCommands>(blackout::MovieCommandsService);
    const bool pressed = commands && commands->skipPressed();
    auto& frontend = *static_cast<retail::FilmFrontend*>(HostPtr(ctx.ebp));
    auto& player = frontend.Player;
    auto film = frontend.FilmIndex;
    bool background = retail::FilmDefinition::background(static_cast<const retail::FilmDefinition*>(HostPtr(retail::FilmDefinition::Table.address())), film);
    if (pressed)
        LOGI("film %u: press in state %X, flags %X", film, player.State, player.Flags);
    if (player.Movie && player.State >= 4 && player.State <= player.Playing)
    {
        auto& movie = *static_cast<retail::FilmMovie*>(HostPtr(player.Movie.address()));
        movie.FrameLength = G<float>(s_GameFrameTime);
        movie.ClockStep = G<retail::Game>(R32(retail::Game::Current.address())).ClockStep;
    }
    if (background || player.State < 2 || player.State > player.Playing)
        return;
    auto presentation = mods::service<mods::MoviePresentation>(mods::MoviePresentationService);
    if (pressed || (presentation && presentation->skip(player.Name, sizeof(player.Name))))
        player.StopRequested = 1;
}
