// Translates the NV2A's register combiners and texture shader stages to SPIR-V.
//
// The registers' encoding and the stages' semantics follow xemu's GLSL generator,
// hw/xbox/nv2a/pgraph/glsl/psh.c:
//   Copyright (c) 2013 espes
//   Copyright (c) 2015 Jannik Vogel
//   Copyright (c) 2025 Matt Borgerson
//   Based on Cxbx, PixelShader.cpp, Copyright (c) 2004 Aaron Robinson and Kingofc,
//   and Dxbx, uPushBuffer.pas, Copyright (c) 2007 Shadow_tj and PatrickvL.
//   Licensed under the GNU General Public License, version 2 or (at your option) 3.
// and XboxXBE-Recomp's runtime/gpu/shaders.cpp:
//   Copyright (c) 2026 TGP482, under the MIT License, whose notice is:
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this
//   software and associated documentation files (the "Software"), to deal in the Software
//   without restriction, including without limitation the rights to use, copy, modify,
//   merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
//   permit persons to whom the Software is furnished to do so, subject to the following
//   conditions: The above copyright notice and this permission notice shall be included in
//   all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS",
//   WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED.
// Blackout is distributed under the GNU General Public License, version 3.

#include "shader/nv2a/FragmentShaderTranslator.hpp"

#include "shader/spirv/ShaderWriter.hpp"

#include <algorithm>

namespace blackout::shader::nv2a
{
    namespace
    {
        using ID = ShaderWriter::ID;

        // PS_TEXTUREMODES.
        enum StageMode : std::uint32_t
        {
            ModeNone = 0x00,
            ModeProject2D = 0x01,
            ModeProject3D = 0x02,
            ModeCubeMap = 0x03,
            ModePassThrough = 0x04,
            ModeClipPlane = 0x05,
            ModeBumpEnvironment = 0x06,
            ModeBumpEnvironmentLuminance = 0x07,
            ModeDotST = 0x09,
            ModeDotZW = 0x0A,
            ModeDotReflectDiffuse = 0x0B,
            ModeDotReflectSpecular = 0x0C,
            ModeDotSTR3D = 0x0D,
            ModeDotSTRCube = 0x0E,
            ModeDependentAR = 0x0F,
            ModeDependentGB = 0x10,
            ModeDotProduct = 0x11
        };

        // Combiner registers.
        enum Register : std::uint32_t
        {
            RegisterZero = 0x0,
            RegisterFactor0 = 0x1,
            RegisterFactor1 = 0x2,
            RegisterFog = 0x3,
            RegisterDiffuse = 0x4,
            RegisterSpecular = 0x5,
            RegisterTexture0 = 0x8,
            RegisterTexture3 = 0xB,
            RegisterSpare0 = 0xC,
            RegisterSpare1 = 0xD,
            RegisterSumSpecularSpare0 = 0xE,
            RegisterProductEF = 0xF
        };

        // The final combiner reads the stage-8 constants.
        constexpr std::uint32_t s_FinalStage = 8;

        struct Input
        {
            std::uint32_t Register;
            // Alpha rather than color (blue in the alpha portion).
            bool Alpha;
            // PS_INPUTMAPPING, in bits 5 to 7.
            std::uint32_t Mapping;
        };

        Input parseInput(std::uint32_t byte)
        {
            return { byte & 0xF, (byte & 0x10) != 0, byte & 0xE0 };
        }

        class FragmentTranslator
        {
        public:
            explicit FragmentTranslator(const FragmentShaderKey& key) :
                m_Key(key),
                m_Writer(spv::ExecutionModel::Fragment)
            {
            }

