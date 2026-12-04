#include "Check.hpp"

#include "nv2a/Kelvin.hpp"
#include "nv2a/MethodDecoder.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <tuple>
#include <vector>

namespace blackout::tests
{
    namespace
    {
        constexpr std::uint32_t increasing(std::uint32_t subchannel, std::uint32_t method, std::uint32_t count)
        {
            return count << 18 | subchannel << 13 | method;
        }

        constexpr std::uint32_t nonIncreasing(std::uint32_t subchannel, std::uint32_t method, std::uint32_t count)
        {
            return 0x40000000 | increasing(subchannel, method, count);
        }

        struct Recorder final : nv2a::MethodSink
        {
            std::vector<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> Methods;

            void method(std::uint32_t subchannel, std::uint32_t method, std::uint32_t value) override
            {
                Methods.emplace_back(subchannel, method, value);
            }
        };

        const TestCase s_Kinds("Increasing methods step through the method space, non-increasing ones repeat", []
        {
            const std::array<std::uint32_t, 7> words = {
                increasing(0, 0x0300, 2),
                1,
                2,
                nonIncreasing(3, 0x1818, 2),
                7,
                8,
                increasing(0, 0x0100, 0),
            };
            Recorder recorder;
            const nv2a::DecodeResult result = nv2a::decodeMethods(words, recorder);
            BLACKOUT_CHECK(result.Consumed == words.size());
            BLACKOUT_CHECK(!result.Unsupported);
            BLACKOUT_CHECK(recorder.Methods.size() == 4);
            BLACKOUT_CHECK(recorder.Methods[0] == std::make_tuple(0u, 0x0300u, 1u));
            BLACKOUT_CHECK(recorder.Methods[1] == std::make_tuple(0u, 0x0304u, 2u));
            BLACKOUT_CHECK(recorder.Methods[2] == std::make_tuple(3u, 0x1818u, 7u));
            BLACKOUT_CHECK(recorder.Methods[3] == std::make_tuple(3u, 0x1818u, 8u));
        });

        const TestCase s_Incomplete("A command whose data is not all there is left for later", []
        {
            const std::array<std::uint32_t, 4> words = { increasing(0, 0x0300, 1), 5, increasing(0, 0x0300, 3), 1 };
            Recorder recorder;
            const nv2a::DecodeResult result = nv2a::decodeMethods(words, recorder);
            BLACKOUT_CHECK(result.Consumed == 2);
            BLACKOUT_CHECK(recorder.Methods.size() == 1);
        });

        const TestCase s_Jump("Decoding stops at a jump", []
        {
            const std::array<std::uint32_t, 3> words = { increasing(0, 0x0300, 1), 5, 0x00012341 };
            Recorder recorder;
            const nv2a::DecodeResult result = nv2a::decodeMethods(words, recorder);
            BLACKOUT_CHECK(result.Unsupported);
            BLACKOUT_CHECK(result.Consumed == 2);
        });

        const TestCase s_Loads("Kelvin loads vertex programs and constants at their load slots", []
        {
            nv2a::Kelvin kelvin;
            std::vector<std::uint32_t> words = {
                increasing(0, nv2a::kelvin::SetTransformProgramLoad, 1),
                10,
                increasing(0, nv2a::kelvin::SetTransformProgram, 8),
                1,
                2,
                3,
                4,
                5,
                6,
                7,
                8,
                increasing(0, nv2a::kelvin::SetTransformConstantLoad, 1),
                96,
                increasing(0, nv2a::kelvin::SetTransformConstant, 4),
            };
            for (const float value : { 1.0f, -2.0f, 0.5f, 4.0f })
            {
                words.push_back(std::bit_cast<std::uint32_t>(value));
            }
            const nv2a::DecodeResult result = nv2a::decodeMethods(words, kelvin);
            BLACKOUT_CHECK(result.Consumed == words.size());
            BLACKOUT_CHECK((kelvin.program()[10] == nv2a::Kelvin::Instruction{ 1, 2, 3, 4 }));
            BLACKOUT_CHECK((kelvin.program()[11] == nv2a::Kelvin::Instruction{ 5, 6, 7, 8 }));
            BLACKOUT_CHECK((kelvin.constants()[96] == nv2a::Kelvin::Constant{ 1.0f, -2.0f, 0.5f, 4.0f }));
            BLACKOUT_CHECK(kelvin.value(nv2a::kelvin::SetTransformConstantLoad) == 96);
            BLACKOUT_CHECK(kelvin.programGeneration() == 2);
        });
    }
}
