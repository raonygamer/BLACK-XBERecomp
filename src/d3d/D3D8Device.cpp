// Direct3D 8 (XDK 5849) entry points the title calls, implemented on the host renderer.
// Resource creation, locking and the XG helpers stay recompiled: they only manage memory.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "app/Presentation.hpp"
#include "app/app.h"
#include "core/diag.h"
#include "d3d/GPUFrame.hpp"
#include "d3d/GuestLayouts.hpp"
#include "d3d/GuestResources.hpp"
#include "d3d/MaterialPrograms.hpp"
#include "d3d/RenderMarkers.hpp"
#include "gpu/backend.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "xdk/d3d8.h"
#include "xdk/hle.h"
#include "xdk/layout.h"
#include <blackout/ScenePass.hpp>

using namespace kernel;

namespace dispatch
{
    bool InCode(uint32_t va); // cpu/dispatch.cpp
}

// configs written before the SDK knew the name
#ifndef SYM_D3DDevice_BeginPush
#define SYM_D3DDevice_BeginPush FFFFFE00
#define HAS_D3DDevice_BeginPush 0
#endif
#ifndef SYM_D3DDevice_EndPush
#define SYM_D3DDevice_EndPush FFFFFE01
#define HAS_D3DDevice_EndPush 0
#endif
#ifndef SYM_D3DDevice_SetPalette
#define SYM_D3DDevice_SetPalette FFFFFE02
#define HAS_D3DDevice_SetPalette 0
#endif

namespace d3d
{

    namespace
    {

// A/B switch: 0 draws on the title's thread, as before
#ifndef XBE_RENDER_THREAD
#define XBE_RENDER_THREAD 1
#endif
        constexpr bool s_RenderThread = XBE_RENDER_THREAD;

        // D3D globals of this build
        constexpr uint32_t s_Device = SYM(D3D_Device); // the static CDevice, g_pDevice points at it
        constexpr uint32_t s_DevicePtr = SYM(D3D_pDevice);
        constexpr uint32_t s_IndexData = SYM(D3D_IndexData); // index data base the inline draws read
        constexpr uint32_t s_DirtyFlags = SYM(D3D_DirtyFlags);
        constexpr uint32_t s_TextureState = SYM(D3D_DeferredTextureState); // [4][32]
        constexpr uint32_t s_RenderState = SYM(D3D_RenderState);           // [166]
        constexpr uint32_t s_Streams = SYM(D3D_Streams);                   // [16] stride, offset, buffer
        constexpr uint32_t s_SimpleEncode = SYM(D3D_SimpleRenderStateEncode);

        // CDevice fields mirrored so the recompiled getters and resource code see what the XDK would
        constexpr uint32_t s_DevPush = XDK_CDevice_Push;
        constexpr uint32_t s_DevThreshold = XDK_CDevice_PushThreshold;
        constexpr uint32_t s_DevBaseVertex = XDK_CDevice_BaseVertex;
        constexpr uint32_t s_DevIndexBuffer = XDK_CDevice_IndexBuffer;
        constexpr uint32_t s_DevTextures = XDK_CDevice_Textures;
        constexpr uint32_t s_DevRenderTarget = XDK_CDevice_RenderTarget;
        constexpr uint32_t s_DevDepth = XDK_CDevice_Depth;
        constexpr uint32_t s_DevSwapCount = XDK_CDevice_SwapCount;
        constexpr uint32_t s_DevBackBuffer = XDK_CDevice_BackBuffer;
        constexpr uint32_t s_DevFrontBuffer = XDK_CDevice_FrontBuffer;
        constexpr uint32_t s_DevZScale = XDK_CDevice_ZScale;
        constexpr uint32_t s_DevSuperX = XDK_CDevice_SuperSampleX;
        constexpr uint32_t s_DevSuperY = XDK_CDevice_SuperSampleY;
        constexpr uint32_t s_DevTransforms = XDK_CDevice_Transforms;
        constexpr uint32_t s_DevPalettes = XDK_CDevice_Palettes;
        constexpr uint32_t s_StageStates = XDK_TextureState_Stage;
        constexpr uint32_t s_StreamSize = XDK_Stream_Size;

        // D3DResource, D3DPixelContainer and D3DSurface fields
        constexpr uint32_t s_ResCommon = 0; // reference counts and type
        constexpr uint32_t s_ResData = 4;
        constexpr uint32_t s_ResLock = 8;
        constexpr uint32_t s_ContainerFormat = 12;
        constexpr uint32_t s_ContainerSize = 16;
        constexpr uint32_t s_SurfaceParent = 0x14;
        constexpr uint32_t s_SurfaceBytes = 24;
        constexpr uint32_t s_HeaderBytes = 20; // a header without the surface parent

        // Common: the device's references in bits 19 to 22, the type in bits 16 to 18
        constexpr uint32_t s_InternalRefs = 0x780000;
        constexpr uint32_t s_TitleRefs = 0xFFFF; // the title's references
        constexpr uint32_t s_InternalRef = 0x80000;
        constexpr uint32_t s_TypeMask = 0x70000;
        constexpr uint32_t s_TypeTexture = 0x40000;
        constexpr uint32_t s_TypeSurface = 0x50000;

        constexpr uint32_t s_VsConstants = 192; // hardware vertex constant registers
        constexpr uint32_t s_PsConstants = 16;

        gpu::State s_State;
        std::unique_ptr<gpu::Backend> s_Backend;
        std::recursive_mutex s_Lock;
        std::vector<std::uint32_t> s_RetiredResources;

        bool releaseSystemResource(std::uint32_t address)
        {
            const auto references = kernel::R32(address);
            if ((references & s_InternalRefs) || (references & s_TitleRefs) > 1)
                return false;
            if (s_Backend)
                s_Backend->WaitResource(address);
            MaterialPrograms::retire(address);
            gpu::MarkDirty(address);
            mem::FreeSystem(address);
            return true;
        }

        std::unordered_map<uint32_t, std::shared_ptr<gpu::VertexShader>> s_Vs;
        std::unordered_map<uint32_t, std::shared_ptr<gpu::PixelShader>> s_Ps;
        std::array<uint32_t, 3> s_Buffers{}; // front, back surfaces
        uint32_t s_BufferCount = 2;
        uint32_t s_Depth = 0;
        uint32_t s_ScratchPush = 0;
        uint32_t s_ScratchSize = 0;
        uint32_t s_Walk = 0; // first scratch command not read yet

        uint32_t dev(uint32_t off)
        {
            return R32(s_Device + off);
        }

        void setDev(uint32_t off, uint32_t v)
        {
            W32(s_Device + off, v);
        }

        // The device's own references: a count in bits 19 to 22 of the resource's first dword. A surface's first one
        // also holds its parent. The library's functions do it when the image has them, inlined ones are done here.
        void addRef(X86Context& ctx, uint32_t res)
        {
            if (!res)
                return;
#if HAS_D3D_InternalAddRef
            GUEST_CALL(D3D_InternalAddRef, ctx, { res });
#else
            (void)ctx;
            uint32_t common = R32(res + s_ResCommon);
            bool surface = (common & s_TypeMask) == s_TypeSurface;
            if (!(common & s_InternalRefs) && surface)
            {
                if (uint32_t parent = R32(res + s_SurfaceParent))
                    W32(parent, R32(parent) + s_InternalRef);
            }
            W32(res, R32(res) + s_InternalRef);
#endif
        }

        void release(X86Context& ctx, uint32_t res)
        {
            if (!res)
                return;
#if HAS_D3D_InternalRelease
            GUEST_CALL(D3D_InternalRelease, ctx, { res });
#else
            (void)ctx;
            // the library frees a resource nothing holds any more; without its function the memory stays
            auto drop = [](uint32_t r)
            {
                W32(r, R32(r) - kInternalRef);
                bool unheld = !(R32(r) & (kInternalRefs | kTitleRefs));
                if (unheld)
                    LOG_FIRST(8, "d3d: resource %08X is not freed, the image has no D3D_InternalRelease", r);
            };
            uint32_t common = R32(res + kResCommon);
            bool surface = (common & kTypeMask) == kTypeSurface;
            if ((common & kInternalRefs) == kInternalRef && surface)
            {
                if (uint32_t parent = R32(res + kSurfaceParent))
                    drop(parent);
            }
            drop(res);
#endif
        }