            std::vector<std::uint32_t> translate()
            {
                ShaderWriter& w = m_Writer;
                m_Constants = w.uniformBlock(FragmentConstantsBinding, FragmentConstants::Members, "FragmentConstants");
                declareInputs();
                for (std::uint32_t stage = 0; stage < TextureStages; stage++)
                {
                    if (m_Key.Textures[stage] != TextureKind::None)
                    {
                        m_Samplers[stage] = w.sampler(FirstTextureBinding + stage, dimension(m_Key.Textures[stage]));
                    }
                }
                const ShaderValue zero = w.constant({ 0.0f, 0.0f, 0.0f, 0.0f });
                for (std::uint32_t stage = 0; stage < TextureStages; stage++)
                {
                    m_Texture[stage] = w.variable(ScalarKind::Float, 4, zero);
                }
                for (std::uint32_t stage = 0; stage < TextureStages; stage++)
                {
                    fetch(stage);
                }
                for (std::uint32_t stage = 0; stage < TextureStages; stage++)
                {
                    if ((m_Key.AlphaKill >> stage & 1) && stageSamples(stageMode(m_Key.StageProgram, stage)))
                    {
                        w.discardIf(w.compare(spv::Op::OpFOrdEqual, w.component(texture(stage), 3), w.constant(0.0f)));
                    }
                }
                const ShaderValue spareAlpha = stageMode(m_Key.StageProgram, 0) != ModeNone ? w.component(texture(0), 3) : w.constant(1.0f);
                m_Spare0 = w.variable(ScalarKind::Float, 4, w.compose({ w.constant({ 0.0f, 0.0f, 0.0f }), spareAlpha }));
                m_Spare1 = w.variable(ScalarKind::Float, 4, zero);
                const std::uint32_t stages = std::min<std::uint32_t>(m_Key.CombinerControl & 0xFF, CombinerStages);
                for (std::uint32_t stage = 0; stage < stages; stage++)
                {
                    combinerStage(stage);
                }
                ShaderValue color = finalCombiner();
                if (m_Key.AlphaTest)
                {
                    alphaTest(w.component(color, 3));
                }
                w.store(w.output(ScalarKind::Float, 4, 0), color);
                return w.finish();
            }

        private:
            static spv::Dim dimension(TextureKind kind)
            {
                switch (kind)
                {
                case TextureKind::Cube:
                    return spv::Dim::Cube;
                case TextureKind::Volume:
                    return spv::Dim::Dim3D;
                default:
                    return spv::Dim::Dim2D;
                }
            }

            void declareInputs()
            {
                ShaderWriter& w = m_Writer;
                const bool flat = m_Key.FlatShading;
                auto load = [&](std::uint32_t location, bool flatColor)
                {
                    return w.load(w.input(ScalarKind::Float, 4, location, flatColor), ScalarKind::Float, 4);
                };
                ShaderValue diffuse = load(DiffuseVarying, flat);
                ShaderValue specular = load(SpecularVarying, flat);
                const ShaderValue backDiffuse = load(BackDiffuseVarying, flat);
                const ShaderValue backSpecular = load(BackSpecularVarying, flat);
                for (std::uint32_t stage = 0; stage < TextureStages; stage++)
                {
                    m_Coordinates[stage] = load(FirstTextureVarying + stage, false);
                }
                const ShaderValue fog = w.component(load(FogVarying, false), 0);
                if (m_Key.TwoSidedLighting)
                {
                    const ShaderValue front = w.load(w.builtInInput(spv::BuiltIn::FrontFacing, ScalarKind::Bool, 1), ScalarKind::Bool, 1);
                    diffuse = w.select(front, diffuse, backDiffuse);
                    specular = w.select(front, specular, backSpecular);
                }
                m_Diffuse = w.variable(ScalarKind::Float, 4, diffuse);
                m_Specular = w.variable(ScalarKind::Float, 4, specular);
                const ShaderValue fogColor = w.member(m_Constants, 3, 0u);
                m_Fog = w.compose({ w.swizzle(fogColor, { 0, 1, 2 }), w.clamp(fog, 0.0f, 1.0f) });
            }

            ShaderValue texture(std::uint32_t stage)
            {
                return m_Writer.load(m_Texture[stage], ScalarKind::Float, 4);
            }

