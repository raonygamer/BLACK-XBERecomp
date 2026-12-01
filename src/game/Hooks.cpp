#include <blackout/CameraProjection.hpp>
// Hooks for default.xbe
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

#include "app/app.h"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/MovieCommands.hpp>
#include <blackout/WeaponEvents.hpp>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "common/MouseKeyboard.hpp"
#include "common/Options.hpp"
#include "core/input.h"
#include "d3d/RenderMarkers.hpp"
#include "game/Layout.hpp"
#include "game/WeaponDischarge.hpp"
#include "game/layouts/FilmDefinition.hpp"
#include "game/layouts/GameState.hpp"
#include "xdk/d3d8.h"
#include "xdk/hle.h"
#include "xdk/layout.h"
#include <optional>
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

constexpr uint32_t s_FrameCount = 0x2F4368;

// seconds the last frame took, the frame time the game was made for at most
static float FrameTime()
{
    using clock = std::chrono::steady_clock;
    static clock::time_point s_Last;
    static uint32_t s_Frame;
    static float s_Dt = G<float>(s_GameFrameTime);
    if (uint32_t f = R32(s_FrameCount); f != s_Frame)
    {
        auto now = clock::now();
        s_Dt = std::min(std::chrono::duration<float>(now - s_Last).count(), G<float>(s_GameFrameTime));
        s_Frame = f;
        s_Last = now;
    }
    return s_Dt;
}

// The game's timers step one fixed frame time a frame: they step the real one, so any frame rate plays at speed
X86_EXTERN_FUNC(__imp__sub_000BE3F0);
X86_FUNC(sub_000BE3F0)
{
    uint32_t t = ctx.ecx;
    auto steps = [t]
    {
        double parts = double(R32(t + s_TimerPartSteps)) / std::max(R32(t + s_TimerDivisor), 1u);
        return R32(t + s_TimerWholeSteps) + parts;
    };
    double before = steps();
    float time = G<float>(t + s_TimerTime);
    __imp__sub_000BE3F0(ctx, base);
    float dt = FrameTime();
    G<float>(t + s_TimerDt) = dt / std::max(R32(t + s_TimerDivisor), 1u);
    G<float>(t + s_TimerTime) = time + float((steps() - before) * dt);
}

