// held scene, presentation canvases, clears and copies
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

        // a guest rect scaled to the target and clamped to it
        D3D12_RECT scaledRect(const Target& t, int x0, int y0, int x1, int y1)
        {
            const float sx = float(t.w) / t.gw, sy = float(t.h) / t.gh;
            return { std::clamp<LONG>(LONG(x0 * sx), 0, t.w), std::clamp<LONG>(LONG(y0 * sy), 0, t.h),
                     std::clamp<LONG>(LONG(x1 * sx), 0, t.w), std::clamp<LONG>(LONG(y1 * sy), 0, t.h) };
        }

        // CopyRects' guest lists: src_rects RECTs, dst_points POINTs, all int32
        constexpr uint32_t s_GuestRectBytes = 16;

        constexpr uint32_t s_RectLeft = 0;
        constexpr uint32_t s_RectTop = 4;
        constexpr uint32_t s_RectRight = 8;
        constexpr uint32_t s_RectBottom = 12;
        constexpr uint32_t s_GuestPointBytes = 8;
        constexpr uint32_t s_PointX = 0;
        constexpr uint32_t s_PointY = 4;

        struct GuestRect
        {
            int32_t Left;
            int32_t Top;
            int32_t Right;
            int32_t Bottom;
        };

        struct GuestPoint
        {
            int32_t X;
            int32_t Y;
        };

        GuestRect readGuestRect(uint32_t rects, uint32_t i)
        {
            uint32_t r = rects + i * s_GuestRectBytes;
            GuestRect g;
            g.Left = int32_t(kernel::R32(r + s_RectLeft));
            g.Top = int32_t(kernel::R32(r + s_RectTop));
            g.Right = int32_t(kernel::R32(r + s_RectRight));
            g.Bottom = int32_t(kernel::R32(r + s_RectBottom));
            return g;
        }

        GuestPoint readGuestPoint(uint32_t points, uint32_t i)
        {
            uint32_t p = points + i * s_GuestPointBytes;
            GuestPoint g;
            g.X = int32_t(kernel::R32(p + s_PointX));
            g.Y = int32_t(kernel::R32(p + s_PointY));
            return g;
        }

        // a drawn copy's rect in guest pixels: the source corners and where it lands
        struct DrawnRect
        {
            float X0 = 0;
            float Y0 = 0;
            float X1 = 0;
            float Y1 = 0;
            float Dx = 0;
            float Dy = 0;
        };

        // without dst_points the rect lands where it is
        DrawnRect readDrawnRect(uint32_t src_rects, uint32_t dst_points, uint32_t i)
        {
            GuestRect g = readGuestRect(src_rects, i);
            DrawnRect r;
            r.X0 = float(g.Left);
            r.Y0 = float(g.Top);
            r.X1 = float(g.Right);
            r.Y1 = float(g.Bottom);
            r.Dx = r.X0;
            r.Dy = r.Y0;
            if (dst_points)
            {
                GuestPoint p = readGuestPoint(dst_points, i);
                r.Dx = float(p.X);
                r.Dy = float(p.Y);
            }
            return r;
        }

        // a guest coordinate read as unsigned, times the host scale
        UINT scaleUnsigned(int32_t v, float sc)
        {
            return UINT(uint32_t(v) * sc);
        }

        // a drawn copy's taps round down a ratio a hair over a whole number
        constexpr float s_TapsSlack = 1e-3f;

    } // namespace

    void D3D12Backend::releaseHeldScene()
    {
        if (m_HeldScene)
            currentFrame().Garbage.push_back(m_HeldScene);
        if (m_HoldCanvas.res)
        {
            currentFrame().Garbage.push_back(m_HoldCanvas.res);
            m_FreeRTV.push_back(m_HoldCanvas.view);
        }
        if (m_HoldCanvas.fb)
            deferRelease(std::move(m_HoldCanvas.fb));
        m_HeldScene.Reset();
        m_HoldCanvas = {};
        m_Holding = m_HoldOverlay = false;
        m_HoldCanvasFrame = UINT64_MAX;
        m_BoundRt = m_BoundDs = nullptr;
    }

    D3D12_VIEWPORT D3D12Backend::presentationViewport() const
    {
        const auto bounds = blackout::PresentationArea::fit(float(m_BbW), float(m_BbH), app::WindowOutput::aspect());
        return { bounds.Left, bounds.Top, bounds.Width, bounds.Height, 0, 1 };
    }

    bool D3D12Backend::configureCanvas(Target& canvas, std::uint32_t w, std::uint32_t h, std::uint32_t samples, D3D12_RESOURCE_FLAGS flags)
    {
        if (canvas.res && canvas.w == w && canvas.h == h && sampleCount(canvas) == samples)
            return true;
        auto desc = texture2DDesc(canvas.fmt, w, h);
        desc.SampleDesc.Count = samples;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | flags;
        D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
        ComPtr<ID3D12Resource> output;
        if (FAILED(m_Dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&output))))
            return false;
        if (!canvas.res)
        {
            if (m_FreeRTV.empty())
                return false;
            canvas.view = m_FreeRTV.back();
            m_FreeRTV.pop_back();
        }
        if (canvas.res)
            deferRelease(std::move(canvas.res));
        if (canvas.fb)
            deferRelease(std::move(canvas.fb));
        canvas.res = std::move(output);
        canvas.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        canvas.w = w;
        canvas.h = h;
        m_Dev->CreateRenderTargetView(canvas.res.Get(), nullptr, targetView(canvas));
        return true;
    }

    void D3D12Backend::releaseAlternate(PresentationSurface& storage)
    {
        auto& alternate = storage.Alternate;
        if (alternate.res)
        {
            m_FreeRTV.push_back(alternate.view);
            deferRelease(std::move(alternate.res));
        }
        if (alternate.fb)
            deferRelease(std::move(alternate.fb));
    }

    ID3D12Resource* D3D12Backend::sceneBackground(Target& target, D3D12_RESOURCE_STATES*& state)
    {
        auto* source = flat(target, state);
        if (source && m_SceneEffect && m_ScenePending)
        {
            transition(source, *state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            auto* filtered = applyFrameEffect(source, target.fmt, target.w, target.h);
            if (filtered != source)
                state = &m_EffectTargets.back().State;
            m_ScenePending = false;
            return filtered;
        }
        return source;
    }

    bool D3D12Backend::exchangeSurface(Target& target, PresentationSurface& storage, bool discard)
    {
        if (!discard)
        {
            D3D12_RESOURCE_STATES* state;
            auto* source = storage.Presenting ? flat(target, state) : sceneBackground(target, state);
            if (!source)
                return false;
            copyToCanvas(source, *state, storage.Alternate);
        }
        storage.exchange(target);
        m_BoundRt = m_BoundDs = nullptr;
        return true;
    }

    void D3D12Backend::selectSurfaceDensity(Target& target, bool foreground, bool discard)
    {
        // the interface is about to be drawn: the scene under it is finished
        if (foreground)
            upscale(target);
        const auto existing = m_PresentationSurfaces.find(&target);
        if (!foreground)
        {
            if (existing != m_PresentationSurfaces.end() && existing->second.Presenting)
                exchangeSurface(target, existing->second, discard);
            return;
        }
        const auto viewport = presentationViewport();
        const auto width = std::uint32_t(std::max(1.f, viewport.Width));
        const auto height = std::uint32_t(std::max(1.f, viewport.Height));
        const auto samples = m_IncludeForeground ? m_MSAA : 1u;
        if (existing != m_PresentationSurfaces.end() && existing->second.Presenting)
        {
            if (width == target.w && height == target.h && sampleCount(target) == samples)
                return;
            if (!exchangeSurface(target, existing->second, discard))
                return;
        }
        const bool filterScene = m_SceneEffect && m_ScenePending;
        if (target.w >= width && target.h >= height && sampleCount(target) == samples && !filterScene)
            return;
        auto& storage = m_PresentationSurfaces[&target];
        if (m_Presents < storage.RetryFrame)
            return;
        storage.Alternate.fmt = target.fmt;
        if (!configureCanvas(storage.Alternate, width, height, samples) || !exchangeSurface(target, storage, discard))
            storage.RetryFrame = m_Presents + 60;
    }

    void D3D12Backend::drawOverHeldScene(const State& s, bool enabled)
    {
        m_HoldOverlay = enabled;
        if (!enabled || !m_HoldRequested)
            return;
        if (!m_HeldScene)
        {
            Target* scene = findTarget(s.rt, false);
            if (!scene || !scene->res)
                return;
            upscale(*scene);
            D3D12_RESOURCE_STATES* state;
            auto* source = sceneBackground(*scene, state);
            if (!source)
                return;
            D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
            auto desc = source->GetDesc();
            desc.Flags = D3D12_RESOURCE_FLAG_NONE;
            if (FAILED(m_Dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_HeldScene))))
                return;
            transition(source, *state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            m_Cl->CopyResource(m_HeldScene.Get(), source);
            m_HeldSceneState = D3D12_RESOURCE_STATE_COPY_DEST;
            m_HoldCanvas.fmt = scene->fmt;
            m_HoldCanvas.gw = scene->gw;
            m_HoldCanvas.gh = scene->gh;
        }
        const auto viewport = presentationViewport();
        const auto width = std::uint32_t(std::max(1.f, viewport.Width)), height = std::uint32_t(std::max(1.f, viewport.Height));
        const auto samples = m_IncludeForeground ? m_MSAA : 1u;
        if (m_HoldCanvas.w != width || m_HoldCanvas.h != height || (m_HoldCanvas.res && sampleCount(m_HoldCanvas) != samples))
            m_HoldCanvasFrame = UINT64_MAX;
        if (!configureCanvas(m_HoldCanvas, width, height, samples) && !m_HoldCanvas.res)
        {
            releaseHeldScene();
            return;
        }
        m_Holding = true;
        if (m_HoldCanvasFrame == m_Presents)
            return;
        m_HoldCanvasFrame = m_Presents;
        copyToCanvas(m_HeldScene.Get(), m_HeldSceneState, m_HoldCanvas);
    }

    void D3D12Backend::copyToCanvas(ID3D12Resource* source, D3D12_RESOURCE_STATES& state, Target& canvas)
    {
        const auto desc = source->GetDesc();
        if (desc.Width == canvas.w && desc.Height == canvas.h && desc.Format == canvas.fmt && sampleCount(canvas) == 1)
        {
            transition(source, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            transition(canvas.res.Get(), canvas.state, D3D12_RESOURCE_STATE_COPY_DEST);
            m_Cl->CopyResource(canvas.res.Get(), source);
        }
        else
        {
            transition(source, state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            transition(canvas.res.Get(), canvas.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            setBlitTarget(targetView(canvas), canvas.w, canvas.h);
            const float uv[]{ 0, 0, 1, 1 };
            blit(source, canvas.fmt, uv, { .Alpha = true, .RTV = canvas.fmt, .Samples = sampleCount(canvas) });
        }
        m_BoundRt = m_BoundDs = nullptr;
    }

    // rs: the rects buffer, reused across targets
    void D3D12Backend::clearTarget(Target& t, const State& s, const ClearArgs& c, std::vector<D3D12_RECT>& rs)
    {
        rs.clear();
        if (c.Count && c.Rects)
        {
            for (uint32_t i = 0; i < c.Count; i++)
            {
                int32_t r[4];
                std::memcpy(r, c.Rects + size_t(i) * sizeof(r), sizeof(r));
                rs.push_back(scaledRect(t, r[0], r[1], r[2], r[3]));
            }
        }
        else
        {
            const auto& v = s.viewport;
            rs.push_back(scaledRect(t, int(v.x), int(v.y), int(v.x + v.w), int(v.y + v.h)));
        }
        if (t.depth)
        {
            transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            D3D12_CLEAR_FLAGS cf = D3D12_CLEAR_FLAGS(((c.Flags & kClearZ) ? D3D12_CLEAR_FLAG_DEPTH : 0) | ((c.Flags & kClearStencil) ? D3D12_CLEAR_FLAG_STENCIL : 0));
            m_Cl->ClearDepthStencilView(cpu(m_DSVHeap.Get(), t.view, m_DSVInc), cf, std::clamp(c.Z, 0.0f, 1.0f), UINT8(c.Stencil), UINT(rs.size()), rs.data());
        }
        else
        {
            // pixels the CPU wrote before this clear go in first, a later upload would paint over the clear
            if (latchCPUWrite(t))
                uploadTarget(t, s.rt);
            transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            float col[4];
            color(c.Color, col);
            m_Cl->ClearRenderTargetView(cpu(m_RTVHeap.Get(), t.view, m_RTVInc), col, UINT(rs.size()), rs.data());
        }
        t.drawn = true;
    }

    void D3D12Backend::Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil)
    {
        if (flags & s_ClearRepeatFrame)
        {
            m_RepeatFrame = true;
            return;
        }
        if (flags & s_ClearSceneHold)
        {
            m_HoldRequested = color != 0;
            if (!m_HoldRequested && m_Holding)
                releaseHeldScene();
            return;
        }
        if (flags & s_ClearOverlay)
        {
            drawOverHeldScene(s, color != 0);
            return;
        }
        if (flags & s_ClearForeground)
        {
            m_ForegroundTarget = color ? s.rt.data : 0;
            if (m_Trace)
                m_Trace->event({ color ? blackout::TraceEventKind::ForegroundBegin : blackout::TraceEventKind::ForegroundEnd, s.rt.data, s.zs.data });
            return;
        }
        if (m_Holding)
            return;
        if (flags & s_ClearViewmodelDrawn)
        {
            traceMotion(true);
            return;
        }
        if (flags & s_ClearDrawList)
        {
            if (m_Trace)
                m_Trace->event({ blackout::TraceEventKind::DrawList, m_DrawList, s.rt.data, 0, color });
            m_DrawList = color;
            return;
        }
        if (flags & s_ClearScenePass)
        {
            blackout::SceneCamera camera;
            if (rects && count * 16 == sizeof(camera))
            {
                std::memcpy(&camera, rects, sizeof(camera));
                recordScenePasses(s, camera);
            }
            return;
        }
        PerfScope perf_clear{ FramePerf.Clear };
        if (m_Trace)
        {
            m_Trace->target(traceReadback(), s.rt.header ? mem::VirtualFromPhysical(s.rt.data) : 0);
            m_Trace->event({ blackout::TraceEventKind::Clear, s.rt.data, s.zs.data, flags, color, z });
        }
        Target* rt = (flags & kClearTarget) ? ensureTarget(s.rt, false) : nullptr;
        if (rt)
        {
            const bool whole = !count && !s.viewport.x && !s.viewport.y && s.viewport.w >= rt->gw && s.viewport.h >= rt->gh;
            selectSurfaceDensity(*rt, false, whole);
        }
        Target* ds = (flags & (kClearZ | kClearStencil)) ? ensureTarget(s.zs, true) : nullptr;
        uint32_t gw;
        uint32_t gh;
        SurfaceSize(rt ? s.rt : s.zs, gw, gh);
        std::vector<D3D12_RECT> rs;
        ClearArgs c{ .Count = count, .Rects = rects, .Flags = flags, .Color = color, .Z = z, .Stencil = stencil };
        for (Target* t : { rt, ds })
        {
            if (t)
                clearTarget(*t, s, c, rs);
        }
    }

    // one blit per rect: for formats that differ or a multisampled target
    void D3D12Backend::copyByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t, const CopyList& l)
    {
        transition(src_res, src_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE rh = cpu(m_RTVHeap.Get(), dst_t.view, m_RTVInc);
        m_Cl->OMSetRenderTargets(1, &rh, FALSE, nullptr);
        float src_scale = float(src_t.w) / src_t.gw;
        const float dst_scale = float(dst_t.w) / dst_t.gw, dstYScale = float(dst_t.h) / dst_t.gh;
        bool listed = l.Count && l.SrcRects;
        uint32_t n = listed ? l.Count : 1;
        for (uint32_t i = 0; i < n; i++)
        {
            float whole_w = float(std::min(src_t.gw, dst_t.gw));
            float whole_h = float(std::min(src_t.gh, dst_t.gh));
            DrawnRect r{ .X0 = 0, .Y0 = 0, .X1 = whole_w, .Y1 = whole_h };
            if (listed)
                r = readDrawnRect(l.SrcRects, l.DstPoints, i);
            if (r.X1 <= r.X0 || r.Y1 <= r.Y0)
                continue;
            D3D12_VIEWPORT vp{ r.Dx * dst_scale, r.Dy * dstYScale, (r.X1 - r.X0) * dst_scale, (r.Y1 - r.Y0) * dstYScale,
                               0, 1 };
            LONG right = std::min(LONG(vp.TopLeftX + vp.Width), LONG(dst_t.w));
            LONG bottom = std::min(LONG(vp.TopLeftY + vp.Height), LONG(dst_t.h));
            D3D12_RECT scissor{ LONG(vp.TopLeftX), LONG(vp.TopLeftY), right, bottom };
            if (scissor.right <= scissor.left || scissor.bottom <= scissor.top)
                continue;
            m_Cl->RSSetViewports(1, &vp);
            m_Cl->RSSetScissorRects(1, &scissor);
            float uv[4] = { r.X0 / src_t.gw, r.Y0 / src_t.gh, (r.X1 - r.X0) / src_t.gw, (r.Y1 - r.Y0) / src_t.gh };
            uint32_t taps = uint32_t(std::ceil(std::max(src_scale / dst_scale, 1.0f) - s_TapsSlack));
            BlitOptions o{ .Alpha = true, .Taps = taps, .RTV = dst_t.fmt, .Samples = sampleCount(dst_t) };
            blit(src_res, src_t.fmt, uv, o);
        }
        dst_t.drawn = true;
        m_BoundRt = m_BoundDs = nullptr;
    }

    // one CopyTextureRegion per rect, clamped to both targets
    void D3D12Backend::copyByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t, const CopyList& l)
    {
        transition(src_res, src_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION dl{ dst_t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
        D3D12_TEXTURE_COPY_LOCATION sl{ src_res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
        const float dst_scale = float(dst_t.w) / dst_t.gw, dstYScale = float(dst_t.h) / dst_t.gh;
        bool listed = l.Count && l.SrcRects;
        uint32_t n = listed ? l.Count : 1;
        for (uint32_t i = 0; i < n; i++)
        {
            D3D12_BOX b{ 0, 0, 0, std::min(src_t.w, dst_t.w), std::min(src_t.h, dst_t.h), 1 };
            uint32_t dx = 0;
            uint32_t dy = 0;
            if (listed)
            {
                GuestRect r = readGuestRect(l.SrcRects, i);
                b.left = scaleUnsigned(r.Left, dst_scale);
                b.top = scaleUnsigned(r.Top, dstYScale);
                b.right = std::min(scaleUnsigned(r.Right, dst_scale), src_t.w);
                b.bottom = std::min(scaleUnsigned(r.Bottom, dstYScale), src_t.h);
                dx = b.left;
                dy = b.top;
                if (l.DstPoints)
                {
                    GuestPoint p = readGuestPoint(l.DstPoints, i);
                    dx = scaleUnsigned(p.X, dst_scale);
                    dy = scaleUnsigned(p.Y, dstYScale);
                }
            }
            if (b.right <= b.left || b.bottom <= b.top || dx >= dst_t.w || dy >= dst_t.h)
                continue;
            b.right = std::min<UINT>(b.right, b.left + dst_t.w - dx);
            b.bottom = std::min<UINT>(b.bottom, b.top + dst_t.h - dy);
            m_Cl->CopyTextureRegion(&dl, dx, dy, 0, &sl, &b);
        }
        dst_t.drawn = true;
        m_BoundRt = m_BoundDs = nullptr;
    }

    void D3D12Backend::Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points)
    {
        if (m_Holding && !m_HoldOverlay)
            return;
        PerfScope perf_copy{ FramePerf.Copy };
        Target* src_t = findTarget(src, false);
        if (m_Trace)
            m_Trace->event({ blackout::TraceEventKind::Copy, src.data, dst.data, 0, 0, 0, src_t != nullptr, src_t && src_t->drawn });
        // pixels the CPU made: the copy happens in memory, textures and targets pick it up from there
        if (!src_t || !src_t->drawn)
        {
            if (!CopySurfaceMemory(src, dst, count, src_rects, dst_points))
            {
                LOG_FIRST(8, "d3d12: CopyRects %08X to %08X skipped", src.data, dst.data);
            }
            else if (Target* dst_t = findTarget(dst, false))
            {
                uploadTarget(*dst_t, dst);
            }
            return;
        }
        Target* dst_t = ensureTarget(dst, false);
        if (!dst_t || src_t == dst_t)
            return;
        D3D12_RESOURCE_STATES* st;
        ID3D12Resource* from = flat(*src_t, st);
        if (!from)
            return;
        CopyList l{ .Count = count, .SrcRects = src_rects, .DstPoints = dst_points };
        const bool sameDensity = std::uint64_t(src_t->w) * dst_t->gw == std::uint64_t(dst_t->w) * src_t->gw && std::uint64_t(src_t->h) * dst_t->gh == std::uint64_t(dst_t->h) * src_t->gh;
        if (!sameDensity || src_t->fmt != dst_t->fmt || sampleCount(*dst_t) > 1)
        {
            // formats differ, or a multisampled target takes no copy: drawn across
            copyByDraw(*src_t, from, *st, *dst_t, l);
            return;
        }
        copyByRegion(*src_t, from, *st, *dst_t, l);
        if (m_Trace)
            m_Trace->image(traceReadback(), traceTarget(dst_t), "copy", 1.f);
    }

} // namespace gpu::d3d12
