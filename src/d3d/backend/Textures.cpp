// guest textures and samplers
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    DXGI_FORMAT hostFormat(Host h)
    {
        switch (h)
        {
        case Host::BC1:
            return DXGI_FORMAT_BC1_UNORM;
        case Host::BC2:
            return DXGI_FORMAT_BC2_UNORM;
        case Host::BC3:
            return DXGI_FORMAT_BC3_UNORM;
        case Host::R32F:
            return DXGI_FORMAT_R32_FLOAT;
        default:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        }
    }

    namespace
    {

        constexpr uint32_t s_FmtD16 = 0x2C;    // D3DFMT_D16
        constexpr uint32_t s_FmtLinD16 = 0x30; // D3DFMT_LIN_D16
        // a one channel replacement reads as grey and opaque
        constexpr UINT s_Grey = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 0, 0, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);

        // TexInfo::shadow of a depth texture
        uint8_t shadowDepthKind(uint32_t format)
        {
            return format == s_FmtD16 || format == s_FmtLinD16 ? 2 : 1;
        }

        TexKind textureKind(const TextureDesc& d)
        {
            if (d.cube)
                return kTexCube;
            if (d.depth > 1)
                return kTex3D;
            return kTex2D;
        }

        bool sameTexture(const Tex& tx, const TextureDesc& d)
        {
            return tx.Res && tx.D.format == d.format && tx.D.width == d.width && tx.D.height == d.height &&
                   tx.D.depth == d.depth && tx.D.levels == d.levels && tx.D.cube == d.cube && tx.D.pitch == d.pitch;
        }

        void copyLevelRows(uint8_t* out, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& fp, UINT rows, UINT64 row_size, std::span<const uint8_t> px, uint32_t pitch)
        {
            uint32_t slices = fp.Footprint.Depth;
            size_t src_rows = pitch ? px.size() / pitch / std::max(slices, 1u) : 0;
            for (uint32_t z = 0; z < slices; z++)
            {
                for (uint32_t y = 0; y < rows; y++)
                {
                    uint8_t* dst = out + (size_t(z) * rows + y) * fp.Footprint.RowPitch;
                    if (y < src_rows)
                    {
                        std::memcpy(dst, &px[(size_t(z) * src_rows + y) * pitch], std::min<size_t>(pitch, row_size));
                    }
                    else
                    {
                        std::memset(dst, 0, size_t(row_size));
                    }
                }
            }
        }

        void fillTextureView(const Tex& tx, const TextureDesc& d, D3D12_SHADER_RESOURCE_VIEW_DESC& sv)
        {
            sv.Format = tx.Fmt;
            if (d.cube)
            {
                sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
                sv.TextureCube.MipLevels = tx.Levels;
            }
            else if (d.depth > 1)
            {
                sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                sv.Texture3D.MipLevels = tx.Levels;
            }
            else
            {
                sv.Texture2D.MipLevels = tx.Levels;
            }
        }

        // a P8 texture's palette: its colours, their address (part of the texture's key) and their hash, all 0 without one
        struct StagePalette
        {
            uint32_t Colours[256] = {};
            uint32_t VA = 0;
            uint64_t Hash = 0;
        };

        // a P8 texture is decoded with the stage's palette: 256 colours, fewer by the size code in the top two bits
        void readStagePalette(const State& s, int stage, const TextureDesc& d, StagePalette& palette)
        {
            constexpr uint32_t kFmtP8 = 0x0B;      // D3DFMT_P8
            constexpr uint32_t kPaletteCommon = 0; // D3DPalette: Common, its top two bits the size code
            constexpr uint32_t kPaletteData = 4;   // D3DPalette: Data, physical address of the colours
            constexpr uint32_t kPaletteSizeShift = 30;
            if (d.format != kFmtP8 || !s.palettes[size_t(stage)])
                return;
            uint32_t header = s.palettes[size_t(stage)];
            palette.VA = mem::VirtualFromPhysical(kernel::R32(header + kPaletteData));
            uint32_t size_code = kernel::R32(header + kPaletteCommon) >> kPaletteSizeShift;
            size_t bytes = (std::size(palette.Colours) >> size_code) * sizeof(uint32_t);
            std::memcpy(palette.Colours, kernel::HostPtr(palette.VA), bytes);
            palette.Hash = Hash(palette.Colours, sizeof(palette.Colours));
        }

    } // namespace

    ID3D12Resource* D3D12Backend::bindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, DrawTextures& stages)
    {
        TexInfo& info = stages.Info[stage];
        D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.Sv[stage];
        if (&t == m_DrawDs)
            return nullptr;
        bool feedback = &t == m_DrawRt;
        stages.Rt[stage] = true;
        info.flags |= kTexTarget;
        if (!t.depth && latchCPUWrite(t))
        {
            Surface su;
            su.header = s.textures[size_t(stage)];
            uploadTarget(t, su);
        }
        info.kind = kTex2D;
        Target* rt = findTarget(s.rt, false);
        blackout::ResampleKernel kernel;
        const float k = float(t.w) / t.gw;
        if (!t.depth && rt && rt != &t && m_TargetResampling &&
            m_TargetResampling->select({ t.gw, t.gh, rt->gw, rt->gh, m_GuestW, m_GuestH, k }, kernel) &&
            kernel.Footprint > 0 && kernel.Density > 0)
        {
            stages.Wide[stage] = k;
            stages.Kernel[stage] = kernel;
            info.flags |= kTexWide;
        }
        sv.Format = t.depth ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : t.fmt;
        // the console reads the pixels it is about to overwrite: give the draw a copy
        if (feedback)
            return feedbackTexture(t);
        if (t.depth)
            info.shadow = shadowDepthKind(d.format);
        info.kind = kTex2D;
        D3D12_RESOURCE_STATES* st;
        ID3D12Resource* r = flat(t, st);
        if (r)
            transition(r, *st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return r;
    }

    // false when the texture could not be made, its entry dropped
    bool D3D12Backend::createTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, uint64_t key)
    {
        FramePerf.Newtex++;
        if (tx.Res)
            currentFrame().Garbage.push_back(tx.Res);
        dropSubstitute(tx.Substitute);
        tx = Tex{};
        tx.D = d;
        tx.Fmt = hostFormat(fi.host);
        bool bc = fi.compressed;
        uint32_t w = d.width;
        uint32_t h = d.height;
        tx.Levels = d.levels;
        if (bc && ((w & 3) || (h & 3)))
        {
            w = (w + 3) & ~3u;
            h = (h + 3) & ~3u;
            tx.Levels = 1;
        }
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC td{};
        td.Dimension = d.depth > 1 ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = w;
        td.Height = h;
        td.DepthOrArraySize = UINT16(d.cube ? 6 : d.depth);
        td.MipLevels = UINT16(tx.Levels);
        td.Format = tx.Fmt;
        td.SampleDesc.Count = 1;
        if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tx.Res))))
        {
            m_Textures.erase(key);
            return false;
        }
        return true;
    }

    void D3D12Backend::uploadTextureLevel(Tex& tx, uint32_t f, uint32_t l, std::span<const uint8_t> px, uint32_t pitch)
    {
        uploadSubresource(tx.Res.Get(), f * tx.Levels + l, px, pitch);
    }

    void D3D12Backend::uploadSubresource(ID3D12Resource* resource, uint32_t sub, std::span<const uint8_t> px, uint32_t pitch)
    {
        D3D12_RESOURCE_DESC rd = resource->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
        UINT rows;
        UINT64 row_size;
        UINT64 bytes;
        m_Dev->GetCopyableFootprints(&rd, sub, 1, 0, &fp, &rows, &row_size, &bytes);
        Alloc a = upload(bytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        copyLevelRows(a.CPU, fp, rows, row_size, px, pitch);
        fp.Offset = a.Off;
        D3D12_TEXTURE_COPY_LOCATION dl{ resource, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
        dl.SubresourceIndex = sub;
        D3D12_TEXTURE_COPY_LOCATION sl{ a.Res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
        sl.PlacedFootprint = fp;
        m_Cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
    }

    void D3D12Backend::uploadTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint8_t* p, const uint32_t* colours, bool same)
    {
        D3D12_RESOURCE_STATES st = same ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST;
        transition(tx.Res.Get(), st, D3D12_RESOURCE_STATE_COPY_DEST);
        uint32_t faces = d.cube ? 6 : 1;
        std::vector<uint8_t> px;
        for (uint32_t f = 0; f < faces; f++)
        {
            for (uint32_t l = 0; l < tx.Levels; l++)
            {
                uint32_t pitch;
                DecodeLevel(d, l, f, p, colours, px, pitch);
                uploadTextureLevel(tx, f, l, px, pitch);
            }
        }
        transition(tx.Res.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    // a texture in guest memory: made again when its layout changed, uploaded again when its bytes did
    ID3D12Resource* D3D12Backend::bindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi, DrawTextures& stages)
    {
        TexInfo& info = stages.Info[stage];
        StagePalette palette;
        readStagePalette(s, stage, d, palette);
        const uint64_t key = uint64_t(palette.VA) << 32 | d.data;
        const uint32_t* colours = palette.VA ? palette.Colours : nullptr;
        Tex& tx = m_Textures[key];
        uint32_t total = TotalSize(d);
        bool same = sameTexture(tx, d);
        if (!same && !createTexture(tx, d, fi, key))
            return nullptr;
        // cheap change check once per frame: lock epochs plus a sample of the bytes
        if (tx.Frame != m_Presents + 1 || !same || tx.Palette != palette.Hash)
        {
            tx.Frame = m_Presents + 1;
            tx.Palette = palette.Hash;
            const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(d.data));
            auto perf_t = PerfClock::now();
            uint64_t sig = memSig(d.data, total) ^ DirtyEpoch(d.data) ^ palette.Hash;
            FramePerf.Sig += perfMs(perf_t);
            if (sig != tx.Sig || !same)
            {
                PerfScope perf_up{ FramePerf.Texup };
                FramePerf.Texups++;
                FramePerf.TexupBytes += total;
                tx.Sig = sig;
                uploadTexture(tx, d, fi, p, colours, same);
                if (same)
                {
                    dropSubstitute(tx.Substitute);
                    tx.Substitute.Changes++;
                }
            }
        }
        stages.Materials.bind(stage, d.data);
        fillTextureView(tx, d, stages.Sv[stage]);
        if (fi.depth)
            info.shadow = shadowDepthKind(d.format);
        // a texture with a material program holds that program's data, such as glyph outlines: never a picture to replace
        if (stages.Materials.stage(stage))
            return tx.Res.Get();
        if (ID3D12Resource* replaced = substituteFor(tx.Substitute, d, fi, static_cast<const uint8_t*>(kernel::HostPtr(d.data)), colours))
        {
            stages.Sv[stage].Format = tx.Substitute.Format;
            stages.Sv[stage].Texture2D.MipLevels = tx.Substitute.Levels;
            if (stages.Sv[stage].Format == DXGI_FORMAT_BC4_UNORM || stages.Sv[stage].Format == DXGI_FORMAT_BC4_SNORM)
                stages.Sv[stage].Shader4ComponentMapping = s_Grey;
            return replaced;
        }
        return tx.Res.Get();
    }

    ID3D12Resource* D3D12Backend::bindVideoTexture(const TextureDesc& descriptor)
    {
        if (descriptor.format != 0x12 || !descriptor.linear)
            return nullptr;
        const auto data = mem::PhysicalFromVirtual(descriptor.data);
        blackout::VideoTextureFrame frame{};
        std::shared_ptr<void> lease;
        if (m_VideoSurfaces)
        {
            blackout::VideoSurface surface{};
            if (!m_VideoSurfaces->acquire(data, surface))
                return nullptr;
            lease = { surface.Lease, [provider = m_VideoSurfaces](void* value)
            {
                provider->release(value);
            } };
            frame = surface.Frame;
            if (surface.RGBA)
            {
                ++FramePerf.VideoSurfaceBinds;
                if (currentFrame().VideoLeases.try_emplace(frame.Serial, std::move(lease)).second && surface.Ready &&
                    surface.Ready->GetCompletedValue() < surface.FenceValue)
                    m_Queue->Wait(surface.Ready, surface.FenceValue);
                return surface.RGBA;
            }
        }
        else
        {
            if (!m_VideoProvider || !m_VideoProvider->acquire(data, frame))
                return nullptr;
            lease = { nullptr, [provider = m_VideoProvider](void*)
            {
                provider->release();
            } };
        }
        m_LastVideoPresent = m_Presents;
        auto& texture = m_VideoTexture;
        if (texture.Res && frame.Serial == m_VideoSerial)
            return texture.Res.Get();
        if (!frame.Pixels || !frame.Width || !frame.Height || frame.Width > 8192 || frame.Height > 8192 ||
            frame.Pitch < frame.Width * 4 || frame.Pitch > 8192 * 4)
            return nullptr;
        if (texture.Res && (texture.D.width != frame.Width || texture.D.height != frame.Height))
            deferRelease(std::move(texture.Res));
        auto state = D3D12_RESOURCE_STATE_COPY_DEST;
        if (!texture.Res)
        {
            texture.Fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
            texture.D.width = frame.Width;
            texture.D.height = frame.Height;
            D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
            auto desc = texture2DDesc(texture.Fmt, frame.Width, frame.Height);
            if (FAILED(m_Dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&texture.Res))))
                return nullptr;
        }
        else
        {
            state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            transition(texture.Res.Get(), state, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        uploadTextureLevel(texture, 0, 0, { frame.Pixels, std::size_t(frame.Pitch) * frame.Height }, frame.Pitch);
        transition(texture.Res.Get(), state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        ++FramePerf.VideoCPUUploads;
        m_VideoSerial = frame.Serial;
        return texture.Res.Get();
    }

    ID3D12Resource* D3D12Backend::bindTexture(const State& s, int stage, DrawTextures& stages)
    {
        TexInfo& info = stages.Info[stage];
        D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.Sv[stage];
        info = {};
        sv = {};
        stages.Rt[stage] = false;
        stages.Wide[stage] = 0;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sv.Texture2D.MipLevels = 1;
        TextureDesc d;
        if (!s.textures[size_t(stage)] || !Describe(s.textures[size_t(stage)], d))
            return nullptr;
        const FormatInfo& fi = Format(d.format);
        info.kind = textureKind(d);
        info.rect = d.linear;
        if (auto* video = bindVideoTexture(d))
        {
            sv.Format = video->GetDesc().Format;
            return video;
        }

        // rendered by the GPU: sample the target itself; DXT data loaded over a target's memory is not it
        auto tit = m_Targets.find(targetMapKey(d.data, fi.depth));
        if (tit != m_Targets.end() && !d.cube && d.depth == 1 && !fi.compressed)
        {
            return bindTargetTexture(s, stage, d, tit->second, stages);
        }
        return bindGuestTexture(s, stage, d, fi, stages);
    }

    D3D12_SAMPLER_DESC stageSampler(const State& s, int i, const DrawTextures& stages, const blackout::RasterSampling* sampling)
    {
        D3D12_SAMPLER_DESC sd = {};
        const auto& t = s.tss[size_t(i)];
        uint32_t mag = t[kTssMagFilter];
        uint32_t min = t[kTssMinFilter];
        uint32_t mip = t[kTssMipFilter];
        auto lin = [](uint32_t f)
        {
            return f >= TexfLinear;
        };
        D3D12_FILTER_TYPE fmin = lin(min) ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
        D3D12_FILTER_TYPE fmag = lin(mag) ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
        D3D12_FILTER_TYPE fmip = mip == TexfLinear ? D3D12_FILTER_TYPE_LINEAR : D3D12_FILTER_TYPE_POINT;
        sd.Filter = D3D12_FILTER(fmin << 4 | fmag << 2 | fmip);
        bool anisotropic = min == TexfAnisotropic || mag == TexfAnisotropic;
        uint32_t an = anisotropic ? std::max<uint32_t>(t[kTssMaxAnisotropy], 1) : 1;
        if (sampling)
        {
            const auto& view = stages.Sv[i];
            const auto levels = view.ViewDimension == D3D12_SRV_DIMENSION_TEXTURE3D ? view.Texture3D.MipLevels : view.ViewDimension == D3D12_SRV_DIMENSION_TEXTURECUBE ? view.TextureCube.MipLevels
                                                                                                                                                                       : view.Texture2D.MipLevels;
            an = sampling->anisotropy({ lin(min), mip != 0, stages.Info[i].shadow != 0, levels }, an);
        }
        if (an > 1)
        {
            sd.Filter = D3D12_FILTER_ANISOTROPIC;
            sd.MaxAnisotropy = std::min<uint32_t>(an, 16);
        }
        sd.AddressU = address(t[kTssAddressU]);
        sd.AddressV = address(t[kTssAddressV]);
        sd.AddressW = address(t[kTssAddressW]);
        sd.MipLODBias = bits(t[kTssMipLodBias]);
        sd.MinLOD = float(t[kTssMaxMipLevel]);
        sd.MaxLOD = mip ? D3D12_FLOAT32_MAX : sd.MinLOD;
        color(t[kTssBorderColor], sd.BorderColor);
        if (stages.Info[i].shadow)
        {
            // the console tests texel OP r, D3D12 tests r OP texel
            static const uint8_t s_Swap[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };
            sd.Filter = lin(min) || lin(mag) ? D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT
                                             : D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
            sd.ComparisonFunc = D3D12_COMPARISON_FUNC(s_Swap[cmp(s.rs[kRsShadowFunc]) - 1] + 1);
            sd.MaxAnisotropy = 0;
        }
        return sd;
    }

    uint32_t D3D12Backend::ensureStageSamplers(const State& s, const DrawTextures& stages)
    {
        D3D12_SAMPLER_DESC sd[4];
        for (int i = 0; i < 4; i++)
        {
            sd[i] = stageSampler(s, i, stages, m_RasterSampling.get());
            // a world drawn smaller than it is shown keeps the texture detail of the larger picture
            if (m_Jittered && !stages.Info[i].shadow && sd[i].MaxLOD > sd[i].MinLOD)
                sd[i].MipLODBias = std::clamp(sd[i].MipLODBias + m_TemporalView.plan().MipBias, -16.f, 15.99f);
        }
        uint64_t key = Hash(sd, sizeof(sd));
        auto it = m_Samplers.find(key);
        if (it != m_Samplers.end())
            return it->second;
        if (m_SmpUsed + 4 > SamplerCount)
        {
            m_Samplers.clear();
            m_SmpUsed = 0;
        }
        uint32_t base = m_SmpUsed;
        m_SmpUsed += 4;
        for (int i = 0; i < 4; i++) m_Dev->CreateSampler(&sd[i], cpu(m_SmpHeap.Get(), base + i, m_SmpInc));
        m_Samplers[key] = base;
        return base;
    }

} // namespace gpu::d3d12