        void walk(uint32_t end);

        // Hardware commands a caller still pushes go to a scratch buffer, rewound at every request once Walk has read it
        uint32_t scratchPush(uint32_t bytes = 0)
        {
            walk(dev(s_DevPush));
            uint32_t need = std::max<uint32_t>(0x10000, (bytes + 0x1FFF) & ~0xFFFu);
            if (need > s_ScratchSize)
            {
                if (s_ScratchPush)
                    mem::FreeContiguous(s_ScratchPush);
                s_ScratchPush = mem::AllocContiguous(need, 0, 0xFFFFFFFF, 0x1000);
                s_ScratchSize = need;
            }
            setDev(s_DevPush, s_ScratchPush);
            setDev(s_DevThreshold, s_ScratchPush + s_ScratchSize - 0x1000);
            s_Walk = s_ScratchPush;
            return s_ScratchPush;
        }

        gpu::Surface surfaceOf(uint32_t header)
        {
            gpu::Surface s;
            s.header = header;
            if (header)
            {
                s.data = R32(header + s_ResData);
                s.format = R32(header + s_ContainerFormat);
                s.size = R32(header + s_ContainerSize);
            }
            return s;
        }

        uint32_t newSurface(uint32_t w, uint32_t h, uint32_t fmt, uint32_t bpp)
        {
            uint32_t pitch = (w * bpp + 63) & ~63u;
            uint32_t data = mem::AllocContiguous(pitch * h, 0, 0xFFFFFFFF, 0x1000);
            uint32_t hdr = mem::AllocSystem(s_SurfaceBytes);
            W32(hdr + s_ResCommon, 0x000D0001); // surface, one reference, one internal reference held by the device
            W32(hdr + s_ResData, mem::PhysicalFromVirtual(data));
            W32(hdr + s_ResLock, 0);
            W32(hdr + s_ContainerFormat, 0x00010021 | (fmt << 8)); // dma A, 2D, one level
            W32(hdr + s_ContainerSize, (w - 1) | (h - 1) << 12 | (pitch / 64 - 1) << 24);
            W32(hdr + s_SurfaceParent, 0);
            return hdr;
        }

        void syncDeferred()
        {
            // deferred states live in the title's memory, the inline SetRenderState and SetTextureStageState write them
            for (uint32_t i = gpu::kRsDeferredFirst; i < gpu::kRsComplexFirst; i++) s_State.rs[i] = R32(s_RenderState + i * 4);
            for (int s = 0; s < 4; s++)
            {
                uint32_t stage = s_TextureState + s * s_StageStates * 4;
                for (uint32_t i = 0; i < gpu::kTssBumpEnvMat00; i++) s_State.tss[s][i] = R32(stage + i * 4);
            }
        }

        float zScale(const gpu::Surface& zs)
        {
            uint32_t f = zs.header ? (zs.format >> 8) & 0xFF : 0x2E;
            return f == 0x2C || f == 0x30 ? 65535.0f : 16777215.0f;
        }

        blackout::RasterView s_View{};
        std::optional<blackout::SceneCamera> s_Camera;
        constexpr uint32_t s_ViewTransform = 2, s_ProjectionTransform = 3;

        // c-38 and c-37 hold the viewport scale and offset, as D3D_GetViewportOffsetAndScale computes them.
        // The scale's unused w carries NearDepth's plane to the host shaders
        constexpr uint32_t s_ViewportScale = 58;
        constexpr uint32_t s_ViewportOffset = 59;

        void updateViewportConstants()
        {
            auto& v = s_State.viewport;
            s_State.zscale = zScale(s_State.zs);
            float hw = v.w * 0.5f;
            float hh = v.h * 0.5f;
            s_State.vsc[s_ViewportScale] = { hw * s_View.ScaleXY, -hh * s_View.ScaleXY, (v.max_z - v.min_z) * s_State.zscale,
                                             s_View.NearDepth };
            float x = v.x + s_State.ss_offset_x + hw;
            float y = v.y + s_State.ss_offset_y + hh;
            s_State.vsc[s_ViewportOffset] = { x, y, v.min_z * s_State.zscale, 0 };
        }

        void setComplex(uint32_t rs, uint32_t v)
        {
            s_State.rs[rs] = v;
            W32(s_RenderState + rs * 4, v);
        }

        // The library's default render and texture stage states; its pushes land in the scratch buffer
        void applyDefaultStates(X86Context& ctx)
        {
#if HAS_D3D_InitDefaultState
            GUEST_CALL(D3D_InitDefaultState, ctx, {});
#else
            (void)ctx;
            LOG_FIRST(1, "d3d: the image has no D3D_InitDefaultState, default states were not applied");
#endif
        }

    } // namespace

    void retireSystemResource(std::uint32_t address)
    {
        if (!address)
            return;
        std::lock_guard lock(s_Lock);
        if (!releaseSystemResource(address))
            s_RetiredResources.push_back(address);
    }

    gpu::State& State()
    {
        return s_State;
    }

    std::recursive_mutex& Lock()
    {
        return s_Lock;
    }

    blackout::RasterView exchangeView(blackout::RasterView view)
    {
        std::lock_guard lock(s_Lock);
        const auto previous = s_View;
        s_View = view;
        if (view.ScaleXY != previous.ScaleXY || view.NearDepth != previous.NearDepth)
            updateViewportConstants();
        if (s_Backend && view.Group != previous.Group)
            s_Backend->Clear(s_State, 0, nullptr, gpu::s_ClearDrawList, view.Group, 0, 0);
        return previous;
    }

    void captureCamera()
    {
        std::lock_guard lock(s_Lock);
        blackout::SceneCamera camera;
        static_assert(sizeof(camera.View) == sizeof(s_State.transforms[0]));
        std::memcpy(camera.View, s_State.transforms[s_ViewTransform].data(), sizeof(camera.View));
        std::memcpy(camera.Projection, s_State.transforms[s_ProjectionTransform].data(), sizeof(camera.Projection));
        // orthographic cameras draw no world
        if (camera.Projection[11] == 1.0f && camera.Projection[15] == 0.0f)
            s_Camera = camera;
        else
            s_Camera.reset();
    }

    void recordScenePasses()
    {
        std::lock_guard lock(s_Lock);
        if (!s_Backend || !s_Camera)
            return;
        static_assert(sizeof(blackout::SceneCamera) % 16 == 0);
        s_Backend->Clear(s_State, sizeof(blackout::SceneCamera) / 16, reinterpret_cast<const uint8_t*>(&*s_Camera), gpu::s_ClearScenePass, 0, 0, 0);
    }

    void finishViewmodel()
    {
        std::lock_guard lock(s_Lock);
        if (s_Backend)
            s_Backend->Clear(s_State, 0, nullptr, gpu::s_ClearViewmodelDrawn, 0, 0, 0);
    }

    void requestTrace()
    {
        gpu::g_capture.store(true, std::memory_order_relaxed);
    }

    void setForeground(bool enabled)
    {
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        if (s_Backend)
            s_Backend->Clear(s_State, 0, nullptr, gpu::s_ClearForeground, enabled ? 1 : 0, 0, 0);
    }

    void holdScene(bool enabled)
    {
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        if (s_Backend)
            s_Backend->Clear(s_State, 0, nullptr, gpu::s_ClearSceneHold, enabled ? 1 : 0, 0, 0);
    }

    void repeatFrame()
    {
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        if (s_Backend)
            s_Backend->Clear(s_State, 0, nullptr, gpu::s_ClearRepeatFrame, 0, 0, 0);
    }

    void setOverlay(bool enabled)
    {
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        if (s_Backend)
            s_Backend->Clear(s_State, 0, nullptr, gpu::s_ClearOverlay, enabled ? 1 : 0, 0, 0);
    }

} // namespace d3d