            ShaderValue scale(std::uint32_t stage)
            {
                return m_Writer.swizzle(m_Writer.member(m_Constants, 5, stage), { 0, 1 });
            }

            // Samples stage's texture at 2D coordinates, in the way its kind needs.
            ShaderValue sample2D(std::uint32_t stage, ShaderValue coordinates)
            {
                ShaderWriter& w = m_Writer;
                switch (m_Key.Textures[stage])
                {
                case TextureKind::Normalized2D:
                    return w.sample(m_Samplers[stage], spv::Dim::Dim2D, coordinates);
                case TextureKind::Texel2D:
                    return w.sample(m_Samplers[stage], spv::Dim::Dim2D, w.multiply(coordinates, scale(stage)));
                case TextureKind::Cube:
                    return w.sample(m_Samplers[stage], spv::Dim::Cube, w.compose({ coordinates, w.constant(1.0f) }));
                case TextureKind::Volume:
                    return w.sample(m_Samplers[stage], spv::Dim::Dim3D, w.compose({ coordinates, w.constant(0.0f) }));
                case TextureKind::None:
                    break;
                }
                return w.constant({ 0.0f, 0.0f, 0.0f, 1.0f });
            }

            ShaderValue sample3D(std::uint32_t stage, ShaderValue coordinates)
            {
                ShaderWriter& w = m_Writer;
                switch (m_Key.Textures[stage])
                {
                case TextureKind::Cube:
                    return w.sample(m_Samplers[stage], spv::Dim::Cube, coordinates);
                case TextureKind::Volume:
                    return w.sample(m_Samplers[stage], spv::Dim::Dim3D, coordinates);
                default:
                    return sample2D(stage, w.swizzle(coordinates, { 0, 1 }));
                }
            }

            // Bytes read back as signed: b less low under 128 or high from 128, over
            // divisor.
            ShaderValue signedBytes(ShaderValue unsignedValue, float low, float high, float divisor)
            {
                ShaderWriter& w = m_Writer;
                const ShaderValue bytes = w.multiply(unsignedValue, w.constant(255.0f));
                const ShaderValue upper = w.compare(spv::Op::OpFOrdGreaterThanEqual, bytes, w.constant(128.0f));
                const ShaderValue offset = w.select(upper, w.splat(w.constant(high), bytes.Components), w.splat(w.constant(low), bytes.Components));
                return w.divide(w.subtract(bytes, offset), w.constant(divisor));
            }

            // A dot stage's operand: the source stage's color, raw or read back signed.
            ShaderValue dotInput(std::uint32_t mapping, std::uint32_t source)
            {
                const ShaderValue color = m_Writer.swizzle(texture(source), { 0, 1, 2 });
                switch (mapping)
                {
                case 1:
                    return signedBytes(color, 128.0f, 128.0f, 127.0f);
                case 2:
                    return signedBytes(color, -0.5f, 255.5f, 127.5f);
                case 3:
                    return signedBytes(color, 0.0f, 256.0f, 127.0f);
                default:
                    return color;
                }
            }

            std::uint32_t inputStage(std::uint32_t stage) const
            {
                switch (stage)
                {
                case 2:
                    return m_Key.OtherStageInput >> 16 & 0x3;
                case 3:
                    return m_Key.OtherStageInput >> 20 & 0x3;
                default:
                    return 0;
                }
            }

            std::uint32_t dotMapping(std::uint32_t stage) const
            {
                return stage == 0 ? 0 : m_Key.DotMapping >> ((stage - 1) * 4) & 0x7;
            }

            ShaderValue dotProduct(std::uint32_t coordinates, std::uint32_t mappingStage)
            {
                return m_Writer.dot(m_Writer.swizzle(m_Coordinates[coordinates], { 0, 1, 2 }), dotInput(dotMapping(mappingStage), inputStage(mappingStage)));
            }