// frame throttle: sleeps that gave the console's one CPU to the loader
X86_FUNC(sub_001F9130)
{
    Return(ctx, ctx.eax, 1);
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

// what a step made once a frame at 30 becomes over the real frame: factor to the power of this
static float FrameShare()
{
    return FrameTime() / G<float>(s_GameFrameTime);
}

// weapon
constexpr uint32_t s_WeaponOwner = 0xF0;
// player
constexpr uint32_t s_PlayerForward = 0xF0;
constexpr uint32_t s_PlayerEye = 0x100;
constexpr uint32_t s_PlayerWeapon = 0x29C;
constexpr uint32_t s_PlayerZoom = 0x2A4;
constexpr uint32_t s_PlayerFireRequest = 0x32C;

// The zoom of the aim grows or shrinks by a fixed share a frame
void ZoomStep(X86Context& ctx, uint8_t*)
{
    uint32_t weapon = ctx.ecx;
    const auto& instance = *static_cast<const retail::WeaponInstance*>(HostPtr(weapon));
    uint32_t owner = instance.Owner;
    float old = G<float>(owner + s_PlayerZoom);
    float& next = ctx.xmm[0].f[0];
    if (old <= 0)
        return;
    bool aiming = instance.Aiming;
    if (next != old)
    {
        next = !aiming && old > 1
                   ? 1 + (old - 1) * std::pow((next - 1) / (old - 1), FrameShare())
                   : old * std::pow(next / old, FrameShare());
    }
    if (owner != R32(s_World) + s_WorldPlayer || R32(owner + s_PlayerWeapon) != weapon)
        return;
    if (auto events = mods::service<blackout::WeaponEvents>(blackout::WeaponEventsService))
        events->zoom(weapon, old, next, FrameShare(), input::keyboardActive());
}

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

// recoil dies away by a factor a frame
void RecoilDecay(X86Context& ctx, uint8_t*)
{
    ctx.xmm[0].f[0] = std::pow(ctx.xmm[0].f[0], FrameShare());
}

constexpr uint32_t s_DataSwayShares = 0x104;

// The gun trails the stick by two shares a frame, read from the weapon's data: scaled for the four blends
static uint32_t s_Sway;
static float s_SwayShare[2];
void SwayBegin(X86Context& ctx, uint8_t*)
{
    s_Sway = ctx.eax + s_DataSwayShares;
    for (int i = 0; i < 2; i++)
    {
        float& k = G<float>(s_Sway + i * 4);
        s_SwayShare[i] = k;
        k = 1 - std::pow(1 - k, FrameShare());
    }
}
void SwayEnd(X86Context&, uint8_t*)
{
    if (!s_Sway)
        return;
    for (int i = 0; i < 2; i++) G<float>(s_Sway + i * 4) = s_SwayShare[i];
    s_Sway = 0;
}

// The player's move speed eases to the stick's by at most a fixed step a frame: the step of a frame at 30
void MoveEase(X86Context& ctx, uint8_t*)
{
    ctx.xmm[1].f[0] *= FrameShare();
}

static float Dt()
{
    return G<float>(R32(s_World) + s_TimerDt);
}

// A wait set and tested once a frame lasts whole frames of the game's frame time: as many at any frame rate.
// rest is added, what the last wait ran over by
static float WholeFrames(float wait, float rest)
{
    float step = G<float>(s_GameFrameTime) / std::max(R32(R32(s_World) + s_TimerDivisor), 1u);
    if (!(Dt() < step))
        return wait;
    int frames = 0;
    for (float left = wait; left > 0 && frames < 4096; left -= step) frames++;
    return std::max(frames, 1) * step + rest;
}

static bool s_IdleEarly;

// weapon
constexpr uint32_t s_WeaponState = 0xD8;

// the wait between a weapon's shots. The frame of a first shot is part of it: the fire clip runs that frame too
// and holds its next shot where the wait ends
X86_EXTERN_FUNC(__imp__sub_001EEFD0);
X86_FUNC(sub_001EEFD0)
{
    uint32_t weapon = R32(ctx.esp + 4);
    auto& instance = *static_cast<retail::WeaponInstance*>(HostPtr(weapon));
    float& wait = instance.Wait;
    float rest = wait;
    float dt = Dt();
    const uint32_t player = Player();
    auto events = mods::service<blackout::WeaponEvents>(blackout::WeaponEventsService);
    std::optional<game::WeaponDischarge> discharge;
    if (events && instance.Owner == player && R32(player + s_PlayerWeapon) == weapon)
        discharge.emplace(instance);
    __imp__sub_001EEFD0(ctx, base);
    if (discharge && discharge->occurred(instance))
        events->shot(weapon, wait);
    uint32_t me = instance.Owner;
    if (me == Player())
    {
        if (instance.State != 1 || wait != rest)
            s_IdleEarly = false;
        else if (s_IdleEarly)
            W32(me + s_PlayerFireRequest, 0); // the fire request is spent, as on the console
    }
    if (wait == rest)
        return;
    wait = WholeFrames(wait, rest <= 0 && rest > -dt ? rest : -dt);
}

// animation controller
constexpr uint32_t s_AnimOwner = 0;
constexpr uint32_t s_AnimClip = 0x54;
constexpr uint32_t s_AnimName = 0x5C;
constexpr uint32_t s_AnimFrom = 0x90;
// animation clip
constexpr uint32_t s_AnimClipHash = 0x18;
constexpr uint32_t s_AnimClipFades = 0x88;
constexpr uint32_t s_FadeSize = 0x28;
constexpr uint32_t s_AnimClipFadeSlot = 0x1C8; // the current fade
constexpr uint32_t s_FireLoopHash = 0x6D9D2AC0;

static bool IsFireClip(const std::string& name)
{
    static const char* s_Fire[] = { "S_100", "S_110", "S_114", "S_130", "S_170", "S_176" };
    bool fired = false;
    for (auto f : s_Fire) fired |= name.size() >= 5 && name.compare(name.size() - 5, 5, f) == 0;
    return fired;
}

// A fire clip that ends before the wait does hands over to the idle early: the request would start it again.
// An idle fading in over a looping fire clip holds it still instead of running it into its next shot
X86_EXTERN_FUNC(__imp__sub_0017B130);
X86_FUNC(sub_0017B130)
{
    uint32_t ac = R32(ctx.esp + 4);
    uint32_t from = R32(ac + s_AnimFrom);
    uint32_t clip = R32(ac + s_AnimClip);
    if (R32(ac + s_AnimOwner) != Player() || !clip)
        return __imp__sub_0017B130(ctx, base);
    int16_t slot = G<int16_t>(clip + s_AnimClipFadeSlot);
    uint32_t fade = clip + s_AnimClipFades + slot * s_FadeSize;
    __imp__sub_0017B130(ctx, base);
    if (G<int16_t>(clip + s_AnimClipFadeSlot) == slot || FrameShare() >= 1)
        return;
    uint32_t weapon = R32(R32(ac + s_AnimOwner) + s_PlayerWeapon);
    if (weapon && R32(weapon + s_WeaponState) == 1)
    {
        if (!IsFireClip(ReadCString(ac + s_AnimName, 13)))
            s_IdleEarly = true;
    }
    // from +0x10 3 and its hash: the looping fire clip
    bool fire = from && R32(from + 0x10) == 3 && R32(from + s_AnimClipHash) == s_FireLoopHash;
    if (fire && G<uint16_t>(fade + 0x24))
        W32(fade + 0x18, 2);
}

// how long a shot holds an enemy's gun sound: past the wait
X86_EXTERN_FUNC(__imp__sub_0013FC20);
X86_FUNC(sub_0013FC20)
{
    float& hold = G<float>(ctx.esp + 8);
    hold = WholeFrames(hold, Dt());
    __imp__sub_0013FC20(ctx, base);
}

// physics [kPhysics]: +0 the solver
constexpr uint32_t s_Physics = 0x2D45F4;
constexpr uint32_t s_SolverWorld = 0x18;
// physics world
constexpr uint32_t s_PhysicsBodyEnd = 0x270;
constexpr uint32_t s_PhysicsBodies = 0x29C;
constexpr uint32_t s_PhysicsGravity = 0x360;
constexpr uint32_t s_PhysicsGravityStep = 0x370; // gravity a step squared
constexpr uint32_t s_PhysicsStep = 0x380;
constexpr uint32_t s_PhysicsRate = 0x384;
constexpr uint32_t s_PhysicsRestLimit = 0x390;
// body
constexpr uint32_t s_BodyNext = 0x2C;
constexpr uint32_t s_BodyImpulse = 0x90;

// bodies stepped by the old step move by the new one
static void ScaleBodies(uint32_t world, float by)
{
    static const uint32_t s_Move[] = { 0x20, 0x24, 0x28, 0x30, 0x34, 0x38, 0xA0, 0xA4, 0xA8 };
    uint32_t body = R32(world + s_PhysicsBodies);
    for (int left = 4096; body && body != world + s_PhysicsBodyEnd && left; left--, body = R32(body + s_BodyNext))
    {
        for (uint32_t at : s_Move) G<float>(body + at) *= by;
        // gravity a step squared, an impulse on top of it a step
        for (int i = 0; i < 12; i += 4)
        {
            float g = G<float>(world + s_PhysicsGravityStep + i);
            float& impulse = G<float>(body + s_BodyImpulse + i);
            impulse = (impulse - g) * by + g * by * by;
        }
        G<float>(body + 0x9C) *= by * by;
    }
}

// The physics world steps once a frame by the frame time of the level's start and bodies hold their move a step:
// both follow the real frame time, before the characters write theirs
static bool s_RestTick;
void PhysicsTime(X86Context&, uint8_t*)
{
    uint32_t physics = R32(s_Physics);
    uint32_t solver = physics ? R32(physics) : 0;
    uint32_t world = solver ? R32(solver + s_SolverWorld) : 0;
    float dt = FrameTime();
    float share = FrameShare();
    if (!world || !(dt > 0))
        return;
    float& step = G<float>(world + s_PhysicsStep);
    if (step > 0 && step != dt)
        ScaleBodies(world, dt / step);
    step = dt;
    G<float>(world + s_PhysicsRate) = 1 / dt;
    for (int i = 0; i < 16; i += 4)
    {
        G<float>(world + s_PhysicsGravityStep + i) = G<float>(world + s_PhysicsGravity + i) * dt * dt;
    }
    // a body rests once its move a step stays under a limit for a count of steps: the limit shrinks with the
    // step, the count runs at the game's frame rate
    static float s_Limit;
    static float s_Written;
    static float s_Ticks;
    float& now = G<float>(world + s_PhysicsRestLimit);
    if (now != s_Written)
        s_Limit = now;
    now = s_Written = s_Limit * share * share;
    s_Ticks += share;
    s_RestTick = s_Ticks >= 1;
    if (s_RestTick)
        s_Ticks -= 1;
}
bool BodyRestTick(X86Context&, uint8_t*)
{
    return s_RestTick;
}

// a body's damping is a factor a step, its top speed a move a step
void BodyDamping(X86Context& ctx, uint8_t*)
{
    for (int i = 0; i < 2; i++)
        if (float& keep = ctx.xmm[i].f[0]; keep > 0)
            keep = std::pow(keep, FrameShare());
}
void BodyTopSpeed(X86Context& ctx, uint8_t*)
{
    ctx.xmm[1].f[0] *= FrameShare();
}

// a joint lets its bodies turn apart by at most a set angle a step
void JointTurnCap(X86Context& ctx, uint8_t*)
{
    ctx.xmm[0].f[0] *= FrameShare();
}
void JointTurnCapNext(X86Context& ctx, uint8_t*)
{
    ctx.xmm[6].f[0] *= FrameShare();
}

// contacts are searched this far ahead at least: twice the fall of a step at the game's frame rate
void ContactReach(X86Context& ctx, uint8_t*)
{
    ctx.xmm[1].f[0] = 1 / G<float>(s_GameFrameTime);
}

// a ragdoll brakes for a wall within 8 frames of its speed: frames of the game's frame rate
void RagdollLookAhead(X86Context& ctx, uint8_t*)
{
    if (float share = FrameShare(); share > 0)
        ctx.xmm[0].f[0] /= share;
}

// A joint's error, its anchors apart or a turn past its limit or lock, is put right within one step and that push
// stays on as speed: put right within a frame of the game's frame rate instead.
// xmm1 the gap of the anchors after the step, xmm2 the part of it the bodies' own motion makes
void JointAnchorGap(X86Context& ctx, uint8_t*)
{
    float share = FrameShare();
    for (int i = 0; i < 4; i++)
    {
        float motion = ctx.xmm[2].f[i];
        ctx.xmm[1].f[i] = motion + (ctx.xmm[1].f[i] - motion) * share;
    }
}

// the turn a step may make on each of three axes, from [esp+0x60] to [esp+0x80]: a lock, or a limit already
// passed, asks for a turn back
constexpr uint32_t s_JointTurnLow = 0x60;
constexpr uint32_t s_JointTurnHigh = 0x80;
void JointTurnBack(X86Context& ctx, uint8_t*)
{
    float share = FrameShare();
    for (uint32_t axis = 0; axis < 12; axis += 4)
    {
        float& low = G<float>(ctx.esp + s_JointTurnLow + axis);
        float& high = G<float>(ctx.esp + s_JointTurnHigh + axis);
        bool locked = low == high;
        if (locked || high < 0)
            high *= share;
        if (locked || low > 0)
            low *= share;
    }
}

constexpr uint32_t s_ShardAngle = 0xF4;

// Glass shards (0x1690D0, 0x110 bytes each) move, turn and count down once a frame of the game's frame rate
static bool s_ShardTick;
X86_EXTERN_FUNC(__imp__sub_001690D0);
X86_FUNC(sub_001690D0)
{
    static float s_Ticks;
    s_Ticks += FrameShare();
    s_ShardTick = s_Ticks >= 1;
    if (s_ShardTick)
        s_Ticks -= 1;
    __imp__sub_001690D0(ctx, base);
}
bool ShardTick(X86Context&, uint8_t*)
{
    return s_ShardTick;
}

// The sound manager counts its glass shard sound slots (0x2AB27C) and four timers down once a call, made for 30 calls
// a second: they count once a game frame, or shard sounds pile up at high frame rates
bool SoundCountdownTick(X86Context&, uint8_t*)
{
    static float s_Ticks;
    s_Ticks += FrameShare();
    if (s_Ticks < 1)
        return false;
    s_Ticks -= 1;
    return true;
}

// xmm1 the gain of a shard's turn a frame
void ShardSpinGain(X86Context& ctx, uint8_t*)
{
    ctx.xmm[1].f[0] *= FrameShare();
}

// xmm1 the new turn a frame: the angle takes a share of it
void ShardTurn(X86Context& ctx, uint8_t*)
{
    ctx.xmm[0].f[0] = G<float>(ctx.ebx + s_ShardAngle) + ctx.xmm[1].f[0] * FrameShare();
}

// xmm0 the gain of a shard's move a frame, then the new move
void ShardStep(X86Context& ctx, uint8_t*)
{
    float share = FrameShare();
    for (int i = 0; i < 4; i++) ctx.xmm[0].f[i] *= share;
}

constexpr uint32_t s_ViewportFOV = 0x6C; // a copy of the camera's

// eax the viewport, xmm1 one over its view window width: particle fades scale with it. A wide view ends the
// fade in before the 0.08 near plane and smoke, fire and trails go
void ParticleView(X86Context& ctx, uint8_t*)
{
    ctx.xmm[1].f[0] /= GameViewShare(G<float>(ctx.eax + s_ViewportFOV));
}

// the blur holds for the animation's frames times the last frame's time: frames of the game's frame rate instead
constexpr uint32_t s_AnimationFrames = 0x1C;
void ReloadBlurHold(X86Context& ctx, uint8_t*)
{
    float frames = G<float>(ctx.ecx + s_AnimationFrames);
    ctx.xmm[0].f[0] = frames * G<float>(s_GameFrameTime);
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
