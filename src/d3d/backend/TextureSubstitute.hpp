// What stands in for one guest texture while a replacement provider offers something else
#pragma once
#include <blackout/TextureReplacement.hpp>
#include <cstdint>
#include <d3d12.h>
#include <wrl/client.h>

namespace gpu::d3d12
{

    struct TextureSubstitute
    {
        Microsoft::WRL::ComPtr<ID3D12Resource> Res; // null while the original is drawn
        DXGI_FORMAT Format = DXGI_FORMAT_UNKNOWN;
        uint32_t Levels = 0;
        uint64_t Revision = 0; // the provider's, when it was asked
        uint64_t Arrivals = 0; // as of the last question
        uint64_t Key = 0;      // the provider's name for the contents
        uint64_t Asked = 0;    // present of the last question
        blackout::TextureResolution Answer = blackout::TextureResolution::Pending;
        uint32_t Changes = 0; // times the title rewrote the texture
    };

} // namespace gpu::d3d12