            // An earlier stage's dot product; 0 where that stage made none.
            ShaderValue earlierDot(std::uint32_t stage, std::uint32_t back)
            {
                if (stage < back || m_Dot[stage - back].ID == 0)
                {
                    return m_Writer.constant(0.0f);
                }
                return m_Dot[stage - back];
            }

            void fetch(std::uint32_t stage)
            {
                ShaderWriter& w = m_Writer;
                const ShaderValue coordinates = m_Coordinates[stage];
                const ShaderValue q = w.component(coordinates, 3);
                ShaderValue result = w.constant({ 0.0f, 0.0f, 0.0f, 0.0f });
                switch (stageMode(m_Key.StageProgram, stage))
                {
                case ModeNone:
                    result = w.constant({ 0.0f, 0.0f, 0.0f, 1.0f });
                    break;
                case ModeProject2D:
                    result = sample2D(stage, w.divide(w.swizzle(coordinates, { 0, 1 }), q));
                    break;
                case ModeProject3D:
                    result = sample3D(stage, w.divide(w.swizzle(coordinates, { 0, 1, 2 }), q));
                    break;
                case ModeCubeMap:
                    result = sample3D(stage, w.swizzle(coordinates, { 0, 1, 2 }));
                    break;
                case ModePassThrough:
                    result = w.clamp(coordinates, 0.0f, 1.0f);
                    break;
                case ModeClipPlane:
                    for (std::uint32_t lane = 0; lane < 4; lane++)
                    {
                        const bool killAtOrAbove = m_Key.ClipPlaneMode >> (stage * 4 + lane) & 1;
                        w.discardIf(w.compare(killAtOrAbove ? spv::Op::OpFOrdGreaterThanEqual : spv::Op::OpFOrdLessThan, w.component(coordinates, lane), w.constant(0.0f)));
                    }
                    break;
                case ModeBumpEnvironment:
                case ModeBumpEnvironmentLuminance: {
                    const std::uint32_t source = inputStage(stage);
                    const ShaderValue delta = w.swizzle(signedBytes(w.swizzle(texture(source), { 2, 1, 0 }), 0.0f, 256.0f, 127.0f), { 0, 1 });
                    const ShaderValue matrix = w.member(m_Constants, 6, stage);
                    const ShaderValue offset = w.compose({ w.dot(w.swizzle(matrix, { 0, 2 }), delta), w.dot(w.swizzle(matrix, { 1, 3 }), delta) });
                    result = sample2D(stage, w.add(w.swizzle(coordinates, { 0, 1 }), offset));
                    if (stageMode(m_Key.StageProgram, stage) == ModeBumpEnvironmentLuminance)
                    {
                        const ShaderValue luminance = w.member(m_Constants, 7, stage);
                        const ShaderValue factor = w.add(w.multiply(w.component(luminance, 0), w.component(texture(source), 0)), w.component(luminance, 1));
                        result = w.multiply(result, factor);
                    }
                    break;
                }
                case ModeDotST:
                    m_Dot[stage] = dotProduct(stage, stage);
                    result = sample2D(stage, w.compose({ earlierDot(stage, 1), m_Dot[stage] }));
                    break;
                case ModeDotZW:
                case ModeDotProduct:
                    m_Dot[stage] = dotProduct(stage, stage);
                    break;
                case ModeDotReflectDiffuse:
                    // At stage 2: stage 3's product early, for the normal.
                    m_Dot[stage] = dotProduct(stage, stage);
                    if (stage + 1 < TextureStages)
                    {
                        const ShaderValue next = dotProduct(stage + 1, stage + 1);
                        result = sample3D(stage, w.compose({ earlierDot(stage, 1), m_Dot[stage], next }));
                    }
                    break;
                case ModeDotReflectSpecular: {
                    if (stage < 2)
                    {
                        break;
                    }
                    // At stage 3: the eye vector from the three stages' w.
                    m_Dot[stage] = dotProduct(stage, stage);
                    const ShaderValue normal = w.compose({ earlierDot(stage, 2), earlierDot(stage, 1), m_Dot[stage] });
                    const ShaderValue eye = w.compose({ w.component(m_Coordinates[stage - 2], 3), w.component(m_Coordinates[stage - 1], 3), w.component(m_Coordinates[stage], 3) });
                    const ShaderValue scaled = w.divide(w.multiply(w.multiply(normal, w.constant(2.0f)), w.dot(normal, eye)), w.dot(normal, normal));
                    result = sample3D(stage, w.subtract(scaled, eye));
                    break;
                }
                case ModeDotSTR3D:
                case ModeDotSTRCube:
                    m_Dot[stage] = dotProduct(stage, stage);
                    result = sample3D(stage, w.compose({ earlierDot(stage, 2), earlierDot(stage, 1), m_Dot[stage] }));
                    break;
                case ModeDependentAR:
                    result = sample2D(stage, w.swizzle(texture(inputStage(stage)), { 3, 0 }));
                    break;
                case ModeDependentGB:
                    result = sample2D(stage, w.swizzle(texture(inputStage(stage)), { 1, 2 }));
                    break;
                default:
                    break;
                }
                w.store(m_Texture[stage], result);
            }