using namespace d3d;

// device

namespace
{
    // D3DPRESENT_PARAMETERS fields
    constexpr uint32_t s_PpWidth = 0;
    constexpr uint32_t s_PpHeight = 4;
    constexpr uint32_t s_PpFormat = 8;
    constexpr uint32_t s_PpCount = 12;
    constexpr uint32_t s_PpAutoDepth = 0x20;
    constexpr uint32_t s_PpDepthFormat = 0x24;
    constexpr uint32_t s_PpFlags = 0x28;
    constexpr uint32_t s_PpInterval = 0x30;

    struct PresentParams
    {
        uint32_t Width;
        uint32_t Height;
        uint32_t Format;
        uint32_t Count;
        uint32_t AutoDepth;
        uint32_t DepthFormat;
        uint32_t Interval;
    };

    PresentParams readPresentParams(uint32_t pp)
    {
        PresentParams p;
        p.Width = R32(pp + s_PpWidth);
        p.Height = R32(pp + s_PpHeight);
        p.Format = R32(pp + s_PpFormat);
        p.Count = std::max<uint32_t>(R32(pp + s_PpCount), 1);
        p.AutoDepth = R32(pp + s_PpAutoDepth);
        p.DepthFormat = R32(pp + s_PpDepthFormat);
        p.Interval = R32(pp + s_PpInterval);
        if (!p.Width)
            p.Width = 640;
        if (!p.Height)
            p.Height = 480;
        return p;
    }

    void createBuffers(const PresentParams& p)
    {
        uint32_t color_fmt = gpu::LinearColorFormat(p.Format);
        s_BufferCount = std::min<uint32_t>(p.Count + 1, 3);
        for (uint32_t i = 0; i < s_BufferCount; i++) s_Buffers[i] = newSurface(p.Width, p.Height, color_fmt, 4);
        s_Depth = 0;
        if (p.AutoDepth)
        {
            uint32_t zf = gpu::LinearDepthFormat(p.DepthFormat);
            s_Depth = newSurface(p.Width, p.Height, zf, zf == 0x30 || zf == 0x31 ? 2 : 4); // 0x30 LIN_D16, 0x31 LIN_F16
        }
    }

    void ensureBackend(uint32_t w, uint32_t h)
    {
        if (s_Backend)
            return;
        s_Backend = gpu::CreateBackend();
        if (!s_Backend->Init(w, h))
            LOGE("d3d: renderer init failed");
        if (s_RenderThread)
            s_Backend = gpu::CreateThreadedBackend(std::move(s_Backend));
    }

    // the device fields the recompiled getters read: targets, super sampling and depth scale
    void applyDeviceTargets()
    {
        setDev(s_DevRenderTarget, s_Buffers[1]);
        setDev(s_DevDepth, s_Depth);
        setDev(s_DevBackBuffer, s_Buffers[1]);
        setDev(s_DevFrontBuffer, s_Buffers[1]);
        float one = 1.0f;
        uint32_t depth_format = s_Depth ? R32(s_Depth + s_ContainerFormat) >> 8 & 0xFF : 0;
        float zs = depth_format == 0x30 ? 65535.0f : 16777215.0f;
        std::memcpy(HostPtr(s_Device + s_DevSuperX), &one, 4);
        std::memcpy(HostPtr(s_Device + s_DevSuperY), &one, 4);
        std::memcpy(HostPtr(s_Device + s_DevZScale), &zs, 4);
    }
} // namespace

HLE_STDCALL(Direct3D_CreateDevice, 6)
{
    XDK_REQUIRE("d3d", XDK_DATA(D3D_Device), XDK_DATA(D3D_pDevice), XDK_DATA(D3D_DirtyFlags), XDK_DATA(D3D_DeferredTextureState), XDK_DATA(D3D_RenderState), XDK_DATA(D3D_Streams), XDK_DATA(D3D_SimpleRenderStateEncode));
    XDK_REQUIRE("d3d", XDK_KEY(CDevice_Push), XDK_KEY(CDevice_PushThreshold), XDK_KEY(CDevice_BaseVertex), XDK_KEY(CDevice_IndexBuffer), XDK_KEY(CDevice_ZScale), XDK_KEY(CDevice_SuperSampleX), XDK_KEY(CDevice_SuperSampleY), XDK_KEY(CDevice_Transforms), XDK_KEY(CDevice_Textures), XDK_KEY(CDevice_RenderTarget), XDK_KEY(CDevice_Depth), XDK_KEY(CDevice_BackBuffer), XDK_KEY(CDevice_FrontBuffer), XDK_KEY(CDevice_SwapCount), XDK_KEY(CDevice_Size), XDK_KEY(DirtyFlags_Texture), XDK_KEY(TextureState_Stage), XDK_KEY(Stream_Size), XDK_KEY(Stream_Stride), XDK_KEY(Stream_Buffer));
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t pp = a[4]; // D3DPRESENT_PARAMETERS
    PresentParams p = readPresentParams(pp);
    LOGI("d3d: CreateDevice %ux%u format %X buffers %u depth %u format %X interval %X flags %X", p.Width, p.Height, p.Format, p.Count, p.AutoDepth, p.DepthFormat, p.Interval, R32(pp + s_PpFlags));
    std::memset(HostPtr(s_Device), 0, XDK_CDevice_Size);
    W32(s_DevicePtr, s_Device);
    scratchPush();

    createBuffers(p);
    ensureBackend(p.Width, p.Height);
    s_State = gpu::State{};
    s_State.viewport = { 0, 0, p.Width, p.Height, 0.0f, 1.0f };
    applyDeviceTargets();
    s_State.rt = surfaceOf(s_Buffers[1]);
    s_State.zs = surfaceOf(s_Depth);
    updateViewportConstants();
    applyDefaultStates(ctx);
    if (a[5])
        W32(a[5], s_Device);
    return 0;
}

HLE_STDCALL(D3DDevice_Release, 0)
{
    return 1;
}

// synchronisation, the renderer never runs behind

namespace
{
    // perf diagnostic: who blocks on which surface, once each
    void logBlockOnce(X86Context& ctx, uint32_t data)
    {
        static std::unordered_set<uint32_t> s_Seen;
        if (!diag::Perf() || !s_Seen.insert(data).second)
            return;
        uint32_t code[4] = {};
        uint32_t n = 0;
        for (uint32_t i = 0; i < 32 && n < 4; i++)
        {
            uint32_t v = R32(ctx.esp + i * 4);
            if (dispatch::InCode(v))
                code[n++] = v;
        }
        LOGI("d3d: BlockOnResource on surface %08X, stack %08X %08X %08X %08X", data, code[0], code[1], code[2], code[3]);
    }
} // namespace

HLE_STDCALL(D3D_BlockOnResource, 1)
{
    uint32_t res = a[0];
    if (res && s_Backend)
    {
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        uint32_t type = R32(res + s_ResCommon) & s_TypeMask;
        if (type == s_TypeTexture || type == s_TypeSurface)
        {
            uint32_t data = mem::VirtualFromPhysical(R32(res + s_ResData));
            logBlockOnce(ctx, data);
            s_Backend->Sync(data, 0);
        }
        else
        {
            s_Backend->WaitResource(res);
        }
    }
    gpu::MarkDirty(res);
    return 0;
}

// lock(resource, face, level, locked, rect, flags): D3DLOCK_NOOVERWRITE skips the block above, yet a
// title may read what the GPU drew
HLE_WRAP(Lock2DSurface, 6)
{
    uint32_t res = a[0];
    if ((a[5] & 0x20) && res && s_Backend)
    { // D3DLOCK_NOOVERWRITE
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        s_Backend->SyncLate(mem::VirtualFromPhysical(R32(res + s_ResData)));
    }
}

HLE_STDCALL(D3DResource_BlockUntilNotBusy, 1)
{
    if (a[0] && s_Backend)
    {
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        s_Backend->WaitResource(a[0]);
    }
    gpu::MarkDirty(a[0]);
    return 0;
}

