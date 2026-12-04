// The frame handed to a mod's upscaler: the motion of the world from the game's depth, and the switch
// from render to window resolution that the upscaled picture makes
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

        // The depth of the world before the first-person weapon is kept; once the weapon is drawn, where the
        // depth has changed it is the weapon, which moves with the camera. Elsewhere the surface is carried
        // into the last frame's camera.
        const char* s_MotionHLSL = R"(
cbuffer Motion : register(b1) { row_major float4x4 reprojection; float4 viewport; float4 terms; float2 jitter; float weapon; };
#ifdef MS
Texture2DMS<float> depth : register(t0);
float stored(int2 pixel) { return depth.Load(pixel, 0); }
#else
Texture2D<float> depth : register(t0);
float stored(int2 pixel) { return depth.Load(int3(pixel, 0)); }
#endif
Texture2D<float> world : register(t1);
float4 vs(uint id : SV_VertexID) : SV_Position {
    return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1);
}
float keep(float4 position : SV_Position) : SV_Target {
    return stored(int2(position.xy));
}
struct Out { float2 motion : SV_Target0; float depth : SV_Target1; };
Out trace(float4 position : SV_Position) {
    Out o;
    o.depth = stored(int2(position.xy));
    o.motion = 0;
    if (weapon > 0 && o.depth != world.Load(int3(position.xy, 0)))
        return o;
    const float2 pixel = position.xy - jitter;
    const float2 ndc = (pixel - viewport.xy) / viewport.zw * float2(2, -2) + float2(-1, 1);
    const float4 before = mul(float4(ndc, (o.depth - terms.x) / (terms.y - terms.x), 1), reprojection);
    if (before.w > 0)
        o.motion = (before.xy / before.w * float2(0.5, -0.5) + 0.5) * viewport.zw + viewport.xy - pixel;
    return o;
}
)";

        constexpr DXGI_FORMAT s_DepthCopy = DXGI_FORMAT_R32_FLOAT, s_Motion = DXGI_FORMAT_R16G16_FLOAT;
        constexpr D3D12_RESOURCE_STATES s_Readable = D3D12_RESOURCE_STATES(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        // A draw's triangles as they were streamed out, this frame's and the last's, written where they are the surface
        // seen: motion of the vertices' own, whatever moved them
        const char* s_ObjectHLSL = R"(
cbuffer Object : register(b2) { float2 size; float nearPlane; float spare; };
#ifdef MS
Texture2DMS<float> depth : register(t0);
float stored(int2 pixel) { return depth.Load(pixel, 0); }
#else
Texture2D<float> depth : register(t0);
float stored(int2 pixel) { return depth.Load(int3(pixel, 0)); }
#endif
struct In { float4 now : POSITION0; float4 before : POSITION1; };
struct V { float4 position : SV_Position; float4 now : TEXCOORD0; float4 before : TEXCOORD1; };
V vs(In i) {
    V v;
    v.position = i.now; v.now = i.now; v.before = i.before;
    return v;
}
float2 ps(V v) : SV_Target0 {
    float z = v.position.z;
    if (nearPlane > 0) {
        // under the plane the draw wrote its own depth, as its pixel shader does
        const float share = 1.0 / 4096;
        z = v.position.w < nearPlane ? share * v.position.w / nearPlane : share + (1 - share) * z;
    }
    // a multisampled sample stands up to a pixel from the centre
    const float slack = abs(ddx(z)) + abs(ddy(z)) + 4.0 / 16777215;
    if (v.before.w <= 0 || abs(stored(int2(v.position.xy)) - z) > slack)
        discard;
    const float2 motion = (v.before.xy / v.before.w - v.now.xy / v.now.w) * float2(0.5, -0.5) * size;
    // further than a quarter of the picture is another surface's past
    if (dot(motion, motion) > size.x * size.x / 16)
        discard;
    return motion;
}
)";

    } // namespace

    struct D3D12Backend::MotionConstants
    {
        float Reprojection[16];
        float Viewport[4]; // left, top, width, height in pixels
        float Terms[4];    // the depth range written into
        float Jitter[2];
        float Weapon;
    };

    void D3D12Backend::beginUpscaling()
    {
        auto upscaler = mods::service<blackout::Upscaler>(blackout::UpscalerService);
        if (!upscaler && m_TemporalView.upscales())
            releaseUpscaling();
        const auto output = presentationViewport();
        const blackout::UpscaleSizes sizes{ std::uint32_t(std::lround(m_GuestW * m_Scale)), std::uint32_t(std::lround(m_GuestH * m_Scale)),
                                            std::uint32_t(std::max(1.f, output.Width)), std::uint32_t(std::max(1.f, output.Height)) };
        m_TemporalView.begin(std::move(upscaler), sizes, m_Presents);
        m_World = {};
    }

    void D3D12Backend::releaseUpscaling()
    {
        m_ObjectMotion.release(currentFrame().Garbage);
        for (Target* image : { &m_WorldDepth, &m_FinalDepth, &m_Motion, &m_Upscaled })
        {
            if (!image->res)
                continue;
            m_FreeRTV.push_back(image->view);
            deferRelease(std::move(image->res));
            *image = {};
        }
        m_World = {};
    }

    bool D3D12Backend::configureImage(Target& image, DXGI_FORMAT format, std::uint32_t width, std::uint32_t height, D3D12_RESOURCE_FLAGS flags)
    {
        image.fmt = format;
        return configureCanvas(image, width, height, 1, flags);
    }

    // a full screen pass over the world's depth, writing the images
    bool D3D12Backend::motionPass(const char* entry, std::span<Target* const> images, const MotionConstants* constants)
    {
        auto* depth = m_World.Depth;
        const bool ms = sampleCount(*depth) > 1;
        auto& pipeline = m_MotionPipelines[std::uint32_t(ms) | std::uint32_t(images.size()) << 1];
        if (!pipeline)
        {
            const std::string source = std::string(ms ? "#define MS\n" : "") + s_MotionHLSL;
            std::uint64_t hash;
            ID3DBlob* vs = compile(source, "vs", "vs_5_0", hash);
            ID3DBlob* ps = compile(source, entry, "ps_5_0", hash);
            if (!vs || !ps)
                return false;
            auto description = fullScreenPipelineDesc(vs, ps, images[0]->fmt);
            description.NumRenderTargets = UINT(images.size());
            for (std::size_t i = 1; i < images.size(); ++i)
            {
                description.RTVFormats[i] = images[i]->fmt;
                description.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            }
            description.BlendState.IndependentBlendEnable = images.size() > 1;
            if (FAILED(m_Dev->CreateGraphicsPipelineState(&description, IID_PPV_ARGS(&pipeline))))
                return false;
        }
        transition(depth->res.Get(), depth->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const auto slot = allocSRVSlots(4);
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        view.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (!ms)
            view.Texture2D.MipLevels = 1;
        m_Dev->CreateShaderResourceView(depth->res.Get(), &view, cpu(m_SRVHeap.Get(), slot, m_SRVInc));
        view = { s_DepthCopy, D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING };
        view.Texture2D.MipLevels = 1;
        const bool weapon = constants && constants->Weapon > 0;
        if (weapon)
            transition(m_WorldDepth.res.Get(), m_WorldDepth.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        for (std::uint32_t i = 1; i < 4; ++i)
            m_Dev->CreateShaderResourceView(i == 1 && weapon ? m_WorldDepth.res.Get() : nullptr, &view, cpu(m_SRVHeap.Get(), slot + i, m_SRVInc));
        D3D12_CPU_DESCRIPTOR_HANDLE views[2];
        for (std::size_t i = 0; i < images.size(); ++i)
        {
            transition(images[i]->res.Get(), images[i]->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            views[i] = targetView(*images[i]);
        }
        m_Cl->OMSetRenderTargets(UINT(images.size()), views, FALSE, nullptr);
        setFullViewport(images[0]->w, images[0]->h);
        const auto cb = upload(256, 256);
        if (constants)
            std::memcpy(cb.CPU, constants, sizeof(*constants));
        drawFullScreen(pipeline.Get(), cb.GPU, slot);
        m_BoundRt = m_BoundDs = nullptr;
        return true;
    }

    void D3D12Backend::keepWorld(Target& colour, Target& depth, const D3D12_VIEWPORT& view)
    {
        if (!m_TemporalView.planned())
            return;
        m_World = { &colour, &depth, view };
        if (!configureImage(m_WorldDepth, s_DepthCopy, depth.w, depth.h) || !motionPass("keep", std::array{ &m_WorldDepth }, nullptr))
            m_World = {};
    }

    void D3D12Backend::traceMotion(bool weapon)
    {
        if (!m_World.Depth || m_World.Traced || !m_TemporalView.planned())
            return;
        const auto width = m_World.Depth->w, height = m_World.Depth->h;
        if (!configureImage(m_Motion, s_Motion, width, height) || !configureImage(m_FinalDepth, s_DepthCopy, width, height))
            return;
        const auto& view = m_World.View;
        const auto& plan = m_TemporalView.plan();
        MotionConstants constants{ {}, { view.TopLeftX, view.TopLeftY, view.Width, view.Height }, { view.MinDepth, view.MaxDepth }, { plan.JitterX, plan.JitterY }, weapon ? 1.f : 0.f };
        std::ranges::copy(m_TemporalView.reprojection(), constants.Reprojection);
        m_World.Traced = motionPass("trace", std::array{ &m_Motion, &m_FinalDepth }, &constants);
        if (m_World.Traced && !m_TemporalView.reset())
            traceObjects();
    }

    void D3D12Backend::traceObjects()
    {
        const auto pairs = m_ObjectMotion.pairs(*m_Cl.Get(), m_Presents);
        if (pairs.empty())
            return;
        auto& depth = *m_World.Depth;
        const bool ms = sampleCount(depth) > 1;
        auto& pipeline = m_ObjectPipelines[ms];
        if (!pipeline)
        {
            const std::string source = std::string(ms ? "#define MS\n" : "") + s_ObjectHLSL;
            std::uint64_t hash;
            ID3DBlob* vs = compile(source, "vs", "vs_5_0", hash);
            ID3DBlob* ps = compile(source, "ps", "ps_5_0", hash);
            if (!vs || !ps)
                return;
            static constexpr D3D12_INPUT_ELEMENT_DESC s_Positions[]{
                { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "POSITION", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }
            };
            auto description = fullScreenPipelineDesc(vs, ps, s_Motion);
            description.InputLayout = { s_Positions, UINT(std::size(s_Positions)) };
            description.RasterizerState.DepthClipEnable = FALSE;
            if (FAILED(m_Dev->CreateGraphicsPipelineState(&description, IID_PPV_ARGS(&pipeline))))
                return;
        }
        // the camera's motion pass left the depth readable
        transition(depth.res.Get(), depth.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const auto slot = allocSRVSlots(4);
        D3D12_SHADER_RESOURCE_VIEW_DESC view{ DXGI_FORMAT_R24_UNORM_X8_TYPELESS, ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D,
                                              D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING };
        if (!ms)
            view.Texture2D.MipLevels = 1;
        m_Dev->CreateShaderResourceView(depth.res.Get(), &view, cpu(m_SRVHeap.Get(), slot, m_SRVInc));
        for (std::uint32_t i = 1; i < 4; ++i) m_Dev->CreateShaderResourceView(nullptr, &view, cpu(m_SRVHeap.Get(), slot + i, m_SRVInc));
        transition(m_Motion.res.Get(), m_Motion.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto target = targetView(m_Motion);
        m_Cl->OMSetRenderTargets(1, &target, FALSE, nullptr);
        // drawn over the picture as it was jittered
        const auto& plan = m_TemporalView.plan();
        const D3D12_VIEWPORT viewport{ plan.JitterX, plan.JitterY, float(m_Motion.w), float(m_Motion.h), 0, 1 };
        m_Cl->RSSetViewports(1, &viewport);
        m_Cl->SetGraphicsRootDescriptorTable(2, gpu(m_SRVHeap.Get(), slot, m_SRVInc));
        m_Cl->SetPipelineState(pipeline.Get());
        m_Cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for (const auto& pair : pairs)
        {
            const float constants[4]{ float(m_Motion.w), float(m_Motion.h), pair.NearPlane, 0 };
            m_Cl->SetGraphicsRoot32BitConstants(4, 4, constants, 0);
            const D3D12_VERTEX_BUFFER_VIEW buffers[]{ pair.Current, pair.Previous };
            m_Cl->IASetVertexBuffers(0, 2, buffers);
            m_Cl->RSSetScissorRects(1, &pair.Scissor);
            m_Cl->DrawInstanced(pair.Vertices, 1, 0, 0);
        }
        m_BoundRt = m_BoundDs = nullptr;
    }

    bool D3D12Backend::recordUpscaler(Target& colour, ID3D12Resource* source, D3D12_RESOURCE_STATES& state)
    {
        const auto output = presentationViewport();
        const auto width = std::uint32_t(std::max(1.f, output.Width)), height = std::uint32_t(std::max(1.f, output.Height));
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{ colour.fmt };
        const bool stores = SUCCEEDED(m_Dev->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) &&
                            (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE);
        if (!configureImage(m_Upscaled, stores ? colour.fmt : DXGI_FORMAT_R8G8B8A8_UNORM, width, height, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
            return false;
        transition(source, state, s_Readable);
        transition(m_FinalDepth.res.Get(), m_FinalDepth.state, s_Readable);
        transition(m_Motion.res.Get(), m_Motion.state, s_Readable);
        transition(m_Upscaled.res.Get(), m_Upscaled.state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        const blackout::UpscaleSizes sizes{ colour.w, colour.h, width, height };
        const blackout::UpscaleFrame frame{ m_Dev.Get(), m_Cl.Get(), source, m_FinalDepth.res.Get(), m_Motion.res.Get(), m_Upscaled.res.Get(),
                                            std::uint32_t(colour.fmt), std::uint32_t(m_Upscaled.fmt), sizes, m_TemporalView.plan(), m_TemporalView.camera(),
                                            m_TemporalView.minDepth(), m_TemporalView.maxDepth(), m_TemporalView.milliseconds(), m_TemporalView.reset(), m_Presents,
                                            this, allocatePass, retainPass };
        const bool recorded = m_TemporalView.upscaler().record(frame);
        // the upscaler may leave any heap, root signature or binding behind
        begin();
        return recorded;
    }

    void D3D12Backend::upscale(Target& target)
    {
        if (!m_TemporalView.planned() || m_World.Colour != &target)
            return;
        // a frame without the weapon's list still needs its motion
        traceMotion(false);
        const auto existing = m_PresentationSurfaces.find(&target);
        if (!m_World.Traced || (existing != m_PresentationSurfaces.end() && existing->second.Presenting))
            return;
        D3D12_RESOURCE_STATES* state;
        auto* source = flat(target, state);
        const bool recorded = source && recordUpscaler(target, source, *state);
        m_TemporalView.finish();
        if (!recorded)
            return;
        source = m_Upscaled.res.Get();
        state = &m_Upscaled.state;
        if (m_SceneEffect && m_ScenePending)
        {
            transition(source, *state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            if (auto* filtered = applyFrameEffect(source, m_Upscaled.fmt, m_Upscaled.w, m_Upscaled.h); filtered != source)
            {
                source = filtered;
                state = &m_EffectTargets.back().State;
            }
            m_ScenePending = false;
        }
        auto& storage = m_PresentationSurfaces[&target];
        storage.Alternate.fmt = target.fmt;
        if (!configureCanvas(storage.Alternate, m_Upscaled.w, m_Upscaled.h, m_IncludeForeground ? m_MSAA : 1u))
            return;
        copyToCanvas(source, *state, storage.Alternate);
        storage.exchange(target);
        m_BoundRt = m_BoundDs = nullptr;
    }

} // namespace gpu::d3d12