            ShaderValue factor(std::uint32_t member, std::uint32_t stage, std::uint32_t uniqueBit)
            {
                if (stage == s_FinalStage)
                {
                    return m_Writer.member(m_Constants, 2, member);
                }
                const bool unique = m_Key.CombinerControl >> uniqueBit & 1;
                return m_Writer.member(m_Constants, member, unique ? stage : 0);
            }

            ShaderValue variable(std::uint32_t reg, std::uint32_t stage)
            {
                ShaderWriter& w = m_Writer;
                switch (reg)
                {
                case RegisterFactor0:
                    return factor(0, stage, 12);
                case RegisterFactor1:
                    return stage == s_FinalStage ? w.member(m_Constants, 2, 1u) : factor(1, stage, 16);
                case RegisterFog:
                    return m_Fog;
                case RegisterDiffuse:
                    return w.load(m_Diffuse, ScalarKind::Float, 4);
                case RegisterSpecular:
                    return w.load(m_Specular, ScalarKind::Float, 4);
                case RegisterSpare0:
                    return w.load(m_Spare0, ScalarKind::Float, 4);
                case RegisterSpare1:
                    return w.load(m_Spare1, ScalarKind::Float, 4);
                case RegisterSumSpecularSpare0:
                    if (stage == s_FinalStage)
                    {
                        return m_Sum;
                    }
                    break;
                case RegisterProductEF:
                    if (stage == s_FinalStage)
                    {
                        return m_Product;
                    }
                    break;
                default:
                    if (reg >= RegisterTexture0 && reg <= RegisterTexture3)
                    {
                        return texture(reg - RegisterTexture0);
                    }
                    break;
                }
                return w.constant({ 0.0f, 0.0f, 0.0f, 0.0f });
            }

            // A combiner input: its register's color or alpha, mapped (PS_INPUTMAPPING).
            ShaderValue input(Input in, bool alphaPortion, std::uint32_t stage)
            {
                ShaderWriter& w = m_Writer;
                const ShaderValue whole = variable(in.Register, stage);
                ShaderValue v;
                if (alphaPortion)
                {
                    v = w.component(whole, in.Alpha ? 3 : 2);
                }
                else
                {
                    v = in.Alpha ? w.splat(w.component(whole, 3), 3) : w.swizzle(whole, { 0, 1, 2 });
                }
                const ShaderValue positive = w.maximum(v, w.constant(0.0f));
                switch (in.Mapping)
                {
                case 0x00:
                    return positive;
                case 0x20:
                    return w.subtract(w.constant(1.0f), w.clamp(v, 0.0f, 1.0f));
                case 0x40:
                    return w.subtract(w.multiply(positive, w.constant(2.0f)), w.constant(1.0f));
                case 0x60:
                    return w.add(w.multiply(positive, w.constant(-2.0f)), w.constant(1.0f));
                case 0x80:
                    return w.subtract(positive, w.constant(0.5f));
                case 0xA0:
                    return w.add(w.negate(positive), w.constant(0.5f));
                case 0xC0:
                    return v;
                default:
                    return w.negate(v);
                }
            }

