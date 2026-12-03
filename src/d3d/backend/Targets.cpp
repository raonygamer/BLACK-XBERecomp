// render targets mirrored from guest surfaces, and the full screen passes between them
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

        const char* s_DepthHLSL = R"(
#ifdef MS
Texture2DMS<float> img : register(t0);
#else
Texture2D<float> img : register(t0);
#endif
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float psmain(O i) : SV_Depth {
#ifdef MS
    uint w, h, n;
    img.GetDimensions(w, h, n);
    return img.Load(int2(i.uv * float2(w, h)), 0);
#else
    return img.SampleLevel(ps, i.uv, 0);
#endif
}
)";

        // rows of a texture upload start D3D12_TEXTURE_DATA_PITCH_ALIGNMENT apart
        uint32_t uploadPitch(uint32_t row_bytes)
        {
            return (row_bytes + 255) & ~255u;
        }

        // the pixels the CPU changed since the last Sync, opaque, the rest 0; t.read takes them
        std::vector<uint8_t> latchCPUChanges(Target& t)
        {
            std::vector<uint8_t> px(t.read.size(), 0);
            uint32_t guest_pitch = guestPitch(t.gw);
            const uint8_t* guest = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
            for (uint32_t y = 0; y < t.gh; y++)
            {
                for (uint32_t x = 0; x < t.gw; x++)
                {
                    const uint8_t* c = guest + size_t(y) * guest_pitch + x * 4;
                    size_t i = (size_t(y) * t.gw + x) * 4;
                    if (!std::memcmp(c, &t.read[i], 4))
                        continue;
                    std::memcpy(&t.read[i], c, 4);
                    std::memcpy(&px[i], c, 3);
                    px[i + 3] = 255;
                }
            }
            return px;
        }

        // samplers_ key of the full screen passes' samplers, apart from the stage samplers' hashed keys
        constexpr uint64_t s_BlitSamplerKey = 0xB117;

    } // namespace

    // targets_ key of a surface's colour or depth target
    uint64_t targetMapKey(uint32_t data, bool depth)
    {
        return uint64_t(data) << 1 | (depth ? 1 : 0);
    }

    // a resized target gives back its view and its resources
    void D3D12Backend::releaseTarget(std::unordered_map<uint64_t, Target>::iterator it)
    {
        if (auto alternate = m_PresentationSurfaces.find(&it->second); alternate != m_PresentationSurfaces.end())
        {
            releaseAlternate(alternate->second);
            m_PresentationSurfaces.erase(alternate);
        }
        if (m_BoundRt == &it->second || m_BoundDs == &it->second)
            m_BoundRt = m_BoundDs = nullptr;
        if (m_World.Colour == &it->second || m_World.Depth == &it->second)
            m_World = {};
        (it->second.depth ? m_FreeDSV : m_FreeRTV).push_back(it->second.view);
        currentFrame().Garbage.push_back(it->second.res);
        if (it->second.fb)
            currentFrame().Garbage.push_back(it->second.fb);
        m_Targets.erase(it);
    }

    // the host texture of a new target at render scale; the scene and its depth multisampled
    bool D3D12Backend::createTargetResource(Target& t)
    {
        t.w = std::max(1u, uint32_t(std::lround(t.gw * m_Scale)));
        t.h = std::max(1u, uint32_t(std::lround(t.gh * m_Scale)));
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC td = texture2DDesc(DXGI_FORMAT_UNKNOWN, t.w, t.h);
        // the game's small maps and blur chain stay as they are
        td.SampleDesc.Count = t.gw == m_GuestW && t.gh == m_GuestH ? m_MSAA : 1;
        D3D12_CLEAR_VALUE cv{};
        if (t.depth)
        {
            td.Format = DXGI_FORMAT_R24G8_TYPELESS;
            td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            cv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            cv.DepthStencil.Depth = 1;
            t.state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        }
        else
        {
            td.Format = t.fmt;
            td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            cv.Format = td.Format;
            t.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        }
        if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, t.state, &cv, IID_PPV_ARGS(&t.res))))
        {
            LOGE("d3d12: no %ux%u target with %u samples", t.w, t.h, td.SampleDesc.Count);
            return false;
        }
        return true;
    }

    // a view from the free pool, cleared; false when the pool is empty
    bool D3D12Backend::createTargetView(Target& t)
    {
        auto& pool = t.depth ? m_FreeDSV : m_FreeRTV;
        if (pool.empty())
            return false;
        t.view = pool.back();
        pool.pop_back();
        if (t.depth)
        {
            D3D12_DEPTH_STENCIL_VIEW_DESC dv{};
            dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            bool ms = sampleCount(t) > 1;
            dv.ViewDimension = ms ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
            m_Dev->CreateDepthStencilView(t.res.Get(), &dv, cpu(m_DSVHeap.Get(), t.view, m_DSVInc));
            float one = 1;
            m_Cl->ClearDepthStencilView(cpu(m_DSVHeap.Get(), t.view, m_DSVInc), D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, one, 0, 0, nullptr);
        }
        else
        {
            m_Dev->CreateRenderTargetView(t.res.Get(), nullptr, cpu(m_RTVHeap.Get(), t.view, m_RTVInc));
            float black[4] = { 0, 0, 0, 0 };
            m_Cl->ClearRenderTargetView(cpu(m_RTVHeap.Get(), t.view, m_RTVInc), black, 0, nullptr);
        }
        return true;
    }

    D3D12Backend::TargetSlot D3D12Backend::findTargetSlot(const Surface& s, bool depth)
    {
        TargetSlot slot;
        slot.Data = mem::VirtualFromPhysical(s.data);
        slot.Key = targetMapKey(slot.Data, depth);
        SurfaceSize(s, slot.Gw, slot.Gh);
        slot.It = m_Targets.find(slot.Key);
        slot.Sized = slot.It != m_Targets.end() && slot.It->second.gw == slot.Gw && slot.It->second.gh == slot.Gh;
        return slot;
    }

    // the surface's target at its size, null when there is none
    Target* D3D12Backend::findTarget(const Surface& s, bool depth)
    {
        if (!s.header)
            return nullptr;
        TargetSlot slot = findTargetSlot(s, depth);
        if (!slot.Sized)
            return nullptr;
        return &slot.It->second;
    }

    // the surface's target, made again at its size when that changed
    Target* D3D12Backend::ensureTarget(const Surface& s, bool depth)
    {
        if (!s.header)
            return nullptr;
        TargetSlot slot = findTargetSlot(s, depth);
        if (slot.Sized)
            return &slot.It->second;
        if (slot.It != m_Targets.end())
            releaseTarget(slot.It);
        Target t;
        t.depth = depth;
        t.gw = slot.Gw;
        t.gh = slot.Gh;
        if (!createTargetResource(t))
            return nullptr;
        FramePerf.Targets++;
        // an empty pool drops the new resource with t
        if (!createTargetView(t))
            return nullptr;
        t.data = slot.Data;
        t.bytes = guestPitch(slot.Gw) * slot.Gh;
        if (depth)
            t.bytes = slot.Gw * slot.Gh * 4;
        t.epoch = DirtyEpoch(slot.Data);
        t.sig = memSig(slot.Data, t.bytes);
        Target& ref = m_Targets[slot.Key];
        ref = std::move(t);
        return &ref;
    }

    // the sample count the adapter has for the scene's formats, the one asked for or the next under it
    uint32_t D3D12Backend::samples(uint32_t want)
    {
        uint32_t n = std::clamp(want, 1u, 8u);
        auto has = [&](DXGI_FORMAT f)
        {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q{ f, n };
            HRESULT hr = m_Dev->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof(q));
            return SUCCEEDED(hr) && q.NumQualityLevels;
        };
        while (n > 1 && !(has(BGRA) && has(DXGI_FORMAT_D24_UNORM_S8_UINT))) n--;
        LOGI("d3d12: MSAA %ux (asked %u)", n, want);
        return n;
    }

    uint32_t simpleState(const State& s, uint32_t method)
    {
        return s.simple[method >> 2];
    }

    bool D3D12Backend::bindTargets(const State& s)
    {
        if (m_Holding && m_HoldOverlay)
        {
            transition(m_HoldCanvas.res.Get(), m_HoldCanvas.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            auto handle = cpu(m_RTVHeap.Get(), m_HoldCanvas.view, m_RTVInc);
            m_Cl->OMSetRenderTargets(1, &handle, FALSE, nullptr);
            m_BoundRt = &m_HoldCanvas;
            m_BoundDs = nullptr;
            return true;
        }
        Target* rt = ensureTarget(s.rt, false);
        if (rt && rt->gw == m_GuestW && rt->gh == m_GuestH)
        {
            const bool depthIndependent = !s.rs[kRsStencilEnable] && (!s.rs[kRsZEnable] || (!simpleState(s, kMZWriteEnable) && cmp(simpleState(s, kMZFunc)) == D3D12_COMPARISON_FUNC_ALWAYS));
            selectSurfaceDensity(*rt, m_ForegroundTarget && s.rt.data == m_ForegroundTarget && depthIndependent, false);
        }
        Target* ds = s.rs[kRsZEnable] || s.rs[kRsStencilEnable] ? ensureTarget(s.zs, true) : nullptr;
        if (rt && ds && (rt->w != ds->w || rt->h != ds->h || sampleCount(*rt) != sampleCount(*ds)))
            ds = nullptr;
        if (!rt && !ds)
            return false;
        if (rt)
        {
            if (latchCPUWrite(*rt))
                uploadTarget(*rt, s.rt);
            transition(rt->res.Get(), rt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            rt->drawn = true;
        }
        if (ds)
        {
            transition(ds->res.Get(), ds->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            ds->drawn = true;
        }
        if (rt != m_BoundRt || ds != m_BoundDs)
        {
            D3D12_CPU_DESCRIPTOR_HANDLE rh = rt ? cpu(m_RTVHeap.Get(), rt->view, m_RTVInc) : D3D12_CPU_DESCRIPTOR_HANDLE{};
            D3D12_CPU_DESCRIPTOR_HANDLE dh = ds ? cpu(m_DSVHeap.Get(), ds->view, m_DSVInc) : D3D12_CPU_DESCRIPTOR_HANDLE{};
            m_Cl->OMSetRenderTargets(rt ? 1 : 0, rt ? &rh : nullptr, FALSE, ds ? &dh : nullptr);
            m_BoundRt = rt;
            m_BoundDs = ds;
        }
        return true;
    }

    // a depth buffer drawn as colour into another depth buffer's memory: copied as depth
    bool D3D12Backend::depthCopy(const State& s)
    {
        TextureDesc d;
        if (!s.rt.header || !s.textures[0] || !Describe(s.textures[0], d) || Format(d.format).depth || d.cube ||
            d.depth != 1)
        {
            return false;
        }
        auto di = m_Targets.find(targetMapKey(mem::VirtualFromPhysical(s.rt.data), true));
        auto si = m_Targets.find(targetMapKey(d.data, true));
        if (di == m_Targets.end() || si == m_Targets.end() || di == si)
            return false;
        Target& dst = di->second;
        Target& src = si->second;
        D3D12_RESOURCE_STATES* st;
        ID3D12Resource* from = flat(src, st);
        if (!from)
            return false;
        if (m_Trace)
            m_Trace->event({ blackout::TraceEventKind::DepthCopy, src.data, dst.data });
        transition(from, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        transition(dst.res.Get(), dst.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        if (!depthPass(from, 1, cpu(m_DSVHeap.Get(), dst.view, m_DSVInc), dst.w, dst.h, sampleCount(dst)))
            return false;
        dst.drawn = true;
        return true;
    }

    // depthPass's pipeline, kept in blit_psos_: writes depth only, always passing; null when it can't be made
    ID3D12PipelineState* D3D12Backend::ensureDepthCopyPipeline(bool ms, uint32_t samples)
    {
        auto& pso = m_BlitPsos[~(uint64_t(ms) | uint64_t(samples) << 1)];
        if (pso)
            return pso.Get();
        std::string hlsl = std::string(ms ? "#define MS\n" : "") + s_DepthHLSL;
        uint64_t hash;
        ID3DBlob* vs = compile(hlsl, "vs", "vs_5_0", hash);
        ID3DBlob* ps = compile(hlsl, "psmain", "ps_5_0", hash);
        if (!vs || !ps)
            return nullptr;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature = m_Root.Get();
        p.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
        p.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
        p.SampleMask = UINT_MAX;
        p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable = TRUE;
        p.DepthStencilState.DepthEnable = TRUE;
        p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
        p.SampleDesc.Count = samples;
        if (FAILED(m_Dev->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&pso))))
            return nullptr;
        return pso.Get();
    }

    // src's depth over the w x h depth target at dh, a multisampled src's first sample
    bool D3D12Backend::depthPass(ID3D12Resource* src, uint32_t src_samples, D3D12_CPU_DESCRIPTOR_HANDLE dh, uint32_t w, uint32_t h, uint32_t samples)
    {
        bool ms = src_samples > 1;
        ID3D12PipelineState* pso = ensureDepthCopyPipeline(ms, samples);
        if (!pso)
            return false;
        m_Cl->OMSetRenderTargets(0, nullptr, FALSE, &dh);
        setFullViewport(w, h);
        uint32_t slot = allocSRVSlots(1);
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        sv.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (!ms)
            sv.Texture2D.MipLevels = 1;
        m_Dev->CreateShaderResourceView(src, &sv, cpu(m_SRVHeap.Get(), slot, m_SRVInc));
        Alloc cb = upload(256, 256);
        drawFullScreen(pso, cb.GPU, slot);
        m_BoundRt = m_BoundDs = nullptr;
        return true;
    }

    // BGRA pixels into a new w x h texture, left as a shader resource
    ComPtr<ID3D12Resource> D3D12Backend::createPixelTexture(const std::vector<uint8_t>& px, uint32_t pitch, uint32_t w, uint32_t h)
    {
        ComPtr<ID3D12Resource> tex;
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC td = texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, w, h);
        m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
        uint32_t row = uploadPitch(w * 4);
        Alloc a = upload(uint64_t(row) * h, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        for (uint32_t y = 0; y < h; y++) std::memcpy(a.CPU + size_t(y) * row, &px[size_t(y) * pitch], w * 4);
        D3D12_TEXTURE_COPY_LOCATION dst{ tex.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
        D3D12_TEXTURE_COPY_LOCATION src{ a.Res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
        src.PlacedFootprint.Offset = a.Off;
        src.PlacedFootprint.Footprint = { DXGI_FORMAT_B8G8R8A8_UNORM, w, h, 1, row };
        m_Cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
        transition(tex.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return tex;
    }

    // CPU pixels of a color surface into its host target, scaled
    void D3D12Backend::uploadTarget(Target& t, const Surface& s)
    {
        FramePerf.Rtups++;
        TextureDesc d;
        if (!Describe(s.header, d) || Format(d.format).depth)
            return;
        std::vector<uint8_t> px;
        uint32_t pitch;
        // after a Sync only the pixels the CPU changed go over the picture, which stays at render scale
        bool over = !t.drawn && d.width == t.gw && d.height == t.gh && t.read.size() == size_t(t.gw) * t.gh * 4;
        if (over)
        {
            LOG_FIRST(4, "d3d12: CPU pixels drawn over target %08X", t.data);
            pitch = t.gw * 4;
            px = latchCPUChanges(t);
        }
        else
        {
            DecodeLevel(d, 0, 0, static_cast<const uint8_t*>(kernel::HostPtr(d.data)), nullptr, px, pitch);
        }
        ComPtr<ID3D12Resource> tex = createPixelTexture(px, pitch, d.width, d.height);
        transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        setBlitTarget(cpu(m_RTVHeap.Get(), t.view, m_RTVInc), t.w, t.h);
        float uv[4] = { 0, 0, 1, 1 };
        blit(tex.Get(), BGRA, uv, { .Alpha = true, .RTV = t.fmt, .Over = over, .Samples = sampleCount(t) });
        currentFrame().Garbage.push_back(tex);
        t.epoch = DirtyEpoch(t.data);
        t.sig = memSig(t.data, t.bytes);
    }

    // four clamp samplers: linear at slot 0, point at slots 1 to 3
    uint32_t D3D12Backend::ensureBlitSamplers()
    {
        uint64_t key = s_BlitSamplerKey;
        auto it = m_Samplers.find(key);
        uint32_t si;
        if (it == m_Samplers.end())
        {
            if (m_SmpUsed + 4 > SamplerCount)
            {
                m_Samplers.clear();
                m_SmpUsed = 0;
            }
            si = m_SmpUsed;
            m_SmpUsed += 4;
            for (int i = 0; i < 4; i++)
            {
                D3D12_SAMPLER_DESC sd{};
                sd.Filter = i == 0 ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
                sd.AddressU = sd.AddressV = sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                sd.MaxLOD = D3D12_FLOAT32_MAX;
                m_Dev->CreateSampler(&sd, cpu(m_SmpHeap.Get(), si + i, m_SmpInc));
            }
            m_Samplers[key] = si;
        }
        else
        {
            si = it->second;
        }
        return si;
    }

    // the full screen triangle: cb at b0 and b1, views at srv_slot; without a sampler slot ensureBlitSamplers gives it
    void D3D12Backend::drawFullScreen(ID3D12PipelineState* pso, D3D12_GPU_VIRTUAL_ADDRESS cb, uint32_t srv_slot, std::optional<uint32_t> sampler_slot)
    {
        m_Cl->SetPipelineState(pso);
        m_Cl->SetGraphicsRootConstantBufferView(0, cb);
        m_Cl->SetGraphicsRootConstantBufferView(1, cb);
        m_Cl->SetGraphicsRootDescriptorTable(2, gpu(m_SRVHeap.Get(), srv_slot, m_SRVInc));
        // without a slot the passes take the blit samplers, looked up at this point as they always were
        uint32_t si = sampler_slot ? *sampler_slot : ensureBlitSamplers();
        m_Cl->SetGraphicsRootDescriptorTable(3, gpu(m_SmpHeap.Get(), si, m_SmpInc));
        m_Cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_Cl->DrawInstanced(3, 1, 0, 0);
    }

    void D3D12Backend::blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], const BlitOptions& o)
    {
        uint32_t slot = allocSRVSlots(2);
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = fmt;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        m_Dev->CreateShaderResourceView(src, &sv, cpu(m_SRVHeap.Get(), slot, m_SRVInc));
        sv.Format = BGRA;
        m_Dev->CreateShaderResourceView(m_LUT.Get(), &sv, cpu(m_SRVHeap.Get(), slot + 1, m_SRVInc));
        uint32_t si = ensureBlitSamplers();
        Alloc cb = upload(256, 256);
        float c[20] = { uvrect[0], uvrect[1], uvrect[2], uvrect[3],
                        o.Gamma ? 1.0f : 0.0f, o.Alpha ? 1.0f : 0.0f, float(o.Taps), o.Mul };
        if (o.Colour)
        {
            for (int row = 0; row < 3; row++) std::memcpy(c + 8 + row * 4, o.Colour + row * 3, 3 * sizeof(float));
            c[11] = 1.0f;
        }
        std::memcpy(cb.CPU, c, sizeof(c));
        drawFullScreen(ensureBlitPipeline(o.RTV, o.Over, o.Samples), cb.GPU, slot, si);
    }

} // namespace gpu::d3d12