HLE_STDCALL(D3DResource_IsBusy, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    return a[0] && s_Backend && s_Backend->Busy(a[0]) ? 1 : 0;
}

HLE_STDCALL(D3D_BlockOnTime, 2)
{
    return 0;
}

HLE_STDCALL(D3DDevice_BlockOnFence, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    if (s_Backend)
        s_Backend->WaitFence(a[0]);
    return 0;
}

HLE_STDCALL(D3DDevice_InsertFence, 0)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    return s_Backend ? s_Backend->Fence() : 0;
}

HLE_STDCALL(D3DDevice_IsFencePending, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    return s_Backend && s_Backend->FencePending(a[0]) ? 1 : 0;
}

HLE_STDCALL(D3D_SetFence, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    return s_Backend ? s_Backend->Fence() : 0;
}

HLE_STDCALL(D3D_KickOffAndWaitForIdle, 0)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    if (s_Backend)
        s_Backend->Flush();
    return 0;
}

HLE_FASTCALL(CDevice_KickOff, 0)
{
    return 0;
}

HLE_STDCALL(D3DDevice_MakeSpace, 0)
{
    LOG_FIRST(16, "d3d: MakeSpace from %08X, some caller still pushes hardware commands", R32(ctx.esp));
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    return scratchPush();
}

HLE_STDCALL(D3D_MakeRequestedSpace, 2)
{
    LOG_FIRST(16, "d3d: MakeRequestedSpace from %08X", R32(ctx.esp));
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    return scratchPush();
}

HLE_STDCALL(D3DDevice_BlockUntilVerticalBlank, 0)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
    return 0;
}

HLE_STDCALL(D3DDevice_SetFlickerFilter, 1)
{
    return 0;
}

HLE_STDCALL(D3DDevice_SetSoftDisplayFilter, 1)
{
    return 0;
}

HLE_STDCALL(D3DDevice_EnableOverlay, 1)
{
    return 0;
}

// the front buffer, read back at the guest size, is kept for the next instance after a quick reboot, which may
// fade from it at its first frames
HLE_STDCALL(D3DDevice_PersistDisplay, 0)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t front = s_Buffers[0];
    uint32_t size = R32(front + s_ContainerSize);
    uint32_t pitch = ((size >> 24 & 0xFF) + 1) * 64;
    uint32_t height = (size >> 12 & 0xFFF) + 1;
    uint32_t bytes = pitch * height;
    uint32_t data = mem::VirtualFromPhysical(R32(front + s_ResData));
    if (s_Backend)
        s_Backend->Sync(data, bytes);
    uint32_t common = R32(front + s_ResCommon);
    kernel::SavePersistedDisplay(common, R32(front + s_ContainerFormat), size, HostPtr(data), bytes);
    LOGI("d3d: PersistDisplay, %u bytes", bytes);
    return 0;
}

HLE_STDCALL(D3DDevice_FlushVertexCache, 0)
{
    return 0;
}

namespace
{
    constexpr uint32_t s_GammaRampBytes = 3 * 256; // D3DGAMMARAMP: red, green, blue
} // namespace

HLE_STDCALL(D3DDevice_SetGammaRamp, 2)
{
    uint8_t ramp[s_GammaRampBytes];
    std::memcpy(ramp, HostPtr(a[1]), s_GammaRampBytes);
    if (s_Backend)
        s_Backend->SetGamma(ramp);
    return 0;
}

// targets and presentation

HLE_STDCALL(D3DDevice_SetRenderTarget, 2)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t rt = a[0] ? a[0] : dev(s_DevRenderTarget);
    uint32_t zs = a[1];
    addRef(ctx, rt);
    uint32_t old_rt = dev(s_DevRenderTarget);
    uint32_t old_zs = dev(s_DevDepth);
    setDev(s_DevRenderTarget, rt);
    setDev(s_DevDepth, zs);
    addRef(ctx, zs);
    release(ctx, old_rt);
    release(ctx, old_zs);
    s_State.rt = surfaceOf(rt);
    s_State.zs = surfaceOf(zs);
    // SetRenderTarget resets the viewport to the whole target
    uint32_t w;
    uint32_t h;
    gpu::SurfaceSize(s_State.rt, w, h);
    s_State.viewport = { 0, 0, w, h, 0.0f, 1.0f };
    updateViewportConstants();
    return 0;
}

HLE_STDCALL(D3DDevice_GetBackBuffer2, 1)
{
    int32_t i = int32_t(a[0]);
    // -1 the front buffer, 0 and up the back buffers
    uint32_t back = std::min<uint32_t>(uint32_t(i) + 1, s_BufferCount - 1);
    uint32_t s = i < 0 ? s_Buffers[0] : s_Buffers[back];
    W32(s, R32(s) + 1);
    return s;
}

HLE_STDCALL(D3DDevice_GetRenderTarget2, 0)
{
    uint32_t s = dev(s_DevRenderTarget);
    if (s)
        W32(s, R32(s) + 1);
    return s;
}

HLE_STDCALL(D3DDevice_GetDepthStencilSurface2, 0)
{
    uint32_t s = dev(s_DevDepth);
    if (s)
        W32(s, R32(s) + 1);
    return s;
}

namespace
{
    std::atomic<uint32_t> s_Presents{ 0 };
    uint64_t s_BackendPresents = 0;

    constexpr bool s_GammaKnown = XDK_CDevice_GammaPending != xdk::kUnknown && XDK_CDevice_GammaRamps != xdk::kUnknown;

    // the ramp an inlined SetGammaRamp left for the vertical blank that shows this swap
    void applyPendingGamma()
    {
        if (!s_Backend || !s_GammaKnown)
            return;
        uint32_t i = dev(s_DevSwapCount) & 1;
        uint32_t pending = XDK_CDevice_GammaPending + i * 4;
        if (dev(pending) != 1)
            return;
        setDev(pending, 0);
        const void* ramp = HostPtr(s_Device + XDK_CDevice_GammaRamps + i * s_GammaRampBytes);
        s_Backend->SetGamma(static_cast<const uint8_t*>(ramp));
    }

    // like the XDK, the surfaces stay put and their memory rotates: titles keep back buffer pointers and copy its data
    void rotateBuffers()
    {
        uint32_t last = s_Buffers[s_BufferCount - 1];
        uint32_t data = R32(last + s_ResData);
        uint32_t lock = R32(last + s_ResLock);
        for (uint32_t i = s_BufferCount - 1; i > 0; i--)
        {
            W32(s_Buffers[i] + s_ResData, R32(s_Buffers[i - 1] + s_ResData));
            W32(s_Buffers[i] + s_ResLock, R32(s_Buffers[i - 1] + s_ResLock));
        }
        W32(s_Buffers[0] + s_ResData, data);
        W32(s_Buffers[0] + s_ResLock, lock);
    }
} // namespace

HLE_STDCALL(D3DDevice_Swap, 1)
{
    app::SplashFirstFrame();
    // handed over from the previous instance: the window opens on the second frame, the first picture with
    // anything drawn over it right after
    if (app::HandingOver() && s_Presents >= 2)
    {
        {
            std::lock_guard<std::recursive_mutex> lock(s_Lock);
            if (s_Backend)
                s_Backend->Flush();
        }
        app::FinishHandover();
    }
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    s_Presents++;
    // the kept display is shown until the title presents its own
    kernel::SetSavedDataAddress(0);
    applyPendingGamma();
    if (s_Backend)
    {
        s_Backend->Present(surfaceOf(s_Buffers[1]));
        if (!s_RetiredResources.empty())
            std::erase_if(s_RetiredResources, releaseSystemResource);
        // the title records one frame while the GPU draws the one before it: a GPU bound frame rate then paces the
        // game like a frame rate cap, and the frame times the game measures match the frames shown
        if (s_BackendPresents)
            gpu::waitGPUFrame(s_BackendPresents - 1);
        s_BackendPresents++;
    }
    app::pacePresentation();
    rotateBuffers();
    s_State.rt = surfaceOf(dev(s_DevRenderTarget));
    uint32_t n = dev(s_DevSwapCount) + 1;
    setDev(s_DevSwapCount, n);
    return n;
}