            // PS_COMBINEROUTPUT's bias and shift.
            ShaderValue mapOutput(ShaderValue v, std::uint32_t mapping)
            {
                ShaderWriter& w = m_Writer;
                switch (mapping)
                {
                case 0x08:
                    return w.subtract(v, w.constant(0.5f));
                case 0x10:
                    return w.multiply(v, w.constant(2.0f));
                case 0x18:
                    return w.multiply(w.subtract(v, w.constant(0.5f)), w.constant(2.0f));
                case 0x20:
                    return w.multiply(v, w.constant(4.0f));
                case 0x30:
                    return w.divide(v, w.constant(2.0f));
                default:
                    return v;
                }
            }

            ID destination(std::uint32_t reg)
            {
                switch (reg)
                {
                case RegisterDiffuse:
                    return m_Diffuse;
                case RegisterSpecular:
                    return m_Specular;
                case RegisterSpare0:
                    return m_Spare0;
                case RegisterSpare1:
                    return m_Spare1;
                default:
                    return reg >= RegisterTexture0 && reg <= RegisterTexture3 ? m_Texture[reg - RegisterTexture0] : 0;
                }
            }

            struct Write
            {
                ID Destination;
                ShaderValue Value;
                std::uint32_t Mask;
            };

            // One portion of a stage, whose writes come back to the caller: both portions
            // read the registers before either writes.
            void portion(std::uint32_t inputs, std::uint32_t outputs, bool alpha, std::uint32_t stage, std::vector<Write>& writes)
            {
                ShaderWriter& w = m_Writer;
                const ShaderValue a = input(parseInput(inputs >> 24), alpha, stage);
                const ShaderValue b = input(parseInput(inputs >> 16 & 0xFF), alpha, stage);
                const ShaderValue c = input(parseInput(inputs >> 8 & 0xFF), alpha, stage);
                const ShaderValue d = input(parseInput(inputs & 0xFF), alpha, stage);
                const std::uint32_t flags = outputs >> 12;
                const std::uint32_t mapping = flags & 0x38;
                const std::uint32_t components = alpha ? 1 : 3;
                const ShaderValue abRaw = w.resize(flags & 2 ? w.dot(a, b) : w.multiply(a, b), components);
                const ShaderValue cdRaw = w.resize(flags & 1 ? w.dot(c, d) : w.multiply(c, d), components);
                const ShaderValue ab = w.clamp(mapOutput(abRaw, mapping), -1.0f, 1.0f);
                const ShaderValue cd = w.clamp(mapOutput(cdRaw, mapping), -1.0f, 1.0f);
                ShaderValue sum;
                if (flags & 4)
                {
                    const ShaderValue spareAlpha = w.component(w.load(m_Spare0, ScalarKind::Float, 4), 3);
                    ShaderValue condition;
                    if (m_Key.CombinerControl >> 8 & 1)
                    {
                        condition = w.compare(spv::Op::OpFOrdGreaterThanEqual, spareAlpha, w.constant(0.5f));
                    }
                    else
                    {
                        const ShaderValue bits = w.convertToInt(w.multiply(spareAlpha, w.constant(255.0f)));
                        condition = w.compare(spv::Op::OpIEqual, w.integer(spv::Op::OpBitwiseAnd, bits, w.constantInt(1)), w.constantInt(1));
                    }
                    sum = w.select(condition, cdRaw, abRaw);
                }
                else
                {
                    sum = w.add(abRaw, cdRaw);
                }
                sum = w.clamp(mapOutput(sum, mapping), -1.0f, 1.0f);
                auto record = [&](std::uint32_t reg, ShaderValue value)
                {
                    if (const ID target = destination(reg))
                    {
                        if (alpha)
                        {
                            writes.push_back({ target, w.splat(value, 4), 0x1 });
                        }
                        else
                        {
                            writes.push_back({ target, w.compose({ value, w.constant(0.0f) }), 0xE });
                        }
                    }
                };
                const std::uint32_t abTarget = outputs >> 4 & 0xF;
                const std::uint32_t cdTarget = outputs & 0xF;
                record(abTarget, ab);
                if (!alpha && (flags & 0x80) && destination(abTarget))
                {
                    writes.push_back({ destination(abTarget), w.splat(w.component(ab, 2), 4), 0x1 });
                }
                record(cdTarget, cd);
                if (!alpha && (flags & 0x40) && destination(cdTarget))
                {
                    writes.push_back({ destination(cdTarget), w.splat(w.component(cd, 2), 4), 0x1 });
                }
                record(outputs >> 8 & 0xF, sum);
            }

