// a frame generator's swap chain in place of the host's own, and what it is told before each present
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

    } // namespace

    void D3D12Backend::updateFrameGeneration()
    {
        auto generator = mods::service<blackout::FrameGenerator>(blackout::FrameGeneratorService);
        if (!generator || !generator->wanted() || !mods::service<blackout::Upscaler>(blackout::UpscalerService))
        {
            m_Refused.reset();
            generator.reset();
        }
        else if (generator == m_Refused.lock())
        {
            generator.reset();
        }
        if ((m_Swap && generator == m_Generator) || !IsWindow(m_Window))
            return;
        Flush();
        releaseSwapChain();
        m_Generator = std::move(generator);
        // made in SDR, the next present asks for HDR again
        m_HDRWant = m_HDROut = false;
        if (createSwapChain())
            createBackBufferViews();
    }

    void D3D12Backend::releaseSwapChain()
    {
        for (auto& buffer : m_Bb) buffer.Reset();
        m_HUDLess.Reset();
        m_Display.detach();
        m_Swap.Reset();
        if (const auto generator = std::exchange(m_Generator, nullptr))
        {
            generator->destroy();
            LOGR("Frame generation off");
        }
    }

    bool D3D12Backend::createGeneratedSwapChain(const DXGI_SWAP_CHAIN_DESC1& description, ComPtr<IDXGISwapChain1>& swapChain)
    {
        const blackout::SwapChainRequest request{ m_Factory.Get(), m_Queue.Get(), m_Window, &description };
        if (m_Generator->create(request, swapChain.ReleaseAndGetAddressOf()) && swapChain)
        {
            LOGR("Frame generation on");
            return true;
        }
        LOGR("Frame generation is not available here");
        swapChain.Reset();
        m_Refused = std::exchange(m_Generator, nullptr);
        return false;
    }

    void D3D12Backend::generateFrames(std::uint32_t bi)
    {
        if (!m_Generator)
            return;
        // a held picture is not the world the upscaler saw
        const bool world = !m_Holding && m_Shown.Frame && m_Shown.Frame->Frame == m_Presents;
        ID3D12Resource* hudLess = nullptr;
        if (world)
        {
            transition(m_FinalDepth.res.Get(), m_FinalDepth.state, ReadableState);
            transition(m_Motion.res.Get(), m_Motion.state, ReadableState);
            hudLess = drawHUDLess();
        }
        const auto format = m_Bb[bi]->GetDesc().Format;
        m_Generator->present({ m_Dev.Get(), m_Cl.Get(), m_Swap.Get(), world ? &*m_Shown.Frame : nullptr, hudLess, std::uint32_t(format), m_BbW, m_BbH, m_HDROut, m_PeakNits, m_Presents });
        // the generator may leave any heap, root signature or binding behind
        begin();
    }

    ID3D12Resource* D3D12Backend::drawHUDLess()
    {
        // a filter over the whole frame would have to run a second time
        if (!m_SceneEffect && m_EffectReady)
            return nullptr;
        D3D12_RESOURCE_STATES* state = nullptr;
        DXGI_FORMAT format{};
        if (m_Shown.Picture == m_Upscaled.res.Get())
        {
            state = &m_Upscaled.state;
            format = m_Upscaled.fmt;
        }
        else if (!m_EffectTargets.empty() && m_Shown.Picture == m_EffectTargets.back().Texture.Get())
        {
            state = &m_EffectTargets.back().State;
            format = m_EffectTargets.back().Format;
        }
        if (!state)
            return nullptr;
        const auto wanted = m_HDROut ? HDR10Format : BGRA;
        if (m_HUDLess)
        {
            const auto existing = m_HUDLess->GetDesc();
            if (existing.Format != wanted || existing.Width != m_BbW || existing.Height != m_BbH)
                deferRelease(std::move(m_HUDLess));
        }
        if (!m_HUDLess)
        {
            D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
            auto description = texture2DDesc(wanted, m_BbW, m_BbH);
            description.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            m_HUDLessState = D3D12_RESOURCE_STATE_RENDER_TARGET;
            if (FAILED(m_Dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description, m_HUDLessState, nullptr, IID_PPV_ARGS(&m_HUDLess))))
                return nullptr;
            m_Dev->CreateRenderTargetView(m_HUDLess.Get(), nullptr, hudLessView());
        }
        transition(m_Shown.Picture, *state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        transition(m_HUDLess.Get(), m_HUDLessState, D3D12_RESOURCE_STATE_RENDER_TARGET);
        drawOutput(m_Shown.Picture, format, hudLessView(), false);
        transition(m_HUDLess.Get(), m_HUDLessState, ReadableState);
        return m_HUDLess.Get();
    }

} // namespace gpu::d3d12
