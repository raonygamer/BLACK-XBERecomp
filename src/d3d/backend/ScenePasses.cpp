// Passes mods record over the world before the game draws over it
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    bool D3D12Backend::allocatePass(void* context, std::uint64_t size, std::uint32_t alignment, blackout::FrameUpload& allocation)
    {
        auto& backend = *static_cast<D3D12Backend*>(context);
        if (!size || size > UploadSize || !std::has_single_bit(alignment) || alignment > 65536)
            return false;
        const auto& current = backend.currentFrame();
        const auto offset = (current.Used + alignment - 1) & ~std::uint64_t(alignment - 1);
        if (offset > UploadSize - size || !current.Map)
            return false;
        const auto chunk = backend.upload(size, alignment);
        allocation = { chunk.Res, chunk.CPU, chunk.Off, chunk.GPU };
        return true;
    }

    void D3D12Backend::retainPass(void* context, IUnknown* object)
    {
        if (object)
            static_cast<D3D12Backend*>(context)->currentFrame().OutputReferences.emplace_back(object);
    }

    void D3D12Backend::recordScenePasses(const State& s, const blackout::SceneCamera& camera)
    {
        const auto revision = mods::serviceRevision();
        if (revision != m_SceneRevision)
        {
            m_ScenePasses.clear();
            for (const auto& service : mods::services(blackout::ScenePassPrefix))
                m_ScenePasses.emplace_back(std::static_pointer_cast<const blackout::ScenePass>(service));
            m_SceneRevision = revision;
        }
        if ((m_ScenePasses.empty() && !m_TemporalView.upscales()) || m_ScenePresent == m_Presents)
            return;
        // views into smaller targets, a reflection or a monitor, are not the scene
        Target* colour = findTarget(s.rt, false);
        Target* depth = findTarget(s.zs, true);
        if (!colour || !depth || colour->gw != m_GuestW || colour->gh != m_GuestH || depth->w != colour->w || depth->h != colour->h ||
            sampleCount(*depth) != sampleCount(*colour))
            return;
        const float sx = float(colour->w) / float(colour->gw), sy = float(colour->h) / float(colour->gh);
        const auto& v = s.viewport;
        if (!v.w || !v.h)
            return;
        m_ScenePresent = m_Presents;
        transition(colour->res.Get(), colour->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        transition(depth->res.Get(), depth->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        const auto view = targetView(*colour);
        const D3D12_VIEWPORT area{ v.x * sx, v.y * sy, v.w * sx, v.h * sy, v.min_z, v.max_z };
        // passes draw into the jittered picture and need the camera that matches it
        const auto drawn = m_TemporalView.planned() ? m_TemporalView.jittered(camera, area.Width, area.Height) : camera;
        const blackout::SceneFrame frame{ m_Dev.Get(), m_Cl.Get(), colour->res.Get(), depth->res.Get(), view.ptr, std::uint32_t(colour->fmt), colour->w, colour->h,
                                          sampleCount(*colour), area.TopLeftX, area.TopLeftY, area.Width, area.Height, v.min_z, v.max_z, m_Presents, drawn, this, allocatePass, retainPass };
        for (const auto& entry : m_ScenePasses)
        {
            if (auto pass = entry.lock())
            {
                setBlitTarget(view, colour->w, colour->h);
                pass->record(frame);
                // a pass may leave any heap, root signature or binding behind
                begin();
            }
        }
        colour->drawn = true;
        if (m_TemporalView.upscales())
        {
            m_TemporalView.see(camera, v.min_z, v.max_z, m_Presents);
            keepWorld(*colour, *depth, area);
        }
    }

} // namespace gpu::d3d12
