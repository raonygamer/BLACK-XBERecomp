#include <algorithm>
#include <atomic>
#include <blackout/ModAPI.hpp>
#include <blackout/ModSettings.hpp>
#include <blackout/Textures.hpp>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace
{
    constexpr blackout::ModSetting s_Settings[]{
        blackout::ModSetting::toggle("dump", "DUMP TEXTURES"),
        blackout::ModSetting::toggle("grey", "GREY TEXTURES"),
    };
    using Settings = blackout::ModSettingsPage<s_Settings>;

    enum Row : std::size_t
    {
        Dump,
        Grey
    };

    std::atomic<std::uint64_t> s_Revision{ 1 };

    bool dumping()
    {
        return Settings::enabled(Dump);
    }

    // on the render thread: which textures this source has an answer for
    bool wants(const blackout::TextureInfo& texture)
    {
        return Settings::enabled(Grey) && texture.Width >= 64 && texture.Height >= 64;
    }

    // on Runtime's texture thread, with the original as BGRA8
    bool load(const blackout::TextureInfo&, const blackout::TextureImage& original, const blackout::TextureOutput& output)
    {
        const auto& level = original.Levels[0];
        std::vector<std::uint8_t> pixels(std::size_t(original.Width) * original.Height * 4);
        for (std::uint32_t y = 0; y < original.Height; ++y)
            for (std::uint32_t x = 0; x < original.Width; ++x)
            {
                const auto* in = level.Data + std::size_t(y) * level.Pitch + x * 4;
                auto* out = pixels.data() + (std::size_t(y) * original.Width + x) * 4;
                std::fill_n(out, 3, std::uint8_t((in[0] * 29 + in[1] * 150 + in[2] * 77) >> 8));
                out[3] = in[3];
            }
        return output.submitBGRA(original.Width, original.Height, pixels.data(), original.Width * 4);
    }

    std::uint64_t revision()
    {
        return s_Revision.load(std::memory_order_relaxed);
    }

    // files in assets/textures win over the source, which has the lower priority
    constexpr blackout::TextureSource s_Grey{ -1, wants, load, revision };

    void changed(std::size_t row)
    {
        if (row == Grey)
            s_Revision.fetch_add(1, std::memory_order_relaxed);
    }
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char* directory)
{
    return blackout::compatible(api) && Settings::publish(*api, "TEXTURE SWAP", changed) &&
           blackout::TextureFolder::publish(*api, directory) && s_Grey.publish(*api, "grey") &&
           blackout::TextureDump::publish(*api, dumping);
}
