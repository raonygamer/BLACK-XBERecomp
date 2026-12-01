#pragma once
#include <cstdint>

namespace blackout
{
    struct TextureSampling
    {
        bool LinearMinification, UsesMipmaps, Comparison;
        std::uint32_t MipLevels;
    };

    struct RasterSampling
    {
        std::uint32_t (*SceneSamples)();
        std::uint32_t (*Anisotropy)(const TextureSampling&, std::uint32_t original);

        std::uint32_t sceneSamples() const
        {
            return SceneSamples();
        }
        std::uint32_t anisotropy(const TextureSampling& stage, std::uint32_t original) const
        {
            return Anisotropy(stage, original);
        }
    };
    inline constexpr char RasterSamplingService[] = "render.sampling.1";
}
