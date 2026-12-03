// surfaces returned to guest memory, and frame traces
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    // the target resolved, then shrunk with o when it is not guest sized BGRA; res null on failure
    D3D12Backend::CopySource D3D12Backend::prepareCopySource(Target& t, const ShrinkOptions& o)
    {
        D3D12_RESOURCE_STATES* st;
        CopySource out{ flat(t, st), nullptr };
        if (!out.Res)
            return out;
        if (t.w != t.gw || t.h != t.gh || t.fmt != BGRA)
        {
            out.Down = shrink(out.Res, *st, t.fmt, t.gw, t.gh, o);
            out.Res = out.Down.Get();
        }
        else
        {
            transition(out.Res, *st, D3D12_RESOURCE_STATE_COPY_SOURCE);
        }
        return out;
    }

    // the CPU reads a surface the GPU drew: bring the pixels back
    void D3D12Backend::Sync(uint32_t data, uint32_t)
    {
        auto it = m_Targets.find(targetMapKey(data, false));
        if (it == m_Targets.end() || !it->second.drawn)
            return;
        PerfScope perf_sync{ FramePerf.Sync };
        FramePerf.Syncs++;
        if (diag::Perf())
        {
            LOG_FIRST(16, "perf: read-back of %08X (%ux%u guest, %ux%u host)", data, it->second.gw, it->second.gh, it->second.w, it->second.h);
        }
        Target& t = it->second;
        // src.down, when there is one, stays alive until readBack is done
        CopySource src = prepareCopySource(t, {});
        if (!src.Res)
            return;
        std::vector<uint8_t> px;
        if (!readBack(src.Res, t.gw, t.gh, px))
            return;
        // color targets are 32 bit linear in guest memory, the pitch rounds to 64 bytes
        uint32_t pitch = guestPitch(t.gw);
        uint8_t* guest = static_cast<uint8_t*>(kernel::HostPtr(data));
        for (uint32_t y = 0; y < t.gh; y++) std::memcpy(guest + size_t(y) * pitch, &px[size_t(y) * t.gw * 4], t.gw * 4);
        t.read = std::move(px);
        t.drawn = false;
        t.sig = memSig(t.data, t.bytes);
    }

    // A NOOVERWRITE lock: the console reads whatever the GPU has finished, so a surface locked every frame gets the newest
    // finished copy (a frame or two old) and the CPU never waits on the GPU; one locked now and then still waits in Sync
    void D3D12Backend::SyncLate(uint32_t data)
    {
        if (!DeliverLate(data))
            Sync(data, 0);
        RecordLate(data);
    }

    bool D3D12Backend::DeliverLate(uint32_t data)
    {
        std::lock_guard lock(m_LateLock);
        auto it = m_Late.find(data);
        if (it == m_Late.end())
            return false;
        Late& l = it->second;
        uint64_t done = m_Fence->GetCompletedValue();
        uint64_t now = m_PresentsSeen.load();
        int best = -1;
        for (int i = 0; i < Frames; i++)
        {
            bool finished = l.Fence[i] && l.Fence[i] <= done;
            bool recent = now - l.Frame[i] <= uint64_t(Frames) + 1;
            bool newest = best < 0 || l.Fence[i] > l.Fence[best];
            if (finished && recent && newest)
                best = i;
        }
        if (best < 0)
        {
            if (diag::Perf())
            {
                LOG_FIRST(16, "perf: late %08X nothing finished: done %llu now %llu, slots %llu/%llu %llu/%llu %llu/%llu", data, (unsigned long long)done, (unsigned long long)now, (unsigned long long)l.Fence[0], (unsigned long long)l.Frame[0], (unsigned long long)l.Fence[1], (unsigned long long)l.Frame[1], (unsigned long long)l.Fence[2], (unsigned long long)l.Frame[2]);
            }
            return false;
        }
        if (l.Fence[best] > l.Delivered)
        {
            uint8_t* p = nullptr;
            // the last row is not padded to the pitch: a range to the end of the pitch fails to map
            D3D12_RANGE rr{ 0, size_t(l.RowPitch) * (l.Gh - 1) + l.Gw * 4 };
            if (FAILED(l.Rb[best]->Map(0, &rr, reinterpret_cast<void**>(&p))))
                return false;
            uint32_t pitch = guestPitch(l.Gw);
            uint8_t* dst = static_cast<uint8_t*>(kernel::HostPtr(data));
            for (uint32_t y = 0; y < l.Gh; y++) std::memcpy(dst + size_t(y) * pitch, p + size_t(y) * l.RowPitch, l.Gw * 4);
            D3D12_RANGE none{ 0, 0 };
            l.Rb[best]->Unmap(0, &none);
            l.Delivered = l.Fence[best];
        }
        return true;
    }

    // a slot set for another size: its buffers go with the frame
    void D3D12Backend::resetLate(Late& l, const Target& t)
    {
        auto& garbage = currentFrame().Garbage;
        for (auto& r : l.Rb)
        {
            if (r)
                garbage.push_back(r);
        }
        if (l.Down)
            garbage.push_back(l.Down);
        l = Late{};
        l.Gw = t.gw;
        l.Gh = t.gh;
    }

    // the target as a guest sized BGRA copy source, shrunk into l.down when it is not one already
    ID3D12Resource* D3D12Backend::prepareLateSource(Target& t, Late& l)
    {
        ShrinkOptions reuse{ .Into = l.Down.Get(), .IntoState = l.DownState };
        CopySource src = prepareCopySource(t, reuse);
        if (src.Down)
        {
            l.Down = src.Down;
            l.DownState = D3D12_RESOURCE_STATE_COPY_SOURCE;
        }
        return src.Res;
    }

    // src into the readback buffer of the slot, made on first use
    void D3D12Backend::recordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src)
    {
        D3D12_RESOURCE_DESC rd = src->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
        UINT rows;
        UINT64 row_size;
        UINT64 bytes;
        m_Dev->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_size, &bytes);
        if (!l.Rb[slot])
        {
            D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_READBACK };
            D3D12_RESOURCE_DESC bd = bufferDesc(bytes);
            if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&l.Rb[slot]))))
            {
                return;
            }
        }
        D3D12_TEXTURE_COPY_LOCATION dl{ l.Rb[slot].Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
        dl.PlacedFootprint = fp;
        D3D12_TEXTURE_COPY_LOCATION sl{ src, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
        m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        l.RowPitch = fp.Footprint.RowPitch;
        l.Fence[slot] = m_FenceValue + 1; // the next submit carries it
        l.Frame[slot] = m_Presents;
        l.Next = (slot + 1) % Frames;
    }

    void D3D12Backend::RecordLate(uint32_t data)
    {
        auto it = m_Targets.find(targetMapKey(data, false));
        if (it == m_Targets.end())
            return;
        Target& t = it->second;
        PerfScope perf_sync{ FramePerf.Sync };
        FramePerf.Lates++;
        // what DeliverLate or Sync left in guest memory is no CPU write to upload back
        t.sig = memSig(t.data, t.bytes);
        t.read.clear();
        std::lock_guard lock(m_LateLock);
        Late& l = m_Late[data];
        if (l.Gw != t.gw || l.Gh != t.gh)
        {
            if (diag::Perf())
                LOG_FIRST(16, "perf: late %08X ring reset, %ux%u -> %ux%u", data, l.Gw, l.Gh, t.gw, t.gh);
            resetLate(l, t);
        }
        // a copy for a later lock, unless the GPU is a whole ring behind
        uint32_t slot = l.Next;
        if (l.Fence[slot] > m_Fence->GetCompletedValue())
            return;
        ID3D12Resource* src = prepareLateSource(t, l);
        if (!src)
            return;
        recordLateCopy(l, slot, src);
    }

    // filters src into a new w x h target, left as a copy source
    ComPtr<ID3D12Resource> D3D12Backend::shrink(ID3D12Resource* src, D3D12_RESOURCE_STATES& st, DXGI_FORMAT fmt, uint32_t w, uint32_t h, const ShrinkOptions& o)
    {
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC td = texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, w, h);
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = td.Format;
        ComPtr<ID3D12Resource> down = o.Into;
        D3D12_RESOURCE_STATES down_state = o.Into ? o.IntoState : D3D12_RESOURCE_STATE_RENDER_TARGET;
        FramePerf.Shrinks++;
        if (m_FreeRTV.empty())
            return nullptr;
        if (down)
        {
            transition(down.Get(), down_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        else if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, IID_PPV_ARGS(&down))))
        {
            return nullptr;
        }
        // borrows the next free view without taking it, only for this recording
        D3D12_CPU_DESCRIPTOR_HANDLE rh = cpu(m_RTVHeap.Get(), m_FreeRTV.back(), m_RTVInc);
        m_Dev->CreateRenderTargetView(down.Get(), nullptr, rh);
        transition(src, st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        setBlitTarget(rh, w, h);
        float uv[4] = { 0, 0, 1, 1 };
        blit(src, fmt, uv, { .Alpha = true, .Taps = o.Taps, .Mul = o.Mul });
        transition(down.Get(), down_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        return down;
    }

    // a BGRA copy source to the CPU, rows packed; waits for the GPU
    bool D3D12Backend::readBack(ID3D12Resource* res, uint32_t w, uint32_t h, std::vector<uint8_t>& out)
    {
        D3D12_RESOURCE_DESC rd = res->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
        UINT rows;
        UINT64 row_size;
        UINT64 bytes;
        m_Dev->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_size, &bytes);
        ComPtr<ID3D12Resource> rb;
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_READBACK };
        D3D12_RESOURCE_DESC bd = bufferDesc(bytes);
        if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb))))
        {
            return false;
        }
        D3D12_TEXTURE_COPY_LOCATION dl{ rb.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
        dl.PlacedFootprint = fp;
        D3D12_TEXTURE_COPY_LOCATION sl{ res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
        m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        Flush();
        uint8_t* p = nullptr;
        rb->Map(0, nullptr, reinterpret_cast<void**>(&p));
        out.resize(size_t(w) * h * 4);
        for (uint32_t y = 0; y < h; y++) std::memcpy(&out[size_t(y) * w * 4], p + size_t(y) * fp.Footprint.RowPitch, w * 4);
        rb->Unmap(0, nullptr);
        return true;
    }

    blackout::TraceTarget D3D12Backend::traceTarget(Target* t)
    {
        return t ? blackout::TraceTarget{ t, t->data, t->w, t->h, t->gw, t->gh, 1.f } : blackout::TraceTarget{};
    }

    blackout::TraceReadback D3D12Backend::traceReadback()
    {
        return { this, [](void* context, uint32_t address, bool depth)
        {
            auto& targets = static_cast<D3D12Backend*>(context)->m_Targets;
            auto it = targets.find(targetMapKey(address, depth));
            return traceTarget(it == targets.end() ? nullptr : &it->second);
        }, [](void* context, const blackout::TraceTarget& target, float scale, void* receiver, blackout::TraceReadback::Pixels pixels)
        {
            static_cast<D3D12Backend*>(context)->readTraceImage(*static_cast<Target*>(target.Resource), scale, receiver, pixels);
        } };
    }

    void D3D12Backend::readTraceImage(Target& target, float scale, void* context, blackout::TraceReadback::Pixels receive)
    {
        D3D12_RESOURCE_STATES* state;
        auto* resource = flat(target, state);
        if (!resource)
            return;
        auto format = target.depth ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : target.fmt;
        auto down = shrink(resource, *state, format, target.gw, target.gh, { .Mul = scale });
        std::vector<uint8_t> pixels;
        if (down && readBack(down.Get(), target.gw, target.gh, pixels))
            receive(context, pixels.data(), pixels.size());
    }

    void D3D12Backend::SetGamma(const uint8_t* ramp)
    {
        std::memcpy(m_Ramp, ramp, sizeof(m_Ramp));
        m_RampDirty = true;
    }

    // the slot is not reused before the caller's wait: the title runs at most one present ahead
    void D3D12Backend::WaitGpuFrame(uint64_t n)
    {
        uint64_t fence = m_PresentFence[n % (Frames + 1)].load();
        if (fence > m_Fence->GetCompletedValue())
            m_Fence->SetEventOnCompletion(fence, nullptr);
    }

} // namespace gpu::d3d12