            void combinerStage(std::uint32_t stage)
            {
                std::vector<Write> writes;
                portion(m_Key.ColorInputs[stage], m_Key.ColorOutputs[stage], false, stage, writes);
                portion(m_Key.AlphaInputs[stage], m_Key.AlphaOutputs[stage], true, stage, writes);
                for (const Write& write : writes)
                {
                    m_Writer.storeMasked(write.Destination, write.Value, write.Mask);
                }
            }

            ShaderValue finalCombiner()
            {
                ShaderWriter& w = m_Writer;
                if (m_Key.FinalInputs0 == 0 && m_Key.FinalInputs1 == 0)
                {
                    // Without a final combiner, the result is r0, fogged.
                    const ShaderValue spare = w.load(m_Spare0, ScalarKind::Float, 4);
                    const ShaderValue rgb = w.mix(w.swizzle(m_Fog, { 0, 1, 2 }), w.clamp(w.swizzle(spare, { 0, 1, 2 }), 0.0f, 1.0f), w.component(m_Fog, 3));
                    return w.compose({ rgb, w.clamp(w.component(spare, 3), 0.0f, 1.0f) });
                }
                const std::uint32_t flags = m_Key.FinalInputs1 & 0xFF;
                ShaderValue specular = w.swizzle(w.load(m_Specular, ScalarKind::Float, 4), { 0, 1, 2 });
                ShaderValue spare = w.swizzle(w.load(m_Spare0, ScalarKind::Float, 4), { 0, 1, 2 });
                if (flags & 0x40)
                {
                    specular = w.subtract(w.constant(1.0f), specular);
                }
                if (flags & 0x20)
                {
                    spare = w.subtract(w.constant(1.0f), spare);
                }
                ShaderValue sum = w.add(specular, spare);
                if (flags & 0x80)
                {
                    sum = w.clamp(sum, 0.0f, 1.0f);
                }
                m_Sum = w.compose({ sum, w.constant(0.0f) });
                const ShaderValue e = input(parseInput(m_Key.FinalInputs1 >> 24), false, s_FinalStage);
                const ShaderValue f = input(parseInput(m_Key.FinalInputs1 >> 16 & 0xFF), false, s_FinalStage);
                m_Product = w.compose({ w.multiply(e, f), w.constant(0.0f) });
                const ShaderValue a = input(parseInput(m_Key.FinalInputs0 >> 24), false, s_FinalStage);
                const ShaderValue b = input(parseInput(m_Key.FinalInputs0 >> 16 & 0xFF), false, s_FinalStage);
                const ShaderValue c = input(parseInput(m_Key.FinalInputs0 >> 8 & 0xFF), false, s_FinalStage);
                const ShaderValue d = input(parseInput(m_Key.FinalInputs0 & 0xFF), false, s_FinalStage);
                const ShaderValue g = input(parseInput(m_Key.FinalInputs1 >> 8 & 0xFF), true, s_FinalStage);
                const ShaderValue rgb = w.add(d, w.mix(c, b, a));
                return w.compose({ w.clamp(rgb, 0.0f, 1.0f), w.clamp(g, 0.0f, 1.0f) });
            }

