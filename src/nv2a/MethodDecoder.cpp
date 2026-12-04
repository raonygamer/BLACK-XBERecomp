#include "nv2a/MethodDecoder.hpp"

namespace blackout::nv2a
{
    namespace
    {
        // A method header: the count in bits 18 to 28, the subchannel in 13 to 15, the
        // method in 2 to 12. Bit 30 makes it non-increasing; bits 29, 31, 16, 17, 0 and 1
        // are clear, or the word is a jump, call or return instead.
        constexpr std::uint32_t s_KindMask = 0xE0030003;
        constexpr std::uint32_t s_Increasing = 0x00000000;
        constexpr std::uint32_t s_NonIncreasing = 0x40000000;
    }

    DecodeResult decodeMethods(std::span<const std::uint32_t> words, MethodSink& sink)
    {
        DecodeResult result;
        std::size_t position = 0;
        while (position < words.size())
        {
            const std::uint32_t header = words[position];
            const std::uint32_t kind = header & s_KindMask;
            if (kind != s_Increasing && kind != s_NonIncreasing)
            {
                result.Unsupported = true;
                break;
            }
            const std::uint32_t count = header >> 18 & 0x7FF;
            if (words.size() - position - 1 < count)
            {
                break;
            }
            const std::uint32_t subchannel = header >> 13 & 7;
            const std::uint32_t method = header & 0x1FFC;
            const std::uint32_t step = kind == s_Increasing ? 4 : 0;
            for (std::uint32_t i = 0; i < count; i++)
            {
                sink.method(subchannel, (method + i * step) & 0x1FFC, words[position + 1 + i]);
            }
            position += 1 + count;
        }
        result.Consumed = position;
        return result;
    }
}