HLE_STDCALL(D3DDevice_Clear, 6)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    const uint8_t* rects = a[0] && a[1] ? static_cast<const uint8_t*>(HostPtr(a[1])) : nullptr;
    if (s_Backend)
        s_Backend->Clear(s_State, a[0], rects, a[2], a[3], ArgF(a, 4), a[5]);
    return 0;
}

HLE_STDCALL(D3DDevice_CopyRects, 5)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    if (s_Backend)
        s_Backend->Copy(surfaceOf(a[0]), surfaceOf(a[3]), a[2], a[1], a[4]);
    return 0;
}

HLE_STDCALL(D3DDevice_SetViewport, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    const auto& v = G<d3d::GuestViewport>(a[0]);
    s_State.viewport = { v.X, v.Y, v.Width, v.Height, v.MinZ, v.MaxZ };
    s_State.scissor_count = 0;
    updateViewportConstants();
    return 0;
}

HLE_STDCALL(D3DDevice_SetScissors, 3)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    s_State.scissor_count = std::min<uint32_t>(a[0], 8);
    for (uint32_t i = 0; i < s_State.scissor_count * 4; i++) s_State.scissors[i] = R32(a[2] + i * 4);
    return 0;
}

HLE_STDCALL(D3DDevice_SetScreenSpaceOffset, 2)
{
    s_State.ss_offset_x = ArgF(a, 0);
    s_State.ss_offset_y = ArgF(a, 1);
    updateViewportConstants();
    return 0;
}

// render states

HLE_FASTCALL(D3DDevice_SetRenderState_Simple, 0)
{
    uint32_t method = a[0] & 0x1FFC;
    uint32_t value = a[1];
    s_State.simple[method >> 2] = value;
    return 0;
}

HLE_STDCALL(D3DDevice_SetRenderStateNotInline, 2)
{
    uint32_t rs = a[0];
    uint32_t v = a[1];
    if (rs < gpu::kRsDeferredFirst)
    {
        uint32_t method = R32(s_SimpleEncode + rs * 4) & 0x1FFC;
        s_State.simple[method >> 2] = v;
    }
    else if (rs < gpu::kRsMax)
    {
        setComplex(rs, v);
    }
    return 0;
}

#define COMPLEX_STATE(name, rs)                     \
    HLE_STDCALL(D3DDevice_SetRenderState_##name, 1) \
    {                                               \
        setComplex(rs, a[0]);                       \
        return 0;                                   \
    }
COMPLEX_STATE(PSTextureModes, gpu::kRsPsTextureModes)
COMPLEX_STATE(VertexBlend, gpu::kRsVertexBlend)
COMPLEX_STATE(FogColor, gpu::kRsFogColor)
COMPLEX_STATE(FillMode, gpu::kRsFillMode)
COMPLEX_STATE(BackFillMode, gpu::kRsBackFillMode)
COMPLEX_STATE(TwoSidedLighting, gpu::kRsTwoSidedLighting)
COMPLEX_STATE(NormalizeNormals, gpu::kRsNormalizeNormals)
COMPLEX_STATE(ZEnable, gpu::kRsZEnable)
COMPLEX_STATE(StencilEnable, gpu::kRsStencilEnable)
COMPLEX_STATE(StencilFail, gpu::kRsStencilFail)
COMPLEX_STATE(FrontFace, gpu::kRsFrontFace)
COMPLEX_STATE(CullMode, gpu::kRsCullMode)
COMPLEX_STATE(TextureFactor, gpu::kRsTextureFactor)
COMPLEX_STATE(LogicOp, gpu::kRsLogicOp)
COMPLEX_STATE(EdgeAntiAlias, gpu::kRsEdgeAntiAlias)
COMPLEX_STATE(MultiSampleAntiAlias, gpu::kRsMultiSampleAntiAlias)
COMPLEX_STATE(MultiSampleMask, gpu::kRsMultiSampleMask)
COMPLEX_STATE(MultiSampleMode, gpu::kRsMultiSampleMode)
COMPLEX_STATE(MultiSampleRenderTargetMode, gpu::kRsMultiSampleRenderTargetMode)
COMPLEX_STATE(ShadowFunc, gpu::kRsShadowFunc)
COMPLEX_STATE(LineWidth, gpu::kRsLineWidth)
COMPLEX_STATE(SampleAlpha, gpu::kRsSampleAlpha)
COMPLEX_STATE(Dxt1NoiseEnable, gpu::kRsDxt1NoiseEnable)
COMPLEX_STATE(YuvEnable, gpu::kRsYuvEnable)
COMPLEX_STATE(OcclusionCullEnable, gpu::kRsOcclusionCullEnable)
COMPLEX_STATE(StencilCullEnable, gpu::kRsStencilCullEnable)
COMPLEX_STATE(RopZCmpAlwaysRead, gpu::kRsRopZCmpAlwaysRead)
COMPLEX_STATE(RopZRead, gpu::kRsRopZRead)
COMPLEX_STATE(DoNotCullUncompressed, gpu::kRsDoNotCullUncompressed)

HLE_STDCALL(D3DDevice_SetTextureState_TexCoordIndex, 2)
{
    s_State.tss[a[0] & 3][gpu::kTssTexCoordIndex] = a[1];
    W32(s_TextureState + ((a[0] & 3) * s_StageStates + gpu::kTssTexCoordIndex) * 4, a[1]);
    return 0;
}

HLE_STDCALL(D3DDevice_SetTextureState_BumpEnv, 3)
{
    if (a[1] >= gpu::kTssBumpEnvMat00 && a[1] <= gpu::kTssBumpEnvLOffset)
        s_State.tss[a[0] & 3][a[1]] = a[2];
    return 0;
}

HLE_STDCALL(D3DDevice_SetTextureState_BorderColor, 2)
{
    s_State.tss[a[0] & 3][gpu::kTssBorderColor] = a[1];
    return 0;
}

HLE_STDCALL(D3DDevice_SetTextureState_ColorKeyColor, 2)
{
    s_State.tss[a[0] & 3][gpu::kTssColorKeyColor] = a[1];
    return 0;
}

HLE_STDCALL(D3DDevice_SetTextureStageStateNotInline, 3)
{
    uint32_t stage = a[0] & 3;
    uint32_t type = a[1];
    uint32_t v = a[2];
    if (type < gpu::kTssCount)
    {
        s_State.tss[stage][type] = v;
        W32(s_TextureState + (stage * s_StageStates + type) * 4, v);
    }
    return 0;
}

namespace
{
    // the XDK's transform types: view 0, projection 1, texture 2 to 5, world 6 to 9; the renderer keeps Direct3D 8's
    // numbers (view 2, projection 3, texture 16, world 256)
    uint32_t d3d8TransformType(uint32_t t)
    {
        if (t < 2)
            return t + 2;
        if (t < 6)
            return t + 14;
        return t + 250;
    }
} // namespace

// the device copy is what GetTransform reads
HLE_STDCALL(D3DDevice_SetTransform, 2)
{
    uint32_t t = a[0];
    if (t >= 10)
        return 0;
    std::memcpy(HostPtr(s_Device + s_DevTransforms + t * 64), HostPtr(a[1]), 64);
    uint32_t pc = d3d8TransformType(t);
    std::memcpy(s_State.transforms[pc].data(), HostPtr(a[1]), 64);
    return 0;
}

HLE_STDCALL(D3DDevice_SetMaterial, 1)
{
    std::memcpy(s_State.material.data(), HostPtr(a[0]), 17 * 4);
    return 0;
}

// the XDK keeps its own light lists, the renderer gets a copy
HLE_WRAP(D3DDevice_SetLight, 2)
{
    uint32_t i = a[0];
    uint32_t l = a[1];
    if (i < 8 && l)
    {
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        std::memcpy(s_State.lights[i].data(), HostPtr(l), 26 * 4);
    }
}

HLE_WRAP(D3DDevice_LightEnable, 2)
{
    uint32_t i = a[0];
    uint32_t on = a[1];
    if (i < 8)
    {
        std::lock_guard<std::recursive_mutex> lock(s_Lock);
        s_State.light_enable = on ? s_State.light_enable | 1u << i : s_State.light_enable & ~(1u << i);
    }
}

// resources in use

HLE_STDCALL(D3DDevice_SetTexture, 2)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t stage = a[0] & 3;
    uint32_t tex = a[1];
    uint32_t old = dev(s_DevTextures + stage * 4);
    // bound again: the AddRef and Release would cancel out
    bool same = tex == old;
    if (!same)
        addRef(ctx, tex);
    setDev(s_DevTextures + stage * 4, tex);
    if (!same)
        release(ctx, old);
    s_State.textures[stage] = tex;
    W32(s_DirtyFlags, R32(s_DirtyFlags) | XDK_DirtyFlags_Texture);
    return 0;
}

