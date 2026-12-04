// shader compilation and pipeline state objects
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

        const char* s_BlitHLSL = R"(
cbuffer B : register(b1) { float4 uvrect; float4 opts; float4 colour[3]; };
Texture2D img : register(t0);
Texture2D lut : register(t1);
SamplerState ls : register(s0);
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uvrect.xy + t * uvrect.zw;
    return o;
}
float4 psmain(O i) : SV_Target {
    float4 c = 0;
    int n = max((int)opts.z, 1);
    float2 px = fwidth(i.uv);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) c += img.SampleLevel(ls, i.uv + px * ((float2(x, y) + 0.5) / n - 0.5), 0);
    c /= n * n;
    c.rgb *= opts.w;
    if (opts.x > 0) c.rgb = float3(lut.Sample(ps, float2(c.r, 0.5)).r, lut.Sample(ps, float2(c.g, 0.5)).g, lut.Sample(ps, float2(c.b, 0.5)).b);
    // colour[0].w: the rows hold a colour matrix, applied to linear colour
    if (colour[0].w > 0) {
        float3x3 m = float3x3(colour[0].xyz, colour[1].xyz, colour[2].xyz);
        c.rgb = pow(saturate(mul(m, pow(saturate(c.rgb), 2.2))), 1 / 2.2);
    }
    return float4(c.rgb, opts.y > 0 ? c.a : 1);
}
)";

        D3D12_BLEND_OP blendOp(uint32_t v)
        {
            switch (v)
            {
            case 0x800A:
                return D3D12_BLEND_OP_SUBTRACT;
            case 0x800B:
                return D3D12_BLEND_OP_REV_SUBTRACT;
            case 0x8007:
                return D3D12_BLEND_OP_MIN;
            case 0x8008:
                return D3D12_BLEND_OP_MAX;
            default:
                return D3D12_BLEND_OP_ADD;
            }
        }

        D3D12_STENCIL_OP stencilOp(uint32_t v)
        {
            switch (v)
            {
            case 0:
                return D3D12_STENCIL_OP_ZERO;
            case 0x1E01:
                return D3D12_STENCIL_OP_REPLACE;
            case 0x1E02:
                return D3D12_STENCIL_OP_INCR_SAT;
            case 0x1E03:
                return D3D12_STENCIL_OP_DECR_SAT;
            case 0x150A:
                return D3D12_STENCIL_OP_INVERT;
            case 0x8507:
                return D3D12_STENCIL_OP_INCR;
            case 0x8508:
                return D3D12_STENCIL_OP_DECR;
            default:
                return D3D12_STENCIL_OP_KEEP;
            }
        }

        // the key's vertex attributes, ATTR0 to ATTR15 in register order; returns how many
        uint32_t fillInputLayout(const PSOKey& k, D3D12_INPUT_ELEMENT_DESC el[16])
        {
            uint32_t n = 0;
            for (uint32_t r = 0; r < 16; r++)
            {
                if (!((k.Regs >> r) & 1))
                    continue;
                uint32_t e = k.Elements[r];
                el[n++] = { "ATTR", r, DXGI_FORMAT(e & 0xFF), (e >> 8) & 0xFF, e >> 16,
                            D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 };
            }
            return n;
        }

        D3D12_PRIMITIVE_TOPOLOGY_TYPE topologyType(uint32_t topo)
        {
            switch (topo)
            {
            case 0:
                return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
            case 1:
                return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
            default:
                return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            }
        }

        constexpr uint32_t s_FillWireframe = 0x1B01; // D3DFILL_WIREFRAME

        void fillDepthStencilDesc(const PSOKey& k, D3D12_DEPTH_STENCIL_DESC& ds)
        {
            ds.DepthEnable = k.Zen;
            ds.DepthWriteMask = k.Zwrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            ds.DepthFunc = cmp(k.Zfunc);
            ds.StencilEnable = k.Sten;
            ds.StencilReadMask = UINT8(k.Smask);
            ds.StencilWriteMask = UINT8(k.Swmask);
            D3D12_DEPTH_STENCILOP_DESC so{ stencilOp(k.Sfail), stencilOp(k.Szfail), stencilOp(k.Spass), cmp(k.Sfunc) };
            ds.FrontFace = ds.BackFace = so;
        }

    } // namespace

    D3D12_BLEND blend(uint32_t v, bool alpha)
    {
        switch (v)
        {
        case 0:
            return D3D12_BLEND_ZERO;
        case 1:
            return D3D12_BLEND_ONE;
        case 0x300:
            return alpha ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_SRC_COLOR;
        case 0x301:
            return alpha ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_INV_SRC_COLOR;
        case 0x302:
            return D3D12_BLEND_SRC_ALPHA;
        case 0x303:
            return D3D12_BLEND_INV_SRC_ALPHA;
        case 0x304:
            return D3D12_BLEND_DEST_ALPHA;
        case 0x305:
            return D3D12_BLEND_INV_DEST_ALPHA;
        case 0x306:
            return alpha ? D3D12_BLEND_DEST_ALPHA : D3D12_BLEND_DEST_COLOR;
        case 0x307:
            return alpha ? D3D12_BLEND_INV_DEST_ALPHA : D3D12_BLEND_INV_DEST_COLOR;
        case 0x308:
            return D3D12_BLEND_SRC_ALPHA_SAT;
        case 0x8001:
        case 0x8003:
            return D3D12_BLEND_BLEND_FACTOR;
        case 0x8002:
        case 0x8004:
            return D3D12_BLEND_INV_BLEND_FACTOR;
        default:
            return D3D12_BLEND_ONE;
        }
    }

    ID3DBlob* D3D12Backend::compile(const std::string& source, const char* entry, const char* profile, uint64_t& hash)
    {
        const std::string src = portableShaderHLSL(source);
        // one source can hold several entry points
        uint64_t profile_seed = Hash(profile, std::strlen(profile));
        uint64_t entry_seed = Hash(entry, std::strlen(entry), profile_seed);
        hash = Hash(src.data(), src.size(), entry_seed);
        auto it = m_Blobs.find(hash);
        if (it != m_Blobs.end())
            return it->second.Get();
        ComPtr<ID3DBlob> code;
        ComPtr<ID3DBlob> err;
        PerfScope perf_compile{ FramePerf.Compile };
        FramePerf.Shaders++;
        HRESULT hr = D3DCompile(src.data(), src.size(), nullptr, nullptr, nullptr, entry, profile, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err);
        if (FAILED(hr))
        {
            LOGE("d3d12: %s compile failed: %s", profile, err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
            LOGE("%s", src.c_str());
            m_Blobs[hash] = nullptr;
            return nullptr;
        }
        m_Blobs[hash] = code;
        return code.Get();
    }

    // a full screen pass's pipeline: solid, no culling, one target, writing all channels; callers set the blend
    D3D12_GRAPHICS_PIPELINE_STATE_DESC D3D12Backend::fullScreenPipelineDesc(ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT rtv) const
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = m_Root.Get();
        d.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
        d.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
        d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = UINT_MAX;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = rtv;
        d.SampleDesc.Count = 1;
        return d;
    }

    ID3D12PipelineState* D3D12Backend::ensureBlitPipeline(DXGI_FORMAT rtv, bool over, uint32_t samples)
    {
        auto& pso = m_BlitPsos[uint64_t(rtv) | uint64_t(over) << 32 | uint64_t(samples) << 40];
        if (pso)
            return pso.Get();
        uint64_t h;
        ID3DBlob* vs = compile(s_BlitHLSL, "vs", "vs_5_0", h);
        ID3DBlob* ps = compile(s_BlitHLSL, "psmain", "ps_5_0", h);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = fullScreenPipelineDesc(vs, ps, rtv);
        if (over)
        {
            auto& blend = d.BlendState.RenderTarget[0];
            // premultiplied colour, the target keeps its alpha
            blend.BlendEnable = TRUE;
            blend.SrcBlend = D3D12_BLEND_ONE;
            blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
            blend.DestBlendAlpha = D3D12_BLEND_ONE;
            blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        }
        d.SampleDesc.Count = samples;
        m_Dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso));
        return pso.Get();
    }

    // pass's pipeline for the shader, kept in blit_psos_; null when it can't be made
    ID3D12PipelineState* D3D12Backend::ensurePassPipeline(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv, float blend)
    {
        uint64_t seed = uint64_t(rtv) << 1 | (blend >= 0 ? 1 : 0);
        uint64_t source_seed = Hash(hlsl, std::strlen(hlsl), seed);
        uint64_t entry_seed = Hash(entry, std::strlen(entry), source_seed);
        auto& pso = m_BlitPsos[Hash(vs_entry, std::strlen(vs_entry), entry_seed)];
        if (pso)
            return pso.Get();
        uint64_t hv;
        uint64_t hp;
        ID3DBlob* vs = compile(hlsl, vs_entry, "vs_5_0", hv);
        ID3DBlob* ps = compile(hlsl, entry, "ps_5_0", hp);
        if (!vs || !ps)
            return nullptr;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = fullScreenPipelineDesc(vs, ps, rtv);
        if (blend >= 0)
        {
            auto& b = d.BlendState.RenderTarget[0];
            b.BlendEnable = TRUE;
            b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_BLEND_FACTOR;
            b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_INV_BLEND_FACTOR;
            b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        }
        if (FAILED(m_Dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
            return nullptr;
        return pso.Get();
    }

    bool D3D12Backend::pass(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8], float blend)
    {
        ID3D12PipelineState* pso = ensurePassPipeline(hlsl, vs_entry, entry, rtv, blend);
        if (!pso)
            return false;
        drawPass(pso, rh, w, h, src, fmt, p, blend);
        return true;
    }

    void D3D12Backend::drawPass(ID3D12PipelineState* pso, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8], float blend)
    {
        uint32_t slot = allocSRVSlots(4);
        for (int i = 0; i < 4; i++)
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format = i < 3 && src[i] ? fmt[i] : BGRA;
            sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sv.Texture2D.MipLevels = 1;
            m_Dev->CreateShaderResourceView(i < 3 ? src[i] : nullptr, &sv, cpu(m_SRVHeap.Get(), slot + i, m_SRVInc));
        }
        Alloc cb = upload(256, 256);
        std::memcpy(cb.CPU, p, 8 * sizeof(float));
        m_Cl->OMSetRenderTargets(1, &rh, FALSE, nullptr);
        setFullViewport(w, h);
        if (blend >= 0)
        {
            float f[4] = { blend, blend, blend, blend };
            m_Cl->OMSetBlendFactor(f);
        }
        drawFullScreen(pso, cb.GPU, slot);
        m_BoundRt = m_BoundDs = nullptr;
    }

    // a single sample copy of the target to read: while drawing to it, or of a multisampled one
    ID3D12Resource* D3D12Backend::feedbackTexture(Target& t)
    {
        uint32_t samples = sampleCount(t);
        // every write takes a multisampled target out of this state: the last copy still holds
        D3D12_RESOURCE_STATES read = t.depth ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
                                             : D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
        if (t.fb && samples > 1 && t.state == read)
        {
            transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            return t.fb.Get();
        }
        if (!t.fb)
        {
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
            D3D12_RESOURCE_DESC td = t.res->GetDesc();
            td.SampleDesc.Count = 1;
            td.Alignment = 0;
            if (!t.depth)
                td.Flags = D3D12_RESOURCE_FLAG_NONE;
            t.fb_state = t.depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_COPY_DEST;
            if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, t.fb_state, nullptr, IID_PPV_ARGS(&t.fb))))
            {
                return nullptr;
            }
        }
        if (t.depth)
        {
            if (m_FreeDSV.empty())
                return nullptr;
            transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            D3D12_DEPTH_STENCIL_VIEW_DESC dv{};
            dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            // borrows the next free view without taking it, only for this recording
            D3D12_CPU_DESCRIPTOR_HANDLE dh = cpu(m_DSVHeap.Get(), m_FreeDSV.back(), m_DSVInc);
            m_Dev->CreateDepthStencilView(t.fb.Get(), &dv, dh);
            if (!depthPass(t.res.Get(), samples, dh, t.w, t.h, 1))
            {
                deferRelease(std::move(t.fb));
                return nullptr;
            }
            transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            return t.fb.Get();
        }
        bool ms = samples > 1;
        transition(t.res.Get(), t.state, ms ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : D3D12_RESOURCE_STATE_COPY_SOURCE);
        transition(t.fb.Get(), t.fb_state, ms ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_COPY_DEST);
        if (ms)
        {
            m_Cl->ResolveSubresource(t.fb.Get(), 0, t.res.Get(), 0, t.fmt);
        }
        else
        {
            m_Cl->CopyResource(t.fb.Get(), t.res.Get());
        }
        transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return t.fb.Get();
    }

    // what a read of the target takes, in state st: the target itself, or a multisampled one's single sample copy
    ID3D12Resource* D3D12Backend::flat(Target& t, D3D12_RESOURCE_STATES*& st)
    {
        bool ms = sampleCount(t) > 1;
        st = ms ? &t.fb_state : &t.state;
        return ms ? feedbackTexture(t) : t.res.Get();
    }

    // everything of the pipeline but its input layout
    void D3D12Backend::fillPipelineDesc(const PSOKey& k, ID3DBlob* vs, ID3DBlob* ps, D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) const
    {
        d.pRootSignature = m_Root.Get();
        d.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
        if (ps)
            d.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
        auto& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = k.Blend;
        b.SrcBlend = blend(k.Src, false);
        b.DestBlend = blend(k.Dst, false);
        b.BlendOp = blendOp(k.Op);
        b.SrcBlendAlpha = blend(k.Src, true);
        b.DestBlendAlpha = blend(k.Dst, true);
        b.BlendOpAlpha = blendOp(k.Op);
        b.RenderTargetWriteMask = UINT8(k.Wmask);
        d.SampleMask = UINT_MAX;
        d.RasterizerState.FillMode = k.Fill == s_FillWireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = k.Cull ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
        d.RasterizerState.FrontCounterClockwise = k.Ccw;
        d.RasterizerState.DepthBias = k.Zbias;
        d.RasterizerState.SlopeScaledDepthBias = k.Zslope;
        d.RasterizerState.DepthClipEnable = !k.Unclipped;
        d.RasterizerState.MultisampleEnable = k.MSAA != 0;
        fillDepthStencilDesc(k, d.DepthStencilState);
        d.PrimitiveTopologyType = topologyType(k.Topo);
        d.NumRenderTargets = k.HasRt ? 1 : 0;
        d.RTVFormats[0] = k.HasRt ? DXGI_FORMAT(k.Rtfmt) : DXGI_FORMAT_UNKNOWN;
        d.DSVFormat = k.HasDs ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_UNKNOWN;
        d.SampleDesc.Count = std::max(k.MSAA, 1u);
    }

    ID3D12PipelineState* D3D12Backend::ensurePipeline(const PSOKey& k, ID3DBlob* vs, ID3DBlob* ps)
    {
        uint64_t h = Hash(&k, sizeof(k));
        auto it = m_Psos.find(h);
        if (it != m_Psos.end())
            return it->second.Get();
        D3D12_INPUT_ELEMENT_DESC el[16];
        uint32_t n = fillInputLayout(k, el);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.InputLayout = { el, n };
        fillPipelineDesc(k, vs, ps, d);
        ComPtr<ID3D12PipelineState> pso;
        FramePerf.Psos++;
        if (FAILED(m_Dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
            LOGE("d3d12: pipeline creation failed");
        m_Psos[h] = pso;
        return pso.Get();
    }

    // the draw's own vertex shader with its positions streamed out and nothing rasterized
    ID3D12PipelineState* D3D12Backend::ensureCapturePipeline(PSOKey k, ID3DBlob* vs)
    {
        // what the stream does not depend on
        k.Ps = 0;
        k.Blend = k.Src = k.Dst = k.Op = k.Wmask = 0;
        k.Zen = k.Zwrite = k.Zfunc = k.Sten = k.Sfunc = k.Smask = k.Swmask = k.Sfail = k.Szfail = k.Spass = 0;
        k.Zbias = 0;
        k.Zslope = 0;
        k.Cull = k.Ccw = k.Fill = k.Unclipped = 0;
        const uint64_t h = Hash(&k, sizeof(k));
        const auto found = m_CapturePsos.find(h);
        if (found != m_CapturePsos.end())
            return found->second.Get();
        D3D12_INPUT_ELEMENT_DESC el[16];
        const uint32_t n = fillInputLayout(k, el);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.InputLayout = { el, n };
        fillPipelineDesc(k, vs, nullptr, d);
        d.DepthStencilState = {};
        static constexpr D3D12_SO_DECLARATION_ENTRY s_Position{ 0, "SV_Position", 0, 0, 4, 0 };
        static constexpr UINT s_Stride = ObjectMotion::PositionBytes;
        d.StreamOutput = { &s_Position, 1, &s_Stride, 1, D3D12_SO_NO_RASTERIZED_STREAM };
        ComPtr<ID3D12PipelineState> pso;
        FramePerf.Psos++;
        // without it the draw keeps the camera's motion
        if (FAILED(m_Dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
            LOGE("d3d12: stream output pipeline creation failed");
        m_CapturePsos[h] = pso;
        return pso.Get();
    }

} // namespace gpu::d3d12
