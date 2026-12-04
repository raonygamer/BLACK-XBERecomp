// frame effects, SDR and HDR output and present
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

        // HDR10 output: PQ over BT.2020; SDR white and peak in nits when Windows can't tell

        constexpr DXGI_FORMAT s_OutFrameFormat = DXGI_FORMAT_R16G16B16A16_UNORM; // the frame before PQ
        constexpr int s_OutFrame = 0;
        constexpr int s_OutPanel = 1;
        constexpr float s_MaxPeakNits = 4000.0f; // brighter is a display without calibration reporting PQ's 10000
        constexpr float s_SDRWhiteUnit = 0.08f;  // Windows' SDR white level: 1000 is 80 nits

        // the output showing monitor mon, false when no adapter has it
        bool findOutput(IDXGIFactory4* factory, HMONITOR mon, DXGI_OUTPUT_DESC1& desc)
        {
            ComPtr<IDXGIAdapter1> adapter;
            for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++)
            {
                ComPtr<IDXGIOutput> output;
                for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; o++)
                {
                    ComPtr<IDXGIOutput6> output6;
                    if (FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc)))
                        continue;
                    if (desc.Monitor == mon)
                        return true;
                }
            }
            return false;
        }

        // Windows' SDR content brightness on monitor mon, in nits
        float sdrWhiteNits(HMONITOR mon)
        {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            UINT32 path_count = 0;
            UINT32 mode_count = 0;
            if (!GetMonitorInfoW(mon, &info))
                return DefaultPaperNits;
            if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS)
            {
                return DefaultPaperNits;
            }
            std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
            std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
            LONG queried = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr);
            if (queried != ERROR_SUCCESS)
                return DefaultPaperNits;
            for (UINT32 i = 0; i < path_count; i++)
            {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
                source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
                source.header.size = sizeof(source);
                source.header.adapterId = paths[i].sourceInfo.adapterId;
                source.header.id = paths[i].sourceInfo.id;
                if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS)
                    continue;
                if (std::wcscmp(source.viewGdiDeviceName, info.szDevice) != 0)
                    continue;
                DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
                white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
                white.header.size = sizeof(white);
                white.header.adapterId = paths[i].targetInfo.adapterId;
                white.header.id = paths[i].targetInfo.id;
                if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS)
                    break;
                return float(white.SDRWhiteLevel) * s_SDRWhiteUnit;
            }
            return DefaultPaperNits;
        }

        // ramp_ holds the red, green and blue ramps, 256 entries each
        constexpr int s_RampRed = 0;

        constexpr int s_RampGreen = 256;
        constexpr int s_RampBlue = 512;

        void logPerf()
        {
            static PerfClock::time_point s_PerfStart = PerfClock::now();
            static uint64_t s_PerfFrames = 0;
            s_PerfFrames++;
            double el = perfMs(s_PerfStart);
            if (el >= 1000.0)
            {
                Perf& p = FramePerf;
                double n = double(s_PerfFrames);
                double host = p.Draw + p.Clear + p.Copy + p.Present + p.Sync;
                LOGR("perf: %.1f fps %.2f ms/frame | host %.2f (draw %.2f: assemble %.2f bind %.2f [check %.2f, upload %.2f] compile %.2f; "
                     "clear %.2f copy %.2f sync %.2f present %.2f [swap %.2f wait %.2f]) other %.2f",
                     n * 1000.0 / el, el / n, host / n, p.Draw / n, p.Assemble / n, p.Bind / n, p.Sig / n, p.Texup / n, p.Compile / n, p.Clear / n, p.Copy / n, p.Sync / n, p.Present / n, p.Swap / n, p.Wait / n, (el - host) / n);
                LOGR("perf: title thread per frame: recording %.2f ms, waiting %.2f ms (%.1f waits: read-back %.2f resource %.2f fence %.2f "
                     "flush %.2f copy %.2f, next frame %.2f) | read-backs waited for: %.1f lock, %.1f NOOVERWRITE",
                     g_perf_capture_ns.exchange(0) / n / 1e6, g_perf_wait_ns.exchange(0) / n / 1e6, g_perf_waits.exchange(0) / n, g_perf_wait_kind_ns[0].exchange(0) / n / 1e6, g_perf_wait_kind_ns[1].exchange(0) / n / 1e6, g_perf_wait_kind_ns[2].exchange(0) / n / 1e6, g_perf_wait_kind_ns[3].exchange(0) / n / 1e6, g_perf_wait_kind_ns[4].exchange(0) / n / 1e6, g_perf_wait_kind_ns[5].exchange(0) / n / 1e6, g_perf_sync_block.exchange(0) / n, g_perf_sync_late.exchange(0) / n);
                LOGR("perf: per frame %.0f draws (%.0f raw) %.0fk verts %.1f MB upload %.1f overflow | %.0f checks %.2f MB hashed | %.1f tex uploads "
                     "%.2f MB, %.1f new tex, %.1f new targets, %.1f target uploads, %.1f shrinks, %.1f read-backs %.1f late | %llu shaders %llu psos this second",
                     p.Draws / n, p.Raw / n, p.Verts / n / 1000.0, p.Upload / n / 1048576.0, p.Overflow / n, p.Sigs / n, p.SigBytes / n / 1048576.0, p.Texups / n, p.TexupBytes / n / 1048576.0, p.Newtex / n, p.Targets / n, p.Rtups / n, p.Shrinks / n, p.Syncs / n, p.Lates / n, (unsigned long long)p.Shaders, (unsigned long long)p.Psos);
                if (p.VideoSurfaceBinds || p.VideoCPUUploads)
                    LOGR("perf: video %llu GPU surface binds, %llu CPU texture uploads", (unsigned long long)p.VideoSurfaceBinds, (unsigned long long)p.VideoCPUUploads);
                FramePerf = Perf{};
                s_PerfStart = PerfClock::now();
                s_PerfFrames = 0;
            }
        }

    } // namespace

    // bytes per row of a 32 bit surface in guest memory, rounded to 64
    uint32_t guestPitch(uint32_t width)
    {
        return (width * 4 + 63) & ~63u;
    }

    uint64_t memSig(uint32_t data, uint32_t total)
    {
        const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(data));
        uint64_t sig = Hash(&total, sizeof(total));
        FramePerf.Sigs++;
        FramePerf.SigBytes += total <= SigWholeMax ? total : SigSamples * SigSampleBytes;
        if (total <= SigWholeMax)
            return Hash(p, total, sig);
        for (uint32_t i = 0; i < SigSamples; i++)
        {
            const uint8_t* sample = p + uint64_t(total - SigSampleBytes) * i / (SigSamples - 1);
            sig = Hash(sample, SigSampleBytes, sig);
        }
        return sig;
    }

    // MemSig samples a big surface and misses small writes (XFONT text): after a Sync every byte is compared
    bool changed(const Target& t)
    {
        if (t.drawn || t.read.empty())
            return false;
        uint32_t row = t.gw * 4;
        uint32_t pitch = guestPitch(t.gw);
        const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
        for (uint32_t y = 0; y < t.gh; y++)
        {
            if (std::memcmp(p + size_t(y) * pitch, &t.read[size_t(y) * row], row))
                return true;
        }
        return false;
    }

    // a lock alone proves nothing, reads lock too: only changed bytes mean the CPU wrote it
    bool latchCPUWrite(Target& t)
    {
        uint64_t e = DirtyEpoch(t.data);
        if (e <= t.epoch)
            return false;
        t.epoch = e;
        uint64_t sig = memSig(t.data, t.bytes);
        if (sig == t.sig && !changed(t))
            return false;
        t.sig = sig;
        return true;
    }

    // the output the window's display has: a factory made before Windows HDR was switched no longer tells
    void D3D12Backend::updateHDRDisplay()
    {
        HMONITOR mon = MonitorFromWindow(static_cast<HWND>(app::Window()), MONITOR_DEFAULTTONEAREST);
        if (mon == m_HDRMon && m_Factory->IsCurrent())
            return;
        m_HDRMon = mon;
        ComPtr<IDXGIFactory4> fresh;
        if (!m_Factory->IsCurrent() && SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&fresh))))
            m_Factory = fresh;
        DXGI_OUTPUT_DESC1 desc{};
        bool found = findOutput(m_Factory.Get(), mon, desc);
        m_HDRDisplay = found && desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        bool known_peak = found && desc.MaxLuminance > 0 && desc.MaxLuminance <= s_MaxPeakNits;
        m_PeakNits = known_peak ? desc.MaxLuminance : DefaultPeakNits;
        m_PaperNits = sdrWhiteNits(mon);
        app::recordHDRSupport(m_HDRDisplay);
        LOGR("Display HDR: %s, peak %.0f nits, SDR white %.0f nits", m_HDRDisplay ? "on" : "off", m_PeakNits, m_PaperNits);
    }

    void D3D12Backend::resizeSwap()
    {
        HWND hwnd = static_cast<HWND>(app::Window());
        RECT rc;
        GetClientRect(hwnd, &rc);
        uint32_t w = std::max<LONG>(rc.right - rc.left, 1);
        uint32_t h = std::max<LONG>(rc.bottom - rc.top, 1);
        bool hdr = m_HDRDisplay && app::requestedHDR();
        if (!m_Swap || (w == m_BbW && h == m_BbH && hdr == m_HDRWant))
            return;
        Flush();
        for (auto& f : m_Frames)
        {
            if (f.Fence)
                waitFence(f.Fence);
        }
        for (auto& b : m_Bb) b.Reset();
        m_HUDLess.Reset();
        m_HDRWant = hdr;
        m_HDROut = hdr && resizeBackBuffers(w, h, HDR10Format, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
        if (!m_HDROut)
            resizeBackBuffers(w, h, BGRA, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        if (hdr && !m_HDROut)
            LOGR("Display HDR: the swap chain can't show HDR10, SDR it is");
        createBackBufferViews();
        m_BbW = w;
        m_BbH = h;
    }

    // false when the swap chain can't present in that colour space
    bool D3D12Backend::resizeBackBuffers(uint32_t w, uint32_t h, DXGI_FORMAT fmt, DXGI_COLOR_SPACE_TYPE space)
    {
        if (FAILED(m_Swap->ResizeBuffers(Frames, w, h, fmt, m_SwapFlags)))
            return false;
        UINT support = 0;
        m_Swap->CheckColorSpaceSupport(space, &support);
        if (!(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
            return false;
        return SUCCEEDED(m_Swap->SetColorSpace1(space));
    }

    void D3D12Backend::drawFrame(Target* t, uint32_t bi)
    {
        D3D12_RESOURCE_STATES bs = D3D12_RESOURCE_STATE_PRESENT;
        ID3D12Resource* r = prepareShownFrame(t);
        transition(m_Bb[bi].Get(), bs, D3D12_RESOURCE_STATE_RENDER_TARGET);
        drawOutput(r, t ? t->fmt : BGRA, cpu(m_RTVHeap.Get(), RTVCount + bi, m_RTVInc), true);
        transition(m_Bb[bi].Get(), bs, D3D12_RESOURCE_STATE_PRESENT);
    }

    void D3D12Backend::drawOutput(ID3D12Resource* r, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE destination, bool passes)
    {
        // without its targets an HDR10 back buffer stays black: the SDR pipelines don't match its format
        if (!m_HDROut)
        {
            drawSDRFrame(r, format, destination, passes);
        }
        else if (ensureOutTargets())
        {
            drawHDRFrame(r, format, destination, passes);
        }
        else
        {
            float black[4] = { 0, 0, 0, 1 };
            m_Cl->ClearRenderTargetView(destination, black, 0, nullptr);
        }
    }

    // what the frame shows: the resolved frame, ready for presentation
    ID3D12Resource* D3D12Backend::prepareShownFrame(Target* t)
    {
        if (!t)
            return nullptr;
        // a frame without an interface is still unfinished
        upscale(*t);
        D3D12_RESOURCE_STATES* st;
        ID3D12Resource* r = m_SceneEffect ? sceneBackground(*t, st) : flat(*t, st);
        if (!r)
            return nullptr;
        transition(r, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return m_SceneEffect ? r : applyFrameEffect(r, t->fmt, t->w, t->h);
    }

    void D3D12Backend::releaseEffectTargets()
    {
        for (auto& target : m_EffectTargets)
            if (target.Texture)
                deferRelease(std::move(target.Texture));
        m_EffectTargets.clear();
        m_EffectViews.Reset();
    }

    bool D3D12Backend::buildFrameEffect(const blackout::FrameProgram& program, DXGI_FORMAT format, uint32_t width, uint32_t height)
    {
        if (!program.HLSL || !program.PassCount || !program.Passes || program.PassCount > UINT_MAX || (program.ImageCount && !program.Images))
            return false;
        D3D12_DESCRIPTOR_HEAP_DESC heap{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, static_cast<UINT>(program.PassCount) };
        if (FAILED(m_Dev->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_EffectViews))))
            return false;
        if (m_EffectImages.empty())
        {
            m_EffectImages.resize(program.ImageCount);
            for (size_t i = 0; i < program.ImageCount; ++i)
            {
                const auto& image = program.Images[i];
                if (!image.Pixels || !image.RowBytes || !image.Width || !image.Height || !createEffectImage(m_EffectImages[i], image))
                    return false;
            }
        }
        for (size_t i = 0; i < program.PassCount; ++i)
        {
            const auto& pass = program.Passes[i];
            if (!pass.Vertex || !pass.Pixel)
                return false;
            for (const auto& binding : pass.Textures)
                if ((binding.Source == blackout::FrameSource::Image && binding.Index >= program.ImageCount) ||
                    (binding.Source == blackout::FrameSource::Pass && binding.Index >= i))
                    return false;
            auto& target = m_EffectTargets.emplace_back();
            target.Format = pass.Output == DXGI_FORMAT_UNKNOWN ? format : pass.Output;
            target.Pipeline = ensurePassPipeline(program.HLSL, pass.Vertex, pass.Pixel, target.Format, -1);
            if (!target.Pipeline)
                return false;
            auto desc = texture2DDesc(target.Format, width, height);
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_HEAP_PROPERTIES properties{ D3D12_HEAP_TYPE_DEFAULT };
            if (FAILED(m_Dev->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, target.State, nullptr, IID_PPV_ARGS(&target.Texture))))
                return false;
            target.View = cpu(m_EffectViews.Get(), static_cast<UINT>(i), m_RTVInc);
            m_Dev->CreateRenderTargetView(target.Texture.Get(), nullptr, target.View);
        }
        return true;
    }

    ID3D12Resource* D3D12Backend::applyFrameEffect(ID3D12Resource* input, DXGI_FORMAT format, uint32_t width, uint32_t height)
    {
        auto provider = m_FrameProvider;
        const auto* program = m_FrameProgram;
        const bool changed = provider != m_EffectProvider || program != m_EffectProgram;
        if (changed)
        {
            for (auto& image : m_EffectImages)
                if (image)
                    deferRelease(std::move(image));
            m_EffectImages.clear();
            m_EffectProvider = std::move(provider);
            m_EffectProgram = program;
        }
        if (changed || (program && (format != m_EffectFormat || width != m_EffectWidth || height != m_EffectHeight)))
        {
            releaseEffectTargets();
            m_EffectFormat = format;
            m_EffectWidth = width;
            m_EffectHeight = height;
            m_EffectReady = program && buildFrameEffect(*program, format, width, height);
            if (m_EffectReady)
                LOGR("Frame effect: %zu passes at %ux%u", program->PassCount, width, height);
            if (program && !m_EffectReady)
            {
                releaseEffectTargets();
                for (auto& image : m_EffectImages)
                    if (image)
                        deferRelease(std::move(image));
                m_EffectImages.clear();
                LOGE("Frame effect initialization failed for %ux%u", width, height);
            }
        }
        if (!m_EffectReady)
            return input;
        const float metrics[8]{ 1.f / width, 1.f / height, float(width), float(height) };
        for (size_t i = 0; i < program->PassCount; ++i)
        {
            auto& target = m_EffectTargets[i];
            const auto& pass = program->Passes[i];
            ID3D12Resource* textures[3]{};
            DXGI_FORMAT formats[3]{};
            for (size_t n = 0; n < std::size(textures); ++n)
            {
                const auto& binding = pass.Textures[n];
                switch (binding.Source)
                {
                case blackout::FrameSource::Input:
                    textures[n] = input;
                    formats[n] = format;
                    break;
                case blackout::FrameSource::Image:
                    textures[n] = m_EffectImages[binding.Index].Get();
                    formats[n] = program->Images[binding.Index].Format;
                    break;
                case blackout::FrameSource::Pass:
                    textures[n] = m_EffectTargets[binding.Index].Texture.Get();
                    formats[n] = m_EffectTargets[binding.Index].Format;
                    break;
                case blackout::FrameSource::None:
                    break;
                }
            }
            transition(target.Texture.Get(), target.State, D3D12_RESOURCE_STATE_RENDER_TARGET);
            if (pass.Clear)
            {
                constexpr float clear[4]{};
                m_Cl->ClearRenderTargetView(target.View, clear, 0, nullptr);
            }
            drawPass(target.Pipeline, target.View, width, height, textures, formats, metrics, -1);
            transition(target.Texture.Get(), target.State, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        return m_EffectTargets.back().Texture.Get();
    }

    bool D3D12Backend::createEffectImage(ComPtr<ID3D12Resource>& r, const blackout::FrameImage& image)
    {
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC td = texture2DDesc(image.Format, image.Width, image.Height);
        D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
        if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, st, nullptr, IID_PPV_ARGS(&r))))
        {
            return false;
        }
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows{};
        UINT64 bytes{}, total{};
        m_Dev->GetCopyableFootprints(&td, 0, 1, 0, &footprint, &rows, &bytes, &total);
        if (!rows || total == UINT64_MAX || bytes > image.RowBytes)
            return false;
        Alloc a = upload(total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        for (UINT y = 0; y < rows; ++y)
            std::memcpy(a.CPU + size_t(y) * footprint.Footprint.RowPitch, image.Pixels + size_t(y) * image.RowBytes, bytes);
        D3D12_TEXTURE_COPY_LOCATION dl{ r.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
        D3D12_TEXTURE_COPY_LOCATION sl{ a.Res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
        sl.PlacedFootprint = footprint;
        sl.PlacedFootprint.Offset = a.Off;
        m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        transition(r.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return true;
    }

    void D3D12Backend::drawSDRFrame(ID3D12Resource* r, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE destination, bool passes)
    {
        float black[4] = { 0, 0, 0, 1 };
        m_Cl->ClearRenderTargetView(destination, black, 0, nullptr);
        m_Cl->OMSetRenderTargets(1, &destination, FALSE, nullptr);
        m_BoundRt = m_BoundDs = nullptr;
        blitFrame(r, format, BGRA);
        if (passes)
            recordOutputPasses(destination);
    }

    bool D3D12Backend::ensureOutTargets()
    {
        if (m_Out[s_OutFrame] && m_Out[s_OutPanel] && m_OutW == m_BbW && m_OutH == m_BbH)
            return true;
        m_OutW = m_BbW;
        m_OutH = m_BbH;
        return createOutTarget(s_OutFrame, s_OutFrameFormat) && createOutTarget(s_OutPanel, BGRA);
    }

    bool D3D12Backend::createOutTarget(int i, DXGI_FORMAT fmt)
    {
        if (m_Out[i])
            deferRelease(std::move(m_Out[i]));
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC td = texture2DDesc(fmt, m_BbW, m_BbH);
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        m_OutState[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
        HRESULT hr = m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, m_OutState[i], nullptr, IID_PPV_ARGS(&m_Out[i]));
        if (FAILED(hr))
        {
            LOGE("d3d12: no %ux%u HDR10 output target", m_BbW, m_BbH);
            return false;
        }
        m_Dev->CreateRenderTargetView(m_Out[i].Get(), nullptr, outView(i));
        return true;
    }

    // frame and panel into their own targets, then both into the back buffer as HDR10, panel at SDR white
    void D3D12Backend::drawHDRFrame(ID3D12Resource* r, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE destination, bool passes)
    {
        D3D12_CPU_DESCRIPTOR_HANDLE frame = outView(s_OutFrame);
        D3D12_CPU_DESCRIPTOR_HANDLE panel = outView(s_OutPanel);
        float clear[4] = { 0, 0, 0, 0 };
        for (int i = 0; i < OutTargets; i++)
        {
            transition(m_Out[i].Get(), m_OutState[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        m_Cl->ClearRenderTargetView(frame, clear, 0, nullptr);
        m_Cl->ClearRenderTargetView(panel, clear, 0, nullptr);
        m_Cl->OMSetRenderTargets(1, &frame, FALSE, nullptr);
        m_BoundRt = m_BoundDs = nullptr;
        blitFrame(r, format, s_OutFrameFormat);
        m_Cl->OMSetRenderTargets(1, &panel, FALSE, nullptr);
        if (passes)
            recordOutputPasses(panel);
        begin();
        for (int i = 0; i < OutTargets; i++)
        {
            transition(m_Out[i].Get(), m_OutState[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        ID3D12Resource* const src[3] = { m_Out[s_OutFrame].Get(), m_Out[s_OutPanel].Get(), nullptr };
        const DXGI_FORMAT fmt[3] = { s_OutFrameFormat, BGRA, BGRA };
        float p[8] = { m_PaperNits, m_PeakNits, 0, 0 };
        if (!pass(m_HDRSource.c_str(), "vs", "hdr10", HDR10Format, destination, m_BbW, m_BbH, src, fmt, p, -1) && m_HDRGrading)
        {
            LOGE("d3d12: the HDR grading did not compile, using plain HDR output");
            composeHDRSource(PlainGradingHLSL);
            pass(m_HDRSource.c_str(), "vs", "hdr10", HDR10Format, destination, m_BbW, m_BbH, src, fmt, p, -1);
        }
    }

    // the frame letterboxed to the game's aspect into the bound target
    void D3D12Backend::blitFrame(ID3D12Resource* r, DXGI_FORMAT format, DXGI_FORMAT rtv)
    {
        float uv[4] = { 0, 0, 1, 1 };
        const auto vp = presentationViewport();
        D3D12_RECT scissor{ 0, 0, LONG(m_BbW), LONG(m_BbH) };
        m_Cl->RSSetViewports(1, &vp);
        m_Cl->RSSetScissorRects(1, &scissor);
        auto filter = mods::service<mods::ColourFilter>("display.colour-matrix.1");
        if (r)
            blit(r, format, uv, { .Gamma = m_Gamma, .RTV = rtv, .Colour = filter ? filter->matrix() : nullptr });
    }

    void D3D12Backend::recordOutputPasses(D3D12_CPU_DESCRIPTOR_HANDLE destination)
    {
        const auto revision = mods::serviceRevision();
        if (revision != m_OutputRevision)
        {
            m_OutputPasses.clear();
            for (const auto* prefix : { blackout::TargetOutputPassPrefix, blackout::OutputPassPrefix })
            {
                for (const auto& service : mods::services(prefix))
                    m_OutputPasses.emplace_back(std::static_pointer_cast<const blackout::OutputPass>(service));
            }
            m_OutputRevision = revision;
        }
        if (m_OutputPasses.empty())
            return;
        const auto vp = presentationViewport();
        const blackout::OutputFrame frame{ m_Dev.Get(), m_Cl.Get(), m_BbW, m_BbH, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, this, allocatePass, retainPass, destination.ptr };
        for (const auto& entry : m_OutputPasses)
        {
            if (auto pass = entry.lock())
            {
                setBlitTarget(destination, m_BbW, m_BbH);
                pass->record(frame);
            }
        }
        setBlitTarget(destination, m_BbW, m_BbH);
    }

    void D3D12Backend::advanceTrace(const Surface& front)
    {
        if (m_Trace)
        {
            auto* target = m_Holding ? &m_HoldCanvas : findTarget(front, false);
            m_Trace->end(traceReadback(), traceTarget(target));
            m_Trace.reset();
        }
        const bool requested = g_capture.exchange(false);
        if (auto observer = mods::service<blackout::RenderTrace>(blackout::RenderTraceService); observer && observer->begin(m_Presents, requested))
            m_Trace = std::move(observer);
    }

    void D3D12Backend::uploadGammaRamp()
    {
        constexpr uint32_t kRampBytes = 256 * 4; // one BGRA texel per ramp entry
        m_RampDirty = false;
        Alloc a = upload(kRampBytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        bool identity = true;
        for (int i = 0; i < 256; i++)
        {
            uint8_t* p = a.CPU + i * 4;
            p[0] = m_Ramp[s_RampBlue + i];
            p[1] = m_Ramp[s_RampGreen + i];
            p[2] = m_Ramp[s_RampRed + i];
            p[3] = 255;
            identity &= m_Ramp[s_RampRed + i] == i && m_Ramp[s_RampGreen + i] == i && m_Ramp[s_RampBlue + i] == i;
        }
        m_Gamma = !identity;
        transition(m_LUT.Get(), m_LUTState, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION dl{ m_LUT.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
        D3D12_TEXTURE_COPY_LOCATION sl{ a.Res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
        sl.PlacedFootprint.Offset = a.Off;
        sl.PlacedFootprint.Footprint = { DXGI_FORMAT_B8G8R8A8_UNORM, 256, 1, 1, kRampBytes };
        m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
    }

    void D3D12Backend::releaseOldTextures()
    {
        constexpr uint64_t kSweepEvery = 60;   // presents between sweeps
        constexpr size_t kTexturesKept = 2048; // no sweep below this many
        constexpr uint64_t kIdleFrames = 600;
        // textures unused for ten seconds go, levels stream theirs in and out
        if (m_Presents % kSweepEvery != 0 || m_Textures.size() <= kTexturesKept)
            return;
        for (auto it = m_Textures.begin(); it != m_Textures.end();)
        {
            if (it->second.Frame + kIdleFrames < m_Presents)
            {
                currentFrame().Garbage.push_back(it->second.Res);
                dropSubstitute(it->second.Substitute);
                it = m_Textures.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void D3D12Backend::resetFrame()
    {
        Frame& f = currentFrame();
        if (f.Fence && m_Fence->GetCompletedValue() < f.Fence)
        {
            auto perf_wait = PerfClock::now();
            waitFence(f.Fence);
            FramePerf.Wait += perfMs(perf_wait);
        }
        f.Alloc->Reset();
        f.Garbage.clear();
        f.VideoLeases.clear();
        f.OutputReferences.clear();
        f.Used = 0;
        f.SRV = 0;
        m_Cl->Reset(f.Alloc.Get(), nullptr);
        begin();
    }

    void D3D12Backend::countFPS()
    {
        m_FPSN++;
        auto now = std::chrono::steady_clock::now();
        double el = std::chrono::duration<double>(now - m_FPST).count();
        if (el >= 0.5)
        {
            app::recordFrameRate(static_cast<float>(m_FPSN / el));
            m_FPSN = 0;
            m_FPST = now;
        }
    }

    void D3D12Backend::Present(const Surface& front)
    {
        PerfScope perf_present{ FramePerf.Present };
        advanceTrace(front);
        updateHDRDisplay();
        resizeSwap();
        Target* t = ensureTarget(front, false);
        if (t && latchCPUWrite(*t))
            uploadTarget(*t, front);
        if (m_RampDirty)
            uploadGammaRamp();
        transition(m_LUT.Get(), m_LUTState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        if (m_Holding)
            t = &m_HoldCanvas;
        const bool repeat = std::exchange(m_RepeatFrame, false);
        if (m_Swap)
        {
            const uint32_t bi = m_Swap->GetCurrentBackBufferIndex();
            drawFrame(t, bi);
            if (!repeat)
                generateFrames(bi);
        }
        submit(false);
        m_PresentFence[m_Presents % (Frames + 1)].store(m_FenceValue);
        bool vsync = app::verticalSync();
        auto perf_swap = PerfClock::now();
        // a frame the display has no room for is dropped, the title keeps its own time
        if (m_Swap && !repeat && m_Display.acquire())
            m_Swap->Present(vsync ? 1 : 0, !vsync && m_Tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
        FramePerf.Swap += perfMs(perf_swap);

        m_Presents++;
        m_PresentsSeen.store(m_Presents);
        m_Frame++;
        releaseOldTextures();
        resetFrame();
        countFPS();
        if (diag::Perf())
            logPerf();
        applySettings();
        beginUpscaling();
    }

    void D3D12Backend::applySettings()
    {
        auto surfaces = mods::service<blackout::VideoSurfaceProvider>(blackout::VideoSurfaceService);
        if (surfaces != m_VideoSurfaces)
        {
            m_VideoSerial = 0;
            if (surfaces)
                surfaces->setDevice(m_Dev.Get());
            m_VideoSurfaces = std::move(surfaces);
        }
        m_Replacements = mods::service<blackout::TextureReplacements>(blackout::TextureReplacementService);
        m_ReplacementRevision = m_Replacements ? m_Replacements->revision() : 0;
        m_ReplacementArrivals = m_Replacements ? m_Replacements->arrivals() : 0;
        m_SubstituteBytes = 0;
        auto video = mods::service<blackout::VideoTexture>(blackout::VideoTextureService);
        if (m_VideoTexture.Res && (video != m_VideoProvider || m_Presents - m_LastVideoPresent > 3))
        {
            deferRelease(std::move(m_VideoTexture.Res));
            m_VideoSerial = 0;
        }
        m_VideoProvider = std::move(video);
        float want = app::RenderScale(m_GuestH);
        // an upscaler with its own quality levels sets the render resolution
        if (const auto upscaler = mods::service<blackout::Upscaler>(blackout::UpscalerService))
        {
            if (const float ratio = upscaler->renderRatio(); ratio > 0)
                want = std::max(app::WindowOutput::dimensions().height * ratio / std::max(1u, m_GuestH), 0.1f);
        }
        updateFrameGeneration();
        readLayerSampling();
        readOutputPolicy();
        m_RasterSampling = mods::service<blackout::RasterSampling>(blackout::RasterSamplingService);
        uint32_t msaa = m_RasterSampling ? m_RasterSampling->sceneSamples() : 0;
        if (std::fabs(want - m_Scale) > 1e-4f || msaa != m_MSAASet)
        {
            Flush();
            for (auto& [target, storage] : m_PresentationSurfaces)
                releaseAlternate(storage);
            m_PresentationSurfaces.clear();
            for (auto& [key, tg] : m_Targets) (tg.depth ? m_FreeDSV : m_FreeRTV).push_back(tg.view);
            m_Targets.clear();
            m_Scale = want;
            if (msaa != m_MSAASet)
            {
                m_MSAASet = msaa;
                m_MSAA = samples(m_MSAASet);
            }
            m_BoundRt = m_BoundDs = nullptr;
            releaseUpscaling();
        }
    }

} // namespace gpu::d3d12