// SetPalette(stage, palette): the colours a P8 texture of the stage looks up
HLE_STDCALL(D3DDevice_SetPalette, 2)
{
    XDK_REQUIRE("d3d", XDK_KEY(CDevice_Palettes));
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t stage = a[0] & 3;
    uint32_t pal = a[1];
    uint32_t old = dev(s_DevPalettes + stage * 4);
    addRef(ctx, pal);
    setDev(s_DevPalettes + stage * 4, pal);
    release(ctx, old);
    s_State.palettes[stage] = pal;
    return 0;
}

// SwitchTexture(method, data, format), fastcall: a swizzled texture of the bound one's shape replaces it. It is
// bound through a header of the stage's own holding the bound texture's fields with the new data and format.
HLE_FASTCALL(D3DDevice_SwitchTexture, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    static uint32_t s_Headers[4];
    // texture methods from 0x1B00, 0x40 per stage
    uint32_t stage = (((a[0] & 0x1FFC) - 0x1B00) >> 6) & 3;
    uint32_t cur = s_State.textures[stage];
    uint32_t& h = s_Headers[stage];
    if (!h)
        h = mem::AllocSystem(s_HeaderBytes);
    if (cur && cur != h)
        std::memcpy(HostPtr(h), HostPtr(cur), s_HeaderBytes);
    W32(h + s_ResData, a[1]);
    W32(h + s_ContainerFormat, a[2]);
    s_State.textures[stage] = h;
    return 0;
}

HLE_STDCALL(D3DDevice_SetStreamSource, 3)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t n = a[0] & 15;
    uint32_t vb = a[1];
    uint32_t stride = a[2];
    uint32_t stream = s_Streams + n * s_StreamSize;
    uint32_t old = R32(stream + XDK_Stream_Buffer);
    bool same = vb == old;
    if (!same)
        addRef(ctx, vb);
    W32(stream + XDK_Stream_Stride, stride);
    W32(stream + XDK_Stream_Buffer, vb);
    if (!same)
        release(ctx, old);
    s_State.streams[n] = { vb, stride };
    return 0;
}

HLE_STDCALL(D3DDevice_SetIndices, 2)
{
    XDK_REQUIRE("d3d", XDK_DATA(D3D_IndexData));
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t ib = a[0];
    uint32_t old = dev(s_DevIndexBuffer);
    bool same = ib == old;
    if (!same)
        addRef(ctx, ib);
    W32(s_IndexData, ib ? R32(ib + s_ResData) : 0);
    setDev(s_DevIndexBuffer, ib);
    setDev(s_DevBaseVertex, a[1]);
    if (!same)
        release(ctx, old);
    s_State.index_buffer = ib;
    s_State.index_data = ib ? R32(ib + s_ResData) : 0;
    s_State.base_vertex = a[1];
    return 0;
}

// shaders

HLE_STDCALL(D3DDevice_CreateVertexShader, 4)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t decl = a[0];
    uint32_t func = a[1];
    uint32_t out = a[2];
    auto vs = std::make_shared<gpu::VertexShader>();
    if (decl)
    {
        for (uint32_t i = 0; i < 1024; i++)
        {
            uint32_t t = R32(decl + i * 4);
            vs->decl.push_back(t);
            if (t == 0xFFFFFFFF)
                break;
        }
    }
    if (func)
    {
        const auto& header = G<d3d::ShaderFunctionHeader>(func);
        vs->program_type = header.Type;
        const uint32_t* words = &G<uint32_t>(func + sizeof header);
        vs->program.insert(vs->program.end(), words, words + header.Instructions * 4);
    }
    gpu::ParseDeclaration(*vs);
    uint32_t rec = mem::AllocSystem(16, 16);
    vs->handle = rec | 1;
    s_Vs[vs->handle] = vs;
    W32(out, vs->handle);
    LOG_FIRST(64, "d3d: vertex shader %08X, %zu decl tokens, %zu instructions, type %X", vs->handle, vs->decl.size(), vs->program.size() / 4, vs->program_type);
    return 0;
}

HLE_STDCALL(D3DDevice_DeleteVertexShader, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    auto it = s_Vs.find(a[0]);
    if (it != s_Vs.end())
    {
        mem::FreeSystem(a[0] & ~1u);
        s_Vs.erase(it);
    }
    return 0;
}

HLE_STDCALL(D3DDevice_SetVertexShader, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t h = a[0];
    s_State.vs_handle = h;
    s_State.vs = nullptr;
    if (h & 1)
    {
        auto it = s_Vs.find(h);
        if (it != s_Vs.end())
        {
            s_State.vs = it->second;
            // constants declared with the shader load when it is selected
            for (auto& [reg, v] : it->second->constants)
            {
                if (reg < s_VsConstants)
                    s_State.vsc[reg] = v;
            }
        }
        else
        {
            LOG_FIRST(8, "d3d: SetVertexShader with unknown handle %08X", h);
        }
    }
    return 0;
}

HLE_FASTCALL(D3DDevice_SetVertexShaderConstant1Fast, 0)
{
    uint32_t reg = a[0];
    if (reg < s_VsConstants)
        std::memcpy(s_State.vsc[reg].data(), HostPtr(a[1]), 16);
    return 0;
}

HLE_FASTCALL(D3DDevice_SetVertexShaderConstant1, 0)
{
    uint32_t reg = a[0];
    if (reg < s_VsConstants)
        std::memcpy(s_State.vsc[reg].data(), HostPtr(a[1]), 16);
    return 0;
}

HLE_FASTCALL(D3DDevice_SetVertexShaderConstant4, 0)
{
    uint32_t reg = a[0];
    uint32_t src = a[1];
    for (uint32_t i = 0; i < 4 && reg + i < s_VsConstants; i++)
    {
        std::memcpy(s_State.vsc[reg + i].data(), HostPtr(src + i * 16), 16);
    }
    return 0;
}

HLE_FASTCALL(D3DDevice_SetVertexShaderConstantNotInlineFast, 1)
{
    uint32_t reg = a[0];
    uint32_t src = a[1];
    uint32_t dwords = a[2];
    for (uint32_t i = 0; i < dwords / 4 && reg + i < s_VsConstants; i++)
    {
        std::memcpy(s_State.vsc[reg + i].data(), HostPtr(src + i * 16), 16);
    }
    return 0;
}

HLE_STDCALL(D3DDevice_LoadVertexShader, 2)
{
    LOG_FIRST(4, "d3d: LoadVertexShader %08X at %u is not supported", a[0], a[1]);
    return 0;
}

HLE_STDCALL(D3DDevice_SelectVertexShader, 2)
{
    LOG_FIRST(4, "d3d: SelectVertexShader %08X at %u is not supported", a[0], a[1]);
    return 0;
}

HLE_STDCALL(D3DDevice_SetShaderConstantMode, 1)
{
    return 0;
}

HLE_STDCALL(D3DDevice_CreatePixelShader, 2)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    auto ps = std::make_shared<gpu::PixelShader>();
    std::memcpy(ps->def, HostPtr(a[0]), sizeof(ps->def));
    uint32_t rec = mem::AllocSystem(16, 16);
    ps->handle = rec;
    s_Ps[rec] = ps;
    W32(a[1], rec);
    return 0;
}

