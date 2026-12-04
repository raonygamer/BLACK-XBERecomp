#include "apu/ADPCM.hpp"

#include <algorithm>

namespace blackout::apu
{
    namespace
    {
        // The IMA ADPCM tables.
        constexpr int s_IndexStep[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
        constexpr int s_StepSize[89] = {
            7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21,
            23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
            73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209,
            230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
            724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
            2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
            7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
            22385, 24623, 27086, 29794, 32767
        };
        constexpr std::uint32_t s_HeaderBytes = 4;
        constexpr std::uint32_t s_Groups = 8;
        constexpr std::uint32_t s_GroupBytes = 4;
    }

    void decodeADPCMBlock(const std::uint8_t* block, std::uint32_t channels, std::int16_t* frames) noexcept
    {
        const std::uint8_t* const data = block + channels * s_HeaderBytes;
        for (std::uint32_t channel = 0; channel < channels; channel++)
        {
            const std::uint8_t* const header = block + channel * s_HeaderBytes;
            int predictor = static_cast<std::int16_t>(header[0] | header[1] << 8);
            int index = std::min<int>(header[2], 88);
            frames[channel] = static_cast<std::int16_t>(predictor);
            for (std::uint32_t group = 0; group < s_Groups; group++)
            {
                const std::uint8_t* const bytes = data + (group * channels + channel) * s_GroupBytes;
                for (std::uint32_t nibble = 0; nibble < s_GroupBytes * 2; nibble++)
                {
                    const int code = bytes[nibble / 2] >> (nibble & 1) * 4 & 15;
                    const int step = s_StepSize[index];
                    int difference = step >> 3;
                    if (code & 1)
                    {
                        difference += step >> 2;
                    }
                    if (code & 2)
                    {
                        difference += step >> 1;
                    }
                    if (code & 4)
                    {
                        difference += step;
                    }
                    predictor = std::clamp(code & 8 ? predictor - difference : predictor + difference, -32768, 32767);
                    index = std::clamp(index + s_IndexStep[code], 0, 88);
                    frames[(1 + group * 8 + nibble) * channels + channel] = static_cast<std::int16_t>(predictor);
                }
            }
        }
    }
}
