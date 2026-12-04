// device, swap chain, command submission and upload memory
#include "d3d/GPUFrame.hpp"
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

        constexpr uint32_t s_SRVCount = 3 * 32768;
        constexpr uint32_t s_DSVCount = 256;

        // HDR10 output: the graded frame with the panel over it. The source is this prologue, a gradeScene and the
        // composition
        const char* s_HDRPrologueHLSL = R"(
cbuffer P : register(b1) { float4 p0; float4 p1; };
Texture2D frame : register(t0);
Texture2D ui : register(t1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = t;
    return o;
}
static const float3x3 k709To2020 = {0.6274, 0.3293, 0.0433, 0.0691, 0.9195, 0.0114, 0.0164, 0.0880, 0.8956};
// gamma 2.2 as SDR monitors show it; sRGB's linear toe lifts the darks
float3 to_linear(float3 c) {
    return pow(c, 2.2);
}
float3 pq(float3 nits) {
    float3 y = pow(saturate(nits / 10000), 0.1593017578125);
    return pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);
}
)";

        const char* s_HDRComposeHLSL = R"(
// p0: SDR white nits, peak nits
float4 hdr10(O i) : SV_Target {
    int3 px = int3(i.p.xy, 0);
    float3 f = min(gradeScene(to_linear(frame.Load(px).rgb), max(p0.y / p0.x, 1)) * p0.x, p0.y);
    float4 u = ui.Load(px);
    float3 panel = to_linear(u.a > 0 ? u.rgb / u.a : 0) * p0.x;
    return float4(pq(mul(k709To2020, lerp(f, panel, u.a))), 1);
}
)";

    } // namespace

    Perf FramePerf;

    const char* PlainGradingHLSL = R"(