HLE_STDCALL(D3DDevice_DeletePixelShader, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    if (s_Ps.erase(a[0]))
        mem::FreeSystem(a[0]);
    return 0;
}

HLE_STDCALL(D3DDevice_SetPixelShader, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    s_State.ps = nullptr;
    if (!a[0])
        return 0;
    auto it = s_Ps.find(a[0]);
    if (it != s_Ps.end())
    {
        s_State.ps = it->second;
    }
    else if (XDK_PixelShader_Definition != xdk::kUnknown)
    {
        // made by library code the title inlined: the object points at its definition, handles are reused
        static std::unordered_map<uint32_t, std::shared_ptr<gpu::PixelShader>> s_Made;
        const void* def = HostPtr(R32(a[0] + XDK_PixelShader_Definition));
        auto& ps = s_Made[a[0]];
        if (!ps || std::memcmp(ps->def, def, sizeof(ps->def)))
        {
            ps = std::make_shared<gpu::PixelShader>();
            ps->handle = a[0];
            std::memcpy(ps->def, def, sizeof(ps->def));
        }
        s_State.ps = ps;
    }
    else
    {
        LOG_FIRST(8, "d3d: SetPixelShader with unknown handle %08X", a[0]);
        return 0;
    }
    // the definition loads the combiner state like the XDK pushes it
    const uint32_t* d = s_State.ps->def;
    auto put = [&](uint32_t method, uint32_t v)
    {
        s_State.simple[method >> 2] = v;
    };
    for (int i = 0; i < 8; i++)
    {
        put(gpu::kMPsAlphaInputs + i * 4, d[0 + i]);
        put(gpu::kMPsConstant0 + i * 4, d[10 + i]);
        put(gpu::kMPsConstant1 + i * 4, d[18 + i]);
        put(gpu::kMPsAlphaOutputs + i * 4, d[26 + i]);
        put(gpu::kMPsRgbInputs + i * 4, d[34 + i]);
        put(gpu::kMPsRgbOutputs + i * 4, d[45 + i]);
    }
    put(gpu::kMPsFinalAbcd, d[8]);
    put(gpu::kMPsFinalEfgh, d[9]);
    put(gpu::kMPsCompareMode, d[42]);
    put(gpu::kMPsFinalConstant0, d[43]);
    put(gpu::kMPsFinalConstant1, d[44]);
    put(gpu::kMPsCombinerCount, d[53]);
    put(gpu::kMPsDotMapping, d[55]);
    put(gpu::kMPsInputTexture, d[56]);
    setComplex(gpu::kRsPsTextureModes, d[54]);
    return 0;
}

HLE_STDCALL(D3DDevice_SetPixelShaderConstant, 3)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    uint32_t reg = a[0];
    uint32_t src = a[1];
    uint32_t n = a[2];
    for (uint32_t i = 0; i < n && reg + i < s_PsConstants; i++)
    {
        std::memcpy(s_State.psc[reg + i].data(), HostPtr(src + i * 16), 16);
    }
    gpu::ApplyPixelConstants(s_State, reg, n);
    return 0;
}

// drawing

HLE_STDCALL(D3DDevice_DrawVertices, 3)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    syncDeferred();
    if (s_Backend)
        s_Backend->Draw(s_State, a[0], a[1], a[2], nullptr);
    return 0;
}

HLE_STDCALL(D3DDevice_DrawIndexedVertices, 3)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    syncDeferred();
    const uint8_t* indices = a[2] ? static_cast<const uint8_t*>(HostPtr(a[2])) : nullptr;
    if (s_Backend)
        s_Backend->Draw(s_State, a[0], 0, a[1], indices);
    return 0;
}

// DrawVerticesUP(prim, count, vertices, stride): the vertices are copied to a ring the render thread reads, stream 0
// points there through a vertex buffer header for the draw. A half of the ring is written again once the draws
// that read it are done.
namespace
{
    constexpr uint32_t s_UploadRingBytes = 4u << 20;
    constexpr uint32_t s_UpHalf = s_UploadRingBytes / 2;
    uint32_t s_UploadRingAddress = 0;
    uint32_t s_UpPos = 0;
    uint32_t s_UpHeader = 0;
    uint32_t s_UpFence[2] = {};

    uint32_t upVertices(const void* src, uint32_t bytes)
    {
        if (!s_UploadRingAddress)
        {
            s_UploadRingAddress = mem::AllocContiguous(s_UploadRingBytes, 0, 0xFFFFFFFF, 0x1000);
            s_UpHeader = mem::AllocSystem(s_HeaderBytes);
            std::memset(HostPtr(s_UpHeader), 0, s_HeaderBytes);
            W32(s_UpHeader + s_ResCommon, 1); // a vertex buffer, one reference
        }
        bytes = std::min(bytes, s_UpHalf);
        uint32_t room = (bytes + 63) & ~63u;
        uint32_t pos = s_UpPos + room > s_UploadRingBytes ? 0 : s_UpPos;
        // the halves the last copy ended in and this one ends in
        uint32_t from = s_UpPos ? (s_UpPos - 1) / s_UpHalf : 1;
        uint32_t to = (pos + room - 1) / s_UpHalf;
        if (to != from)
        {
            s_UpFence[from] = s_Backend->Fence();
            s_Backend->WaitFence(s_UpFence[to]);
        }
        std::memcpy(HostPtr(s_UploadRingAddress + pos), src, bytes);
        s_UpPos = pos + room;
        W32(s_UpHeader + s_ResData, mem::PhysicalFromVirtual(s_UploadRingAddress + pos));
        return s_UpHeader;
    }

    void drawUp(uint32_t prim, uint32_t count, const void* vertices, uint32_t stride)
    {
        if (!s_Backend || !count || !stride)
            return;
        syncDeferred();
        auto stream = s_State.streams[0];
        s_State.streams[0] = { upVertices(vertices, count * stride), stride };
        s_Backend->Draw(s_State, prim, 0, count, nullptr);
        s_State.streams[0] = stream;
    }

    // bytes per vertex of the bound format: stream 0 of the FVF or of the shader's declaration
    uint32_t vertexBytes()
    {
        if (s_State.vs_handle & 1)
            return s_State.vs ? s_State.vs->stream_stride[0] : 0;
        gpu::VertexShader fvf;
        gpu::FvfInputs(s_State.vs_handle, fvf);
        return fvf.stream_stride[0];
    }

    uint32_t s_PushBegin = 0;
} // namespace

// Begin/End immediate mode. Titles inline Begin and the vertex data calls, so their commands are read from the
// scratch buffer.
namespace d3d
{
    namespace
    {
        // push buffer methods: begin/end, inline vertices, vertex data of 2 floats, 4 bytes and 4 floats per slot
        constexpr uint32_t s_MBeginEnd = 0x17FC;
        constexpr uint32_t s_MInlineArray = 0x1818;
        constexpr uint32_t s_MVertexData2F = 0x1880;
        constexpr uint32_t s_MVertexData2FEnd = 0x1900;
        constexpr uint32_t s_MVertexData4UB = 0x1940;
        constexpr uint32_t s_MVertexData4UBEnd = 0x1980;
        constexpr uint32_t s_MVertexData4F = 0x1A00;
        constexpr uint32_t s_MVertexData4FEnd = 0x1B00;

        constexpr uint32_t s_ImSlots = 16;
        constexpr uint32_t s_ImFloats = s_ImSlots * 4;

        uint32_t s_ImPrim = 0;           // open primitive
        uint32_t s_ImMask = 0;           // slots it wrote
        float s_ImAttr[s_ImFloats];      // 16 slots of x y z w
        std::vector<float> s_ImVertices; // every slot per vertex

