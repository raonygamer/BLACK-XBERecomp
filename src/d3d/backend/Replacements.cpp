// guest textures drawn from a replacement provider's images
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

        // replacement texels copied in one frame; one larger image still goes, alone
        constexpr uint64_t s_FrameBudget = 32ull << 20;
        // a texture the title keeps rewriting is a canvas of its own, left alone
        constexpr uint32_t s_SettledChanges = 8;

        bool replaceable(const TextureDesc& d, const FormatInfo& fi)
        {
            const bool host = fi.host == Host::BGRA8 || fi.host == Host::BC1 || fi.host == Host::BC2 || fi.host == Host::BC3;
            return host && !fi.depth && !d.linear && !d.cube && d.depth == 1 && d.width && d.height;
        }

        struct OriginalTexture
        {
            const TextureDesc& D;
            const FormatInfo& Info;
            const uint8_t* Guest;
            const uint32_t* Palette;
            DXGI_FORMAT Format;
        };

        // every level as the renderer uploads it
        bool readOriginal(void* context, void* receiver, blackout::TextureOriginal::Receiver receive)
        {
            const auto& original = *static_cast<const OriginalTexture*>(context);
            const auto& d = original.D;
            if (original.Info.compressed && ((d.width & 3) || (d.height & 3)))
                return false;
            std::vector<std::vector<uint8_t>> pixels(d.levels);
            std::vector<blackout::TextureLevel> levels(d.levels);
            for (uint32_t l = 0; l < d.levels; l++)
            {
                uint32_t pitch;
                DecodeLevel(d, l, 0, original.Guest, original.Palette, pixels[l], pitch);
                if (!pitch)
                    return false;
                levels[l] = { pixels[l].data(), pitch, uint32_t(pixels[l].size() / pitch) };
            }
            receive(receiver, { uint32_t(original.Format), d.width, d.height, d.levels, levels.data() });
            return true;
        }

    } // namespace

    void D3D12Backend::dropSubstitute(TextureSubstitute& substitute)
    {
        if (substitute.Res)
            deferRelease(std::move(substitute.Res));
        substitute.Res.Reset();
        substitute.Key = 0;
        substitute.Answer = blackout::TextureResolution::Pending;
    }

    bool D3D12Backend::uploadSubstitute(TextureSubstitute& substitute, const blackout::TextureImage& image)
    {
        const auto format = DXGI_FORMAT(image.Format);
        D3D12_HEAP_PROPERTIES hp{ D3D12_HEAP_TYPE_DEFAULT };
        auto td = texture2DDesc(format, image.Width, image.Height);
        td.MipLevels = UINT16(image.LevelCount);
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        if (FAILED(m_Dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&resource))))
        {
            LOG_FIRST(8, "d3d12: no memory for a %ux%u replacement texture", image.Width, image.Height);
            return false;
        }
        for (uint32_t l = 0; l < image.LevelCount; l++)
        {
            const auto& level = image.Levels[l];
            const size_t bytes = size_t(level.Pitch) * level.Rows;
            uploadSubresource(resource.Get(), l, { level.Data, bytes }, level.Pitch);
            m_SubstituteBytes += bytes;
        }
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COPY_DEST;
        transition(resource.Get(), state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        substitute.Res = std::move(resource);
        substitute.Format = format;
        substitute.Levels = image.LevelCount;
        return true;
    }

    // the replacement to sample in place of the texture, null to draw the original
    ID3D12Resource* D3D12Backend::substituteFor(TextureSubstitute& substitute, const TextureDesc& d, const FormatInfo& fi, const uint8_t* guest, const uint32_t* colours)
    {
        using enum blackout::TextureResolution;
        if (substitute.Revision != m_ReplacementRevision)
        {
            dropSubstitute(substitute);
            substitute.Revision = m_ReplacementRevision;
        }
        if (substitute.Arrivals != m_ReplacementArrivals)
        {
            substitute.Arrivals = m_ReplacementArrivals;
            if (substitute.Answer == Original)
                substitute.Answer = Pending;
        }
        if (!m_ReplacementRevision || substitute.Answer != Pending || substitute.Asked == m_Presents + 1)
            return substitute.Res.Get();
        if (substitute.Changes > s_SettledChanges || !replaceable(d, fi))
        {
            substitute.Answer = Original;
            return nullptr;
        }
        if (m_SubstituteBytes >= s_FrameBudget)
            return nullptr;
        substitute.Asked = m_Presents + 1;
        OriginalTexture original{ d, fi, guest, colours, hostFormat(fi.host) };
        const blackout::GuestTexture texture{ d.format, d.width, d.height, d.levels, guest, LevelSize(d, 0), colours };
        blackout::ResolvedTexture result{};
        substitute.Answer = m_Replacements->resolve(texture, { &original, readOriginal }, substitute.Key, result);
        if (substitute.Answer != Replaced)
            return nullptr;
        if (!uploadSubstitute(substitute, result.Image))
            substitute.Answer = Original;
        m_Replacements->release(result.Lease);
        return substitute.Res.Get();
    }

} // namespace gpu::d3d12