float3 gradeScene(float3 colour, float headroom) {
    return colour;
}
)";

    D3D12_RESOURCE_DESC bufferDesc(uint64_t bytes)
    {
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = bytes;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return bd;
    }

    // one level, one sample: callers set Flags where they differ
    D3D12_RESOURCE_DESC texture2DDesc(DXGI_FORMAT fmt, uint64_t w, uint32_t h)
    {
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = w;
        td.Height = h;
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        td.Format = fmt;
        td.SampleDesc.Count = 1;
        return td;
    }

    bool D3D12Backend::Init(uint32_t width, uint32_t height)
    {
        d3d::MaterialPrograms::initialize();
        m_GuestW = width;
        m_GuestH = height;
        m_Window = static_cast<HWND>(app::Window());
        if (!createDevice())
            return false;
        if (!createSwapChain())
            return false;
        createHeaps();
        createBackBufferViews();
        if (!createRootSignature())
            return false;
        createFrames();
        createGammaLUT();
        loadSettings();
        begin();
        LOGI("d3d12: %ux%u guest, %ux%u window, render scale %.3f", width, height, m_BbW, m_BbH, m_Scale);
        return true;
    }

    bool D3D12Backend::createDevice()
    {
        if (GetEnvironmentVariableW(L"XBE_D3D12_DEBUG", nullptr, 0))
        {
            ComPtr<ID3D12Debug> dbg;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg))))
                dbg->EnableDebugLayer();
        }
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&m_Factory))))
            return false;
        // dedicated GPU first on hybrid laptops
        ComPtr<IDXGIFactory6> f6;
        ComPtr<IDXGIAdapter1> adapter;
        if (SUCCEEDED(m_Factory.As(&f6)))
        {
            f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
        }
        if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_Dev))) &&
            FAILED(D3D12CreateDevice((adapter = nullptr).Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_Dev))))
        {
            LOGE("d3d12: no device");
            return false;
        }
        DXGI_ADAPTER_DESC1 ad{};
        if (adapter)
            adapter->GetDesc1(&ad);
        LOGI("d3d12: adapter %ls", adapter ? ad.Description : L"default");
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        m_Dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&m_Queue));
        ComPtr<IDXGIFactory5> f5;
        BOOL tear = FALSE;
        if (SUCCEEDED(m_Factory.As(&f5)))
            f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof(tear));
        m_Tearing = tear;
        return true;
    }

    bool D3D12Backend::createSwapChain()
    {
        RECT rc;
        GetClientRect(m_Window, &rc);
        m_BbW = std::max<LONG>(rc.right - rc.left, 1);
        m_BbH = std::max<LONG>(rc.bottom - rc.top, 1);
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = m_BbW;
        sd.Height = m_BbH;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = Frames;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        m_SwapFlags = m_Tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        ComPtr<IDXGISwapChain1> sc1;
        const auto create = [&](UINT flags)
        {
            sd.Flags = flags;
            return SUCCEEDED(m_Factory->CreateSwapChainForHwnd(m_Queue.Get(), m_Window, &sd, nullptr, nullptr, &sc1));
        };
        // a generator paces its presents itself
        sd.Flags = m_SwapFlags;
        const bool generated = m_Generator && createGeneratedSwapChain(sd, sc1);
        const bool waitable = !generated && create(m_SwapFlags | DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);
        if (waitable)
            m_SwapFlags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        else if (!generated && !create(m_SwapFlags))
        {
            LOGE("d3d12: no swap chain");
            return false;
        }
        m_Factory->MakeWindowAssociation(m_Window, DXGI_MWA_NO_ALT_ENTER);
        if (FAILED(sc1.As(&m_Swap)))
            return false;
        // one frame behind the one on screen, as many as the buffers can queue
        if (waitable)
            m_Display.attach(*m_Swap.Get(), Frames - 1);
        return true;
    }

    uint32_t D3D12Backend::createHeap(D3D12_DESCRIPTOR_HEAP_TYPE t, uint32_t n, bool visible, ComPtr<ID3D12DescriptorHeap>& out)
    {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = t;
        hd.NumDescriptors = n;
        hd.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        m_Dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&out));
        return m_Dev->GetDescriptorHandleIncrementSize(t);
    }

    // RTVs: the targets' pool, then the back buffers, the output targets and the generator's picture
    void D3D12Backend::createHeaps()
    {
        constexpr uint32_t kRtvTotal = RTVCount + Frames + OutTargets + 1; // and the generator's picture
        m_SRVInc = createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, s_SRVCount, true, m_SRVHeap);
        m_SmpInc = createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, SamplerCount, true, m_SmpHeap);
        m_RTVInc = createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kRtvTotal, false, m_RTVHeap);
        m_DSVInc = createHeap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, s_DSVCount, false, m_DSVHeap);
        for (uint32_t i = RTVCount; i-- > 0;) m_FreeRTV.push_back(i);
        for (uint32_t i = s_DSVCount; i-- > 0;) m_FreeDSV.push_back(i);
    }

    void D3D12Backend::createBackBufferViews()
    {
        for (int i = 0; i < Frames; i++)
        {
            m_Swap->GetBuffer(i, IID_PPV_ARGS(&m_Bb[i]));
            m_Dev->CreateRenderTargetView(m_Bb[i].Get(), nullptr, cpu(m_RTVHeap.Get(), RTVCount + i, m_RTVInc));
        }
    }

    bool D3D12Backend::createRootSignature()
    {
        D3D12_DESCRIPTOR_RANGE ranges[2] = {};
        ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[0].NumDescriptors = 4;
        ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        ranges[1].NumDescriptors = 4;
        D3D12_ROOT_PARAMETER params[5] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[1].Descriptor.ShaderRegister = 1;
        for (int i = 0; i < 2; i++)
        {
            params[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[2 + i].DescriptorTable.NumDescriptorRanges = 1;
            params[2 + i].DescriptorTable.pDescriptorRanges = &ranges[i];
            params[2 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_ROOT_SIGNATURE_DESC rsd{};
        params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[4].Constants = { 2, 0, 16 };
        params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        rsd.NumParameters = UINT(std::size(params));
        rsd.pParameters = params;
        // stream output keeps the world's clip positions for the upscalers' motion
        rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT;
        ComPtr<ID3DBlob> rs;
        ComPtr<ID3DBlob> err;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rs, &err)))
            return false;
        m_Dev->CreateRootSignature(0, rs->GetBufferPointer(), rs->GetBufferSize(), IID_PPV_ARGS(&m_Root));
        return true;
    }

    void D3D12Backend::createFrames()
    {
        for (auto& f : m_Frames)
        {
            m_Dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.Alloc));
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_UPLOAD };
            D3D12_RESOURCE_DESC bd = bufferDesc(UploadSize);
            m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&f.Upload));
            f.Upload->Map(0, nullptr, reinterpret_cast<void**>(&f.Map));
        }
        m_Dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_Fence));
        m_Event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        m_Dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_Frames[0].Alloc.Get(), nullptr, IID_PPV_ARGS(&m_Cl));
    }

    // gamma ramp as a 256 x 1 lookup
    void D3D12Backend::createGammaLUT()
    {
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC td = texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, 256, 1);
        m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_LUT));
    }

    void D3D12Backend::readLayerSampling()
    {
        const auto layers = mods::service<blackout::LayerSampling>(blackout::LayerSamplingService);
        m_FrameProvider = mods::service<blackout::FrameEffect>(blackout::FrameEffectService);
        m_FrameProgram = m_FrameProvider ? m_FrameProvider->select() : nullptr;
        m_IncludeForeground = !layers || layers->includesForeground();
        m_SceneEffect = !m_IncludeForeground && m_FrameProgram && layers->Effect == m_FrameProvider.get();
        m_ScenePending = false;
    }

    void D3D12Backend::composeHDRSource(const char* grading)
    {
        m_HDRSource = std::string(s_HDRPrologueHLSL) + grading + s_HDRComposeHLSL;
    }

    void D3D12Backend::readOutputPolicy()
    {
        m_TargetResampling = mods::service<blackout::TargetResampling>(blackout::TargetResamplingService);
        auto grading = mods::service<blackout::HDRGrading>(blackout::HDRGradingService);
        if (grading == m_HDRGrading && !m_HDRSource.empty())
            return;
        m_HDRGrading = std::move(grading);
        composeHDRSource(m_HDRGrading ? m_HDRGrading->HLSL : PlainGradingHLSL);
    }

    void D3D12Backend::loadSettings()
    {
        readOutputPolicy();
        m_Scale = app::RenderScale(m_GuestH);
        readLayerSampling();
        m_RasterSampling = mods::service<blackout::RasterSampling>(blackout::RasterSamplingService);
        m_MSAASet = m_RasterSampling ? m_RasterSampling->sceneSamples() : 0;
        m_MSAA = samples(m_MSAASet);
    }

    void D3D12Backend::begin()
    {
        ID3D12DescriptorHeap* heaps[] = { m_SRVHeap.Get(), m_SmpHeap.Get() };
        m_Cl->SetDescriptorHeaps(2, heaps);
        m_Cl->SetGraphicsRootSignature(m_Root.Get());
        m_BoundRt = m_BoundDs = nullptr;
    }

    void D3D12Backend::submit(bool wait)
    {
        m_Cl->Close();
        ID3D12CommandList* lists[] = { m_Cl.Get() };
        m_Queue->ExecuteCommandLists(1, lists);
        m_Queue->Signal(m_Fence.Get(), ++m_FenceValue);
        Frame& f = currentFrame();
        f.Fence = m_FenceValue;
        if (wait)
        {
            waitFence(m_FenceValue);
            f.Alloc->Reset();
            f.Garbage.clear();
            f.VideoLeases.clear();
            f.OutputReferences.clear();
            f.Used = 0;
            m_Cl->Reset(f.Alloc.Get(), nullptr);
            begin();
        }
    }

    void D3D12Backend::Flush()
    {
        submit(true);
    }

    void D3D12Backend::waitFence(uint64_t value)
    {
        m_Fence->SetEventOnCompletion(value, m_Event);
        WaitForSingleObject(m_Event, INFINITE);
    }

    void D3D12Backend::setFullViewport(uint32_t w, uint32_t h)
    {
        D3D12_VIEWPORT vp{ 0, 0, float(w), float(h), 0, 1 };
        D3D12_RECT scissor{ 0, 0, LONG(w), LONG(h) };
        m_Cl->RSSetViewports(1, &vp);
        m_Cl->RSSetScissorRects(1, &scissor);
    }

    // one w x h colour target for a blit, the draw's bound targets forgotten
    void D3D12Backend::setBlitTarget(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h)
    {
        m_Cl->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        m_BoundRt = m_BoundDs = nullptr;
        setFullViewport(w, h);
    }

    D3D12Backend::Alloc D3D12Backend::upload(uint64_t size, uint64_t align)
    {
        Frame& f = currentFrame();
        FramePerf.Upload += size;
        uint64_t o = (f.Used + align - 1) & ~(align - 1);
        if (o + size <= UploadSize)
        {
            f.Used = o + size;
            return { f.Upload.Get(), o, f.Map + o, f.Upload->GetGPUVirtualAddress() + o };
        }
        // too big for the ring: a buffer of its own, released with the frame
        FramePerf.Overflow++;
        ComPtr<ID3D12Resource> r;
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_UPLOAD };
        constexpr uint64_t kOwnAlign = 0x10000; // a committed buffer's size granularity
        D3D12_RESOURCE_DESC bd = bufferDesc((size + kOwnAlign - 1) & ~(kOwnAlign - 1));
        m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&r));
        uint8_t* p = nullptr;
        r->Map(0, nullptr, reinterpret_cast<void**>(&p));
        f.Garbage.push_back(r);
        return { r.Get(), 0, p, r->GetGPUVirtualAddress() };
    }

    uint32_t D3D12Backend::allocSRVSlots(uint32_t n)
    {
        Frame& f = currentFrame();
        const uint32_t per = s_SRVCount / Frames;
        if (f.SRV + n > per)
        {
            LOG_FIRST(4, "d3d12: descriptor ring wrapped within a frame");
            f.SRV = 0;
        }
        uint32_t i = uint32_t(m_Frame % Frames) * per + f.SRV;
        f.SRV += n;
        return i;
    }

    void D3D12Backend::transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want)
    {
        if (cur == want)
            return;
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = cur;
        b.Transition.StateAfter = want;
        m_Cl->ResourceBarrier(1, &b);
        cur = want;
    }

} // namespace gpu::d3d12

namespace gpu
{

    namespace
    {

        d3d12::D3D12Backend* s_Backend = nullptr;

    } // namespace

    std::unique_ptr<Backend> CreateBackend()
    {
        auto backend = std::make_unique<d3d12::D3D12Backend>();
        s_Backend = backend.get();
        return backend;
    }

    void waitGPUFrame(uint64_t n)
    {
        if (s_Backend)
            s_Backend->WaitGpuFrame(n);
    }

} // namespace gpu