        // draws the open primitive: the slots it wrote are FLOAT4 inputs of the bound program, or of the fixed pipeline
        void endPrimitive()
        {
            struct Made
            {
                std::shared_ptr<gpu::VertexShader> From;
                std::shared_ptr<gpu::VertexShader> Vs;
            };

            // the render thread tells shaders apart by pointer: one object per program and slot set, the program kept alive
            static std::map<std::pair<gpu::VertexShader*, uint32_t>, Made> s_Made;
            static std::vector<float> s_Packed;
            uint32_t prim = s_ImPrim;
            uint32_t count = uint32_t(s_ImVertices.size() / s_ImFloats);
            uint32_t handle = s_State.vs_handle;
            s_ImPrim = 0;
            if (!prim || !count)
                return;
            bool pretransformed = !(handle & 1) && (handle & 0xE) == 4; // D3DFVF_XYZRHW
            if (pretransformed)
                LOG_FIRST(1, "d3d: pretransformed immediate mode vertices are not supported");
            auto bound = s_State.vs;
            auto from = handle & 1 ? bound : nullptr;
            Made& m = s_Made[{ from.get(), s_ImMask }];
            if (!m.Vs)
            {
                m.From = from;
                m.Vs = std::make_shared<gpu::VertexShader>();
                if (from)
                {
                    m.Vs->program = from->program;
                    m.Vs->program_type = from->program_type;
                }
                for (uint32_t s = 0; s < s_ImSlots; s++)
                {
                    if (!(s_ImMask >> s & 1))
                        continue;
                    m.Vs->inputs[s] = { 0, m.Vs->stream_stride[0], 0x42 }; // FLOAT4
                    m.Vs->stream_stride[0] += 16;
                }
            }
            s_Packed.clear();
            for (uint32_t v = 0; v < count; v++)
            {
                for (uint32_t s = 0; s < s_ImSlots; s++)
                {
                    const float* slot = &s_ImVertices[v * s_ImFloats + s * 4];
                    if (s_ImMask >> s & 1)
                        s_Packed.insert(s_Packed.end(), slot, slot + 4);
                }
            }
            s_State.vs = m.Vs;
            s_State.vs_handle = handle | 1;
            drawUp(prim, count, s_Packed.data(), m.Vs->stream_stride[0]);
            s_State.vs = bound;
            s_State.vs_handle = handle;
        }

        // one value of a method: begin/end opens or draws the primitive, vertex data fills a slot
        void applyImmediateMethod(uint32_t m, uint32_t v)
        {
            float f;
            float* a = s_ImAttr;
            bool last = true; // the slot's last component
            std::memcpy(&f, &v, 4);
            if (m == s_MBeginEnd)
            { // 0 ends
                if (v)
                {
                    s_ImPrim = v;
                    s_ImMask = 0;
                    s_ImVertices.clear();
                }
                else
                {
                    endPrimitive();
                }
                return;
            }
            if (m >= s_MVertexData2F && m < s_MVertexData2FEnd)
            { // 2 floats, z = 0 and w = 1
                a += (m - s_MVertexData2F) / 8 * 4;
                last = (m - s_MVertexData2F) / 4 & 1;
                a[last] = f;
                a[2] = 0;
                a[3] = 1;
            }
            else if (m >= s_MVertexData4UB && m < s_MVertexData4UBEnd)
            { // 4 bytes
                a += (m - s_MVertexData4UB) / 4 * 4;
                for (int c = 0; c < 4; c++) a[c] = (v >> c * 8 & 0xFF) / 255.0f;
            }
            else if (m >= s_MVertexData4F && m < s_MVertexData4FEnd)
            { // 4 floats
                uint32_t component = (m - s_MVertexData4F) / 4 & 3;
                a += (m - s_MVertexData4F) / 16 * 4;
                last = component == 3;
                a[component] = f;
            }
            else
            {
                return;
            }
            if (!s_ImPrim)
                return;
            s_ImMask |= 1u << (a - s_ImAttr) / 4;
            // slot 0, the position, completes a vertex
            if (a == s_ImAttr && last)
                s_ImVertices.insert(s_ImVertices.end(), s_ImAttr, s_ImAttr + s_ImFloats);
        }

        // reads the commands pushed since the last call: vertex data between a begin and an end is drawn, the rest is skipped
        void walk(uint32_t end)
        {
            if (!s_Walk || end < s_Walk || end > s_ScratchPush + s_ScratchSize)
                return;
            for (uint32_t p = s_Walk; p + 4 <= end;)
            {
                // count in bits 18 to 28, bit 30 keeps the method for every value
                uint32_t head = R32(p);
                uint32_t method = head & 0x1FFC;
                uint32_t n = (head >> 18) & 0x7FF;
                p += 4;
                if ((head & 0xA0030003) || n * 4 > end - p)
                    break; // anything but a method header
                for (uint32_t i = 0; i < n; i++, p += 4)
                {
                    uint32_t m = head & 0x40000000 ? method : method + i * 4;
                    applyImmediateMethod(m, R32(p));
                }
            }
            s_Walk = end;
        }
    } // namespace
} // namespace d3d

HLE_STDCALL(D3DDevice_DrawVerticesUP, 4)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    drawUp(a[0], a[1], HostPtr(a[2]), a[3]);
    return 0;
}

static void DrawPushedPrimitive(uint32_t prim, const std::vector<uint32_t>& vertices)
{
    uint32_t stride = vertexBytes();
    uint32_t bytes = uint32_t(vertices.size()) * 4;
    if (stride && bytes % stride == 0)
    {
        drawUp(prim, bytes / stride, vertices.data(), stride);
    }
    else
    {
        LOG_FIRST(8, "d3d: EndPush primitive %u dropped, %u bytes of vertices of %u", prim, bytes, stride);
    }
}

// BeginPush(dwords) hands out room for raw hardware commands, EndPush(end) runs what the title wrote there:
// a primitive between two begin/end writes with its vertices inline, any other method as a simple state.
HLE_STDCALL(D3DDevice_BeginPush, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    s_PushBegin = scratchPush(a[0] * 4);
    return s_PushBegin;
}

HLE_STDCALL(D3DDevice_EndPush, 1)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    static std::vector<uint32_t> s_Vertices;
    uint32_t prim = 0;
    uint32_t end = a[0];
    for (uint32_t p = s_PushBegin; s_PushBegin && p + 4 <= end;)
    {
        // count in bits 18 to 28, bit 30 keeps the method for every value
        uint32_t head = R32(p);
        uint32_t method = head & 0x1FFC;
        uint32_t n = (head >> 18) & 0x7FF;
        p += 4;
        if ((head & 0xA0030003) || n * 4 > end - p)
        { // anything but a method header
            LOG_FIRST(8, "d3d: EndPush stops at command %08X, %u bytes before the end", head, end - p);
            break;
        }
        for (uint32_t i = 0; i < n; i++, p += 4)
        {
            uint32_t m = head & 0x40000000 ? method : method + i * 4;
            uint32_t v = R32(p);
            if (m == s_MInlineArray)
            {
                if (prim)
                    s_Vertices.push_back(v);
            }
            else if (m != s_MBeginEnd)
            {
                if (m >> 2 < s_State.simple.size())
                    s_State.simple[m >> 2] = v;
            }
            else if (v)
            {
                prim = v;
                s_Vertices.clear();
            }
            else if (prim)
            {
                DrawPushedPrimitive(prim, s_Vertices);
                prim = 0;
            }
        }
    }
    s_PushBegin = 0;
    scratchPush();
    return a[0];
}

// frame buffer compression tiles are the console's memory controller's business
HLE_STDCALL(D3DDevice_SetTile, 2)
{
    return 0;
}

HLE_STDCALL(D3DDevice_Begin, 1)
{
    LOG_FIRST(4, "d3d: Begin/End immediate mode is not supported");
    return 0;
}

// the library's End pushes the end of the primitive, here it is drawn
HLE_STDCALL(D3DDevice_End, 0)
{
    XDK_REQUIRE("d3d", XDK_KEY(CDevice_Flags));
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    walk(dev(s_DevPush));
    endPrimitive();
    setDev(XDK_CDevice_Flags, dev(XDK_CDevice_Flags) & ~0x1800u);
    return 0;
}

// [[hook]] behind an End the title inlined
void EndImmediate(X86Context&, uint8_t*)
{
    std::lock_guard<std::recursive_mutex> lock(s_Lock);
    walk(dev(s_DevPush));
}
