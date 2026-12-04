#include "Check.hpp"
#include "SPIRVValidation.hpp"

#include "shader/nv2a/FragmentShaderTranslator.hpp"
#include "shader/nv2a/VertexShaderTranslator.hpp"

#include <format>

namespace blackout::tests
{
    namespace
    {
        using namespace shader::nv2a;

        // The program BLACK's Direct3D library loads for its screen-space draws, as its
        // logo and video draws push it.
        const std::vector<VertexInstruction> s_ScreenSpaceProgram = {
            { 0x00000000, 0x0077E01A, 0x08361068, 0x3070E800 },
            { 0x00000000, 0x0037E0FF, 0x0C36106C, 0x20701800 },
            { 0x00000000, 0x0020021B, 0x0836106C, 0x2070F848 },
            { 0x00000000, 0x0020041B, 0x0836106C, 0x2070F819 },
        };

        const TestCase s_Program("A vertex program translates to a valid vertex shader", []
        {
            VertexShaderKey key;
            key.Program = true;
            key.Instructions = vertexProgram(s_ScreenSpaceProgram, 0);
            BLACKOUT_CHECK(key.Instructions.size() == 4);
            const std::uint16_t inputs = vertexShaderInputs(key);
            BLACKOUT_CHECK(inputs != 0);
            key.ArrayInputs = inputs;
            BLACKOUT_CHECK(valid(translateVertexShader(key), "vertex-program"));
            key.ArrayInputs = 0;
            BLACKOUT_CHECK(valid(translateVertexShader(key), "vertex-program-inline"));
        });

        const TestCase s_EveryOperation("Every MAC and ILU operation translates", []
        {
            VertexShaderKey key;
            key.Program = true;
            // MAC n writing R1, ILU n writing oD0, reading v0, c[96] relatively and R2.
            for (std::uint32_t op = 1; op <= 13; op++)
            {
                const std::uint32_t ilu = op <= 7 ? op : 0;
                const VertexInstruction instruction = {
                    0,
                    ilu << 25 | op << 21 | 96u << 13 | 0x1Bu,
                    0x1u << 26 | 0x2u << 28 | 0x2u << 11 | 0x1Bu << 17,
                    0x3u << 28 | 0xFu << 24 | 1u << 20 | 0xFu << 16 | 0xFu << 12 | 1u << 11 | 3u << 3 | (ilu ? 1u : 0u) << 2 | 1u << 1,
                };
                key.Instructions.push_back(instruction);
            }
            key.Instructions.back()[3] |= 1;
            key.ArrayInputs = vertexShaderInputs(key);
            key.Decode[0] = AttributeDecode::Packed;
            key.Fog = FogFunction::ExponentialSquaredAbsolute;
            BLACKOUT_CHECK(valid(translateVertexShader(key), "vertex-operations"));
        });

        const TestCase s_FixedFunction("The fixed-function vertex state translates", []
        {
            VertexShaderKey key;
            key.ArrayInputs = 0x1219;
            key.Decode[9] = AttributeDecode::ForceW1;
            key.TextureMatrices = 0x3;
            for (const FogSource source : { FogSource::SpecularAlpha, FogSource::Radial, FogSource::AbsolutePlanar, FogSource::FogCoordinate })
            {
                key.Fog = FogFunction::Linear;
                key.FogFrom = source;
                key.FlatShading = source == FogSource::Radial;
                BLACKOUT_CHECK(valid(translateVertexShader(key), std::format("vertex-fixed-{}", static_cast<int>(source))));
            }
        });

        const TestCase s_Combiners("Combiners and texture stages translate to valid fragment shaders", []
        {
            // The logo's: t0 times the diffuse color, then the final combiner's default.
            FragmentShaderKey key;
            key.CombinerControl = 0x1;
            key.ColorInputs[0] = 0x08040000 | 0x20 << 8 | 0x20;
            key.ColorOutputs[0] = 0x0C00;
            key.AlphaInputs[0] = 0x18140000;
            key.AlphaOutputs[0] = 0x0C00;
            key.StageProgram = 0x1;
            key.Textures[0] = TextureKind::Texel2D;
            key.AlphaTest = true;
            key.AlphaFunction = 4;
            BLACKOUT_CHECK(valid(translateFragmentShader(key), "fragment-logo"));

            // Every stage mode, each with the texture kind it samples, and a full combiner.
            for (std::uint32_t mode = 0; mode <= 0x11; mode++)
            {
                FragmentShaderKey modes;
                modes.CombinerControl = 0x8 | 0x100 | 0x1000 | 0x10000;
                for (std::uint32_t stage = 0; stage < CombinerStages; stage++)
                {
                    modes.ColorInputs[stage] = 0x0C0D0809 + stage;
                    modes.ColorOutputs[stage] = 0xC0 | 0xD << 8 | 0x7 << 12 | 0x80 << 12;
                    modes.AlphaInputs[stage] = 0x1C1D1819;
                    modes.AlphaOutputs[stage] = 0xC | 0x4 << 12;
                }
                modes.FinalInputs0 = 0x0E0F0C04;
                modes.FinalInputs1 = 0x0D051C00 | 0xE0;
                const std::uint32_t stage = mode >= 0xC ? 3 : mode >= 9 ? 2
                                                                        : 1;
                modes.StageProgram = 0x1 | 0x1 << 5 | mode << (stage * 5);
                modes.DotMapping = 0x321;
                modes.OtherStageInput = 0x100000;
                modes.ClipPlaneMode = 0xA5A5;
                modes.AlphaKill = 0xF;
                modes.TwoSidedLighting = true;
                for (std::uint32_t i = 0; i < TextureStages; i++)
                {
                    modes.Textures[i] = TextureKind::Normalized2D;
                }
                modes.Textures[stage] = mode == 0x2 || mode == 0xD ? TextureKind::Volume : mode == 0x3 || mode == 0xB || mode == 0xC || mode == 0xE ? TextureKind::Cube
                                                                                                                                                    : TextureKind::Normalized2D;
                BLACKOUT_CHECK(valid(translateFragmentShader(modes), std::format("fragment-mode-{:x}", mode)));
            }
        });
    }
}