            void alphaTest(ShaderValue alpha)
            {
                ShaderWriter& w = m_Writer;
                const ShaderValue value = w.extended(GLSLstd450Round, w.multiply(alpha, w.constant(255.0f)));
                const ShaderValue reference = w.component(w.member(m_Constants, 4, 0u), 0);
                spv::Op passes = spv::Op::OpNop;
                switch (m_Key.AlphaFunction)
                {
                case 0:
                    w.discardIf(w.constantBool(true));
                    return;
                case 1:
                    passes = spv::Op::OpFOrdLessThan;
                    break;
                case 2:
                    passes = spv::Op::OpFOrdEqual;
                    break;
                case 3:
                    passes = spv::Op::OpFOrdLessThanEqual;
                    break;
                case 4:
                    passes = spv::Op::OpFOrdGreaterThan;
                    break;
                case 5:
                    passes = spv::Op::OpFOrdNotEqual;
                    break;
                case 6:
                    passes = spv::Op::OpFOrdGreaterThanEqual;
                    break;
                default:
                    return;
                }
                w.discardIf(w.logicalNot(w.compare(passes, value, reference)));
            }

            const FragmentShaderKey& m_Key;
            ShaderWriter m_Writer;
            ID m_Constants = 0;
            std::array<ID, TextureStages> m_Samplers{};
            std::array<ShaderValue, TextureStages> m_Coordinates{};
            std::array<ID, TextureStages> m_Texture{};
            std::array<ShaderValue, TextureStages> m_Dot{};
            ID m_Diffuse = 0;
            ID m_Specular = 0;
            ID m_Spare0 = 0;
            ID m_Spare1 = 0;
            ShaderValue m_Fog;
            ShaderValue m_Sum;
            ShaderValue m_Product;
        };
    }

    std::size_t FragmentShaderKeyHash::operator()(const FragmentShaderKey& key) const noexcept
    {
        std::size_t hash = 0xCBF29CE484222325ull;
        auto mix = [&](std::uint64_t value)
        {
            hash = (hash ^ value) * 0x100000001B3ull;
        };
        mix(key.CombinerControl);
        for (std::uint32_t i = 0; i < CombinerStages; i++)
        {
            mix(static_cast<std::uint64_t>(key.ColorInputs[i]) << 32 | key.ColorOutputs[i]);
            mix(static_cast<std::uint64_t>(key.AlphaInputs[i]) << 32 | key.AlphaOutputs[i]);
        }
        mix(static_cast<std::uint64_t>(key.FinalInputs0) << 32 | key.FinalInputs1);
        mix(static_cast<std::uint64_t>(key.StageProgram) << 32 | key.OtherStageInput);
        mix(static_cast<std::uint64_t>(key.DotMapping) << 32 | key.ClipPlaneMode);
        std::uint64_t small = key.AlphaKill | key.AlphaTest << 8 | static_cast<std::uint64_t>(key.AlphaFunction) << 9 | static_cast<std::uint64_t>(key.FlatShading) << 12 | static_cast<std::uint64_t>(key.TwoSidedLighting) << 13;
        for (std::uint32_t i = 0; i < TextureStages; i++)
        {
            small |= static_cast<std::uint64_t>(key.Textures[i]) << (16 + i * 4);
        }
        mix(small);
        return hash;
    }

    bool stageSamples(std::uint32_t mode) noexcept
    {
        switch (mode)
        {
        case ModeNone:
        case ModePassThrough:
        case ModeClipPlane:
        case ModeDotZW:
        case ModeDotProduct:
            return false;
        default:
            return true;
        }
    }

    std::vector<std::uint32_t> translateFragmentShader(const FragmentShaderKey& key)
    {
        return FragmentTranslator(key).translate();
    }
}
