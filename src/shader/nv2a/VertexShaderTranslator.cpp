// Translates NV2A vertex programs and the fixed-function vertex state to SPIR-V.
//
// The microcode's fields and the semantics of its operations follow xemu's GLSL
// generator, hw/xbox/nv2a/pgraph/glsl/vsh-prog.c, vsh-ff.c and vsh.c:
//   Copyright (c) 2014 Jannik Vogel
//   Copyright (c) 2012 espes
//   Copyright (c) 2025 Matt Borgerson
//   Based on Cxbx, VertexShader.cpp, Copyright (c) 2004 Aaron Robinson and Kingofc,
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

#include "shader/nv2a/VertexShaderTranslator.hpp"

#include "shader/nv2a/ShaderInterface.hpp"
#include "shader/spirv/ShaderWriter.hpp"

#include <bit>
#include <limits>

namespace blackout::shader::nv2a
{
    namespace
    {
        using ID = ShaderWriter::ID;

        // The fields of an instruction (xemu's field_mapping).
        struct Fields
        {
            const VertexInstruction& Words;

            std::uint32_t get(std::uint32_t word, std::uint32_t bit, std::uint32_t length) const noexcept
            {
                return Words[word] >> bit & ((1u << length) - 1);
            }

            std::uint32_t ilu() const noexcept
            {
                return get(1, 25, 3);
            }

            std::uint32_t mac() const noexcept
            {
                return get(1, 21, 4);
            }

            std::uint32_t constant() const noexcept
            {
                return get(1, 13, 8);
            }

            std::uint32_t input() const noexcept
            {
                return get(1, 9, 4);
            }

            std::uint32_t outputMACMask() const noexcept
            {
                return get(3, 24, 4);
            }

            std::uint32_t outputRegister() const noexcept
            {
                return get(3, 20, 4);
            }

            std::uint32_t outputILUMask() const noexcept
            {
                return get(3, 16, 4);
            }

            std::uint32_t outputMask() const noexcept
            {
                return get(3, 12, 4);
            }

            // Set: the output goes to an output register, rather than a constant.
            bool outputToRegister() const noexcept
            {
                return get(3, 11, 1) != 0;
            }

            std::uint32_t outputAddress() const noexcept
            {
                return get(3, 3, 8);
            }

            // Set: the output register takes the ILU's result, rather than the MAC's.
            bool outputFromILU() const noexcept
            {
                return get(3, 2, 1) != 0;
            }

            bool relative() const noexcept
            {
                return get(3, 1, 1) != 0;
            }

            bool final() const noexcept
            {
                return get(3, 0, 1) != 0;
            }
        };

        // Operand A, B or C.
        struct Operand
        {
            bool Negate;
            std::array<std::uint32_t, 4> Swizzle;
            std::uint32_t Register;
            // 1 a temporary, 2 an input, 3 a constant.
            std::uint32_t Mux;
        };

        constexpr std::uint32_t s_MuxTemporary = 1;
        constexpr std::uint32_t s_MuxInput = 2;
        constexpr std::uint32_t s_MuxConstant = 3;

        enum MAC : std::uint32_t
        {
            MACNone,
            MACMove,
            MACMultiply,
            MACAdd,
            MACMultiplyAdd,
            MACDot3,
            MACDotHomogeneous,
            MACDot4,
            MACDistance,
            MACMinimum,
            MACMaximum,
            MACSetLess,
            MACSetGreaterEqual,
            MACAddressLoad
        };

        enum ILU : std::uint32_t
        {
            ILUNone,
            ILUMove,
            ILUReciprocal,
            ILUReciprocalClamped,
            ILUReciprocalSquareRoot,
            ILUExponent,
            ILULogarithm,
            ILULight
        };

        Operand operand(const Fields& fields, std::uint32_t which)
        {
            switch (which)
            {
            case 0:
                return { fields.get(1, 8, 1) != 0, { fields.get(1, 6, 2), fields.get(1, 4, 2), fields.get(1, 2, 2), fields.get(1, 0, 2) }, fields.get(2, 28, 4), fields.get(2, 26, 2) };
            case 1:
                return { fields.get(2, 25, 1) != 0, { fields.get(2, 23, 2), fields.get(2, 21, 2), fields.get(2, 19, 2), fields.get(2, 17, 2) }, fields.get(2, 13, 4), fields.get(2, 11, 2) };
            default: {
                Operand c{ fields.get(2, 10, 1) != 0, { fields.get(2, 8, 2), fields.get(2, 6, 2), fields.get(2, 4, 2), fields.get(2, 2, 2) }, fields.get(2, 0, 2) << 2 | fields.get(3, 30, 2), fields.get(3, 28, 2) };
                // The scalar ILU operations read x alone.
                const std::uint32_t ilu = fields.ilu();
                if (ilu >= ILUReciprocal && ilu <= ILULogarithm)
                {
                    c.Swizzle = { c.Swizzle[0], c.Swizzle[0], c.Swizzle[0], c.Swizzle[0] };
                }
                return c;
            }
            }
        }

        // Output registers by address (xemu's out_reg_name).
        enum Output : std::uint32_t
        {
            OutputPosition = 0,
            OutputDiffuse = 3,
            OutputSpecular = 4,
            OutputFog = 5,
            OutputPointSize = 6,
            OutputBackDiffuse = 7,
            OutputBackSpecular = 8,
            OutputTexture0 = 9,
            OutputTexture3 = 12
        };

        // The fixed-function attributes (the NV2A's vertex attribute assignment).
        enum Attribute : std::uint32_t
        {
            AttributePosition = 0,
            AttributeDiffuse = 3,
            AttributeSpecular = 4,
            AttributeFog = 5,
            AttributeTexture0 = 9
        };

        class VertexTranslator
        {
        public:
            explicit VertexTranslator(const VertexShaderKey& key) :
                m_Key(key),
                m_Writer(spv::ExecutionModel::Vertex)
            {
            }

            std::vector<std::uint32_t> translate()
            {
                m_Constants = m_Writer.uniformBlock(VertexConstantsBinding, VertexConstants::Members, "VertexConstants");
                declareInputs();
                declareRegisters();
                if (m_Key.Program)
                {
                    program();
                }
                else
                {
                    fixedFunction();
                }
                writeOutputs();
                return m_Writer.finish();
            }

        private:
            ShaderValue zero4()
            {
                return m_Writer.constant({ 0.0f, 0.0f, 0.0f, 0.0f });
            }

            ShaderValue constantRegister(std::uint32_t index)
            {
                return m_Writer.member(m_Constants, 0, index);
            }

            void declareInputs()
            {
                const std::uint16_t read = vertexShaderInputs(m_Key);
                for (std::uint32_t i = 0; i < AttributeCount; i++)
                {
                    if ((read >> i & 1) == 0)
                    {
                        m_Inputs[i] = m_Writer.constant({ 0.0f, 0.0f, 0.0f, 1.0f });
                        continue;
                    }
                    if ((m_Key.ArrayInputs >> i & 1) == 0)
                    {
                        m_Inputs[i] = m_Writer.member(m_Constants, 1, i);
                        continue;
                    }
                    switch (m_Key.Decode[i])
                    {
                    case AttributeDecode::Packed:
                        m_Inputs[i] = unpack(m_Writer.load(m_Writer.input(ScalarKind::UInt, 1, i), ScalarKind::UInt, 1));
                        break;
                    case AttributeDecode::ForceW1: {
                        const ShaderValue raw = m_Writer.load(m_Writer.input(ScalarKind::Float, 4, i), ScalarKind::Float, 4);
                        m_Inputs[i] = m_Writer.compose({ m_Writer.swizzle(raw, { 0, 1, 2 }), m_Writer.constant(1.0f) });
                        break;
                    }
                    case AttributeDecode::Plain:
                        m_Inputs[i] = m_Writer.load(m_Writer.input(ScalarKind::Float, 4, i), ScalarKind::Float, 4);
                        break;
                    }
                }
            }

            // NV2A CMP: x in bits 0 to 10, y in 11 to 21, z in 22 to 31, each signed and
            // normalized.
            ShaderValue unpack(ShaderValue packed)
            {
                const ShaderValue bits = m_Writer.bitcast(packed, ScalarKind::Int);
                auto field = [&](std::int32_t left, std::int32_t right)
                {
                    const ShaderValue shifted = left ? m_Writer.integer(spv::Op::OpShiftLeftLogical, bits, m_Writer.constantInt(left)) : bits;
                    return m_Writer.convertToFloat(m_Writer.integer(spv::Op::OpShiftRightArithmetic, shifted, m_Writer.constantInt(right)));
                };
                const ShaderValue integers = m_Writer.compose({ field(21, 21), field(10, 21), field(0, 22) });
                const ShaderValue normalized = m_Writer.maximum(m_Writer.divide(integers, m_Writer.constant({ 1023.0f, 1023.0f, 511.0f })), m_Writer.constant(-1.0f));
                return m_Writer.compose({ normalized, m_Writer.constant(1.0f) });
            }

            void declareRegisters()
            {
                const ShaderValue zero = zero4();
                const ShaderValue opaque = m_Writer.constant({ 0.0f, 0.0f, 0.0f, 1.0f });
                for (ID& temporary : m_Temporaries)
                {
                    temporary = m_Writer.variable(ScalarKind::Float, 4, zero);
                }
                m_Position = m_Writer.variable(ScalarKind::Float, 4, zero);
                m_Diffuse = m_Writer.variable(ScalarKind::Float, 4, opaque);
                m_Specular = m_Writer.variable(ScalarKind::Float, 4, zero);
                m_BackDiffuse = m_Writer.variable(ScalarKind::Float, 4, opaque);
                m_BackSpecular = m_Writer.variable(ScalarKind::Float, 4, zero);
                m_Fog = m_Writer.variable(ScalarKind::Float, 4, zero);
                m_PointSize = m_Writer.variable(ScalarKind::Float, 4, m_Writer.constant({ 1.0f, 1.0f, 1.0f, 1.0f }));
                for (ID& texture : m_Textures)
                {
                    texture = m_Writer.variable(ScalarKind::Float, 4, opaque);
                }
                m_Address = m_Writer.variable(ScalarKind::Int, 1, m_Writer.constantInt(0));
            }

            // R12 reads back as oPos.
            ID temporary(std::uint32_t index)
            {
                return index == 12 ? m_Position : m_Temporaries[index % 12];
            }

            ID outputRegister(std::uint32_t address)
            {
                switch (address)
                {
                case OutputPosition:
                    return m_Position;
                case OutputDiffuse:
                    return m_Diffuse;
                case OutputSpecular:
                    return m_Specular;
                case OutputFog:
                    return m_Fog;
                case OutputPointSize:
                    return m_PointSize;
                case OutputBackDiffuse:
                    return m_BackDiffuse;
                case OutputBackSpecular:
                    return m_BackSpecular;
                default:
                    if (address >= OutputTexture0 && address <= OutputTexture3)
                    {
                        return m_Textures[address - OutputTexture0];
                    }
                    return 0;
                }
            }

            ShaderValue source(const Fields& fields, std::uint32_t which)
            {
                const Operand o = operand(fields, which);
                ShaderValue base;
                switch (o.Mux)
                {
                case s_MuxTemporary:
                    base = m_Writer.load(temporary(o.Register), ScalarKind::Float, 4);
                    break;
                case s_MuxInput:
                    base = m_Inputs[fields.input()];
                    break;
                case s_MuxConstant:
                    if (fields.relative())
                    {
                        const ShaderValue address = m_Writer.add(m_Writer.load(m_Address, ScalarKind::Int, 1), m_Writer.constantInt(static_cast<std::int32_t>(fields.constant())));
                        const ShaderWriter::ID index = m_Writer.builder().glsl(m_Writer.type(ScalarKind::Int), GLSLstd450SClamp, { address.ID, m_Writer.constantInt(0).ID, m_Writer.constantInt(ConstantRegisters - 1).ID });
                        base = m_Writer.member(m_Constants, 0, ShaderValue{ index, ScalarKind::Int, 1 });
                    }
                    else
                    {
                        base = constantRegister(fields.constant() % ConstantRegisters);
                    }
                    break;
                default:
                    base = zero4();
                    break;
                }
                if (o.Swizzle != std::array<std::uint32_t, 4>{ 0, 1, 2, 3 })
                {
                    base = m_Writer.swizzle(base, o.Swizzle);
                }
                return o.Negate ? m_Writer.negate(base) : base;
            }

            // a * b, where a zero factor gives zero even when the other is infinite or NaN.
            ShaderValue multiplyGuarded(ShaderValue a, ShaderValue b)
            {
                const ShaderValue zero = zero4();
                const ShaderValue eitherZero = m_Writer.logicalOr(m_Writer.compare(spv::Op::OpFOrdEqual, a, zero), m_Writer.compare(spv::Op::OpFOrdEqual, b, zero));
                return m_Writer.select(eitherZero, zero, m_Writer.multiply(a, b));
            }

            // The magnitude kept between 2^-64 and 2^64, the sign kept.
            ShaderValue clampMagnitude(ShaderValue v)
            {
                const ShaderValue magnitude = m_Writer.clamp(m_Writer.absolute(v), 5.42101e-20f, 1.84467e+19f);
                return m_Writer.multiply(m_Writer.extended(GLSLstd450FSign, v), magnitude);
            }

            ShaderValue splat4(ShaderValue scalar)
            {
                return m_Writer.splat(scalar, 4);
            }

            ShaderValue macResult(std::uint32_t op, ShaderValue a, ShaderValue b, ShaderValue c)
            {
                ShaderWriter& w = m_Writer;
                switch (op)
                {
                case MACMove:
                case MACAddressLoad:
                    return a;
                case MACMultiply:
                    return multiplyGuarded(a, b);
                case MACAdd:
                    return w.add(a, c);
                case MACMultiplyAdd:
                    return w.add(multiplyGuarded(a, b), c);
                case MACDot3:
                    return splat4(w.dot(w.swizzle(a, { 0, 1, 2 }), w.swizzle(b, { 0, 1, 2 })));
                case MACDotHomogeneous:
                    return splat4(w.dot(w.compose({ w.swizzle(a, { 0, 1, 2 }), w.constant(1.0f) }), b));
                case MACDot4:
                    return splat4(w.dot(a, b));
                case MACDistance:
                    return w.compose({ w.constant(1.0f), w.multiply(w.component(a, 1), w.component(b, 1)), w.component(a, 2), w.component(b, 3) });
                case MACMinimum:
                    return w.minimum(a, b);
                case MACMaximum:
                    return w.maximum(a, b);
                case MACSetLess:
                    return w.toFloat(w.compare(spv::Op::OpFOrdLessThan, a, b));
                case MACSetGreaterEqual:
                    return w.toFloat(w.compare(spv::Op::OpFOrdGreaterThanEqual, a, b));
                default:
                    return zero4();
                }
            }

            ShaderValue iluResult(std::uint32_t op, ShaderValue c)
            {
                ShaderWriter& w = m_Writer;
                const ShaderValue x = w.component(c, 0);
                const ShaderValue infinity = w.constant(std::numeric_limits<float>::infinity());
                switch (op)
                {
                case ILUMove:
                    return c;
                case ILUReciprocal:
                    return splat4(w.divide(w.constant(1.0f), x));
                case ILUReciprocalClamped:
                    return splat4(clampMagnitude(w.divide(w.constant(1.0f), x)));
                case ILUReciprocalSquareRoot:
                    return splat4(w.select(w.compare(spv::Op::OpFOrdEqual, x, w.constant(0.0f)), infinity, w.extended(GLSLstd450InverseSqrt, w.absolute(x))));
                case ILUExponent: {
                    const ShaderValue whole = w.floor(x);
                    return w.compose({ w.exp2(whole), w.subtract(x, whole), w.exp2(x), w.constant(1.0f) });
                }
                case ILULogarithm: {
                    const ShaderValue magnitude = w.absolute(x);
                    const ShaderValue logarithm = w.log2(magnitude);
                    const ShaderValue exponent = w.floor(logarithm);
                    const ShaderValue result = w.compose({ exponent, w.divide(magnitude, w.exp2(exponent)), logarithm, w.constant(1.0f) });
                    const ShaderValue zeroResult = w.compose({ w.negate(infinity), w.constant(1.0f), w.negate(infinity), w.constant(1.0f) });
                    return w.select(w.compare(spv::Op::OpFOrdEqual, magnitude, w.constant(0.0f)), zeroResult, result);
                }
                case ILULight: {
                    // The power is clamped to 128 less 1/256.
                    constexpr float cap = 127.99609375f;
                    const ShaderValue diffuse = w.maximum(w.component(c, 0), w.constant(0.0f));
                    const ShaderValue power = w.clamp(w.component(c, 3), -cap, cap);
                    const ShaderValue specular = w.exp2(w.multiply(power, w.log2(w.maximum(w.component(c, 1), w.constant(0.0f)))));
                    const ShaderValue lit = w.select(w.compare(spv::Op::OpFOrdGreaterThan, diffuse, w.constant(0.0f)), specular, w.constant(0.0f));
                    return w.compose({ w.constant(1.0f), diffuse, lit, w.constant(1.0f) });
                }
                default:
                    return zero4();
                }
            }

            void program()
            {
                for (const VertexInstruction& words : m_Key.Instructions)
                {
                    const Fields fields{ words };
                    const std::uint32_t mac = fields.mac();
                    const std::uint32_t ilu = fields.ilu();
                    if (mac != MACNone || ilu != ILUNone)
                    {
                        instruction(fields, mac, ilu);
                    }
                    if (fields.final())
                    {
                        break;
                    }
                }
            }

            // The MAC and the ILU read their operands before either writes.
            void instruction(const Fields& fields, std::uint32_t mac, std::uint32_t ilu)
            {
                const ShaderValue a = source(fields, 0);
                const ShaderValue b = source(fields, 1);
                const ShaderValue c = source(fields, 2);
                ShaderValue macValue;
                ShaderValue iluValue;
                if (mac != MACNone)
                {
                    macValue = macResult(mac, a, b, c);
                }
                if (ilu != ILUNone)
                {
                    iluValue = iluResult(ilu, c);
                }
                const std::uint32_t target = fields.outputRegister();
                if (mac == MACAddressLoad)
                {
                    const ShaderValue rounded = m_Writer.floor(m_Writer.add(m_Writer.component(macValue, 0), m_Writer.constant(0.001f)));
                    m_Writer.store(m_Address, m_Writer.convertToInt(rounded));
                }
                else if (mac != MACNone)
                {
                    // Paired with an ILU operation, the MAC's writes to R1 are lost.
                    const std::uint32_t mask = ilu != ILUNone && target == 1 ? 0 : fields.outputMACMask();
                    if (target <= 12)
                    {
                        m_Writer.storeMasked(temporary(target), macValue, mask);
                    }
                }
                if (ilu != ILUNone)
                {
                    // Paired with a MAC operation, the ILU writes R1.
                    const std::uint32_t iluTarget = mac != MACNone ? 1 : target;
                    if (iluTarget <= 12)
                    {
                        m_Writer.storeMasked(temporary(iluTarget), iluValue, fields.outputILUMask());
                    }
                }
                const std::uint32_t mask = fields.outputMask();
                const bool fromILU = fields.outputFromILU();
                if (mask && fields.outputToRegister() && ((fromILU && ilu != ILUNone) || (!fromILU && mac != MACNone && mac != MACAddressLoad)))
                {
                    const std::uint32_t address = fields.outputAddress() & 0xF;
                    if (const ID output = outputRegister(address))
                    {
                        // oFog takes one lane per mask bit, from x.
                        const std::uint32_t lanes = address == OutputFog ? (0xFu << (4 - std::popcount(mask))) & 0xF : mask;
                        m_Writer.storeMasked(output, fromILU ? iluValue : macValue, lanes);
                    }
                }
            }

            ShaderValue transform(ShaderValue vector, std::uint32_t firstRow)
            {
                return m_Writer.compose({ m_Writer.dot(vector, constantRegister(firstRow)), m_Writer.dot(vector, constantRegister(firstRow + 1)), m_Writer.dot(vector, constantRegister(firstRow + 2)), m_Writer.dot(vector, constantRegister(firstRow + 3)) });
            }

            void fixedFunction()
            {
                const ShaderValue position = m_Inputs[AttributePosition];
                m_Writer.store(m_Position, transform(position, transform::CompositeMatrix));
                m_Writer.store(m_Diffuse, m_Inputs[AttributeDiffuse]);
                m_Writer.store(m_Specular, m_Inputs[AttributeSpecular]);
                m_Writer.store(m_BackDiffuse, m_Inputs[AttributeDiffuse]);
                m_Writer.store(m_BackSpecular, m_Inputs[AttributeSpecular]);
                for (std::uint32_t stage = 0; stage < TextureStages; stage++)
                {
                    ShaderValue coordinates = m_Inputs[AttributeTexture0 + stage];
                    if (m_Key.TextureMatrices >> stage & 1)
                    {
                        coordinates = transform(coordinates, transform::TextureMatrix + stage * 8);
                    }
                    m_Writer.store(m_Textures[stage], coordinates);
                }
                if (m_Key.Fog == FogFunction::None)
                {
                    return;
                }
                ShaderValue distance;
                switch (m_Key.FogFrom)
                {
                case FogSource::SpecularAlpha:
                    distance = m_Writer.component(m_Inputs[AttributeSpecular], 3);
                    break;
                case FogSource::FogCoordinate:
                    distance = m_Writer.component(m_Inputs[AttributeFog], 0);
                    break;
                case FogSource::Radial:
                case FogSource::Planar:
                case FogSource::AbsolutePlanar: {
                    const ShaderValue eye = transform(position, transform::ModelViewMatrix);
                    if (m_Key.FogFrom == FogSource::Radial)
                    {
                        const ShaderValue direction = m_Writer.swizzle(eye, { 0, 1, 2 });
                        distance = m_Writer.extended(GLSLstd450Sqrt, m_Writer.dot(direction, direction));
                    }
                    else
                    {
                        const ShaderValue plane = constantRegister(transform::FogPlane);
                        distance = m_Writer.add(m_Writer.dot(m_Writer.swizzle(plane, { 0, 1, 2 }), m_Writer.swizzle(eye, { 0, 1, 2 })), m_Writer.component(plane, 3));
                        if (m_Key.FogFrom == FogSource::AbsolutePlanar)
                        {
                            distance = m_Writer.absolute(distance);
                        }
                    }
                    break;
                }
                }
                m_Writer.store(m_Fog, m_Writer.splat(distance, 4));
            }

            // The fog factor from the fog distance in oFog.x (xemu's vsh.c).
            ShaderValue fogFactor()
            {
                ShaderWriter& w = m_Writer;
                if (m_Key.Fog == FogFunction::None)
                {
                    return w.constant(1.0f);
                }
                const ShaderValue distance = w.component(w.load(m_Fog, ScalarKind::Float, 4), 0);
                const ShaderValue parameters = w.member(m_Constants, 3, 0u);
                const ShaderValue bias = w.component(parameters, 0);
                const ShaderValue scale = w.component(parameters, 1);
                ShaderValue factor;
                float limit = 0.0f;
                switch (m_Key.Fog)
                {
                case FogFunction::Linear:
                case FogFunction::LinearAbsolute:
                    factor = w.subtract(w.add(bias, w.multiply(distance, scale)), w.constant(1.0f));
                    limit = 1.0f;
                    break;
                case FogFunction::Exponential:
                case FogFunction::ExponentialAbsolute:
                    factor = w.subtract(w.add(bias, w.exp2(w.multiply(w.multiply(distance, scale), w.constant(16.0f)))), w.constant(1.5f));
                    limit = m_Key.Fog == FogFunction::Exponential ? 1.0f : 0.0f;
                    break;
                default: {
                    const ShaderValue scaled = w.multiply(distance, scale);
                    factor = w.subtract(w.add(bias, w.exp2(w.multiply(w.negate(w.multiply(scaled, scaled)), w.constant(32.0f)))), w.constant(1.5f));
                    break;
                }
                }
                if (m_Key.Fog == FogFunction::LinearAbsolute || m_Key.Fog == FogFunction::ExponentialAbsolute || m_Key.Fog == FogFunction::ExponentialSquaredAbsolute)
                {
                    factor = w.absolute(factor);
                }
                const ShaderValue limitValue = w.constant(limit);
                factor = w.select(w.isNaN(factor), limitValue, factor);
                factor = w.clamp(factor, -std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
                return w.select(w.isInfinite(distance), limitValue, factor);
            }

            // From the NV2A's screen space to Vulkan's clip space. A program leaves x and y
            // in pixels and z in depth units, already divided by w; the fixed-function
            // composite matrix leaves them undivided, before the viewport's offset.
            ShaderValue clipPosition()
            {
                ShaderWriter& w = m_Writer;
                const ShaderValue position = w.load(m_Position, ScalarKind::Float, 4);
                const ShaderValue surface = w.member(m_Constants, 2, 0u);
                ShaderValue clipW = w.component(position, 3);
                // w 0 is screen space, drawn as w 1.
                clipW = w.select(w.compare(spv::Op::OpFOrdEqual, clipW, w.constant(0.0f)), w.constant(1.0f), clampMagnitude(clipW));
                ShaderValue screen = w.swizzle(position, { 0, 1 });
                ShaderValue depth = w.component(position, 2);
                if (m_Key.Program)
                {
                    depth = w.multiply(depth, clipW);
                }
                else
                {
                    const ShaderValue offset = w.swizzle(constantRegister(transform::ViewportOffset), { 0, 1 });
                    screen = w.add(w.divide(screen, clipW), offset);
                }
                const ShaderValue size = w.swizzle(surface, { 0, 1 });
                const ShaderValue normalized = w.subtract(w.divide(w.multiply(screen, w.constant(2.0f)), size), w.constant(1.0f));
                const ShaderValue clipXY = w.multiply(normalized, clipW);
                const ShaderValue clipZ = w.multiply(depth, w.component(surface, 2));
                return w.compose({ clipXY, clipZ, clipW });
            }

            void writeOutputs()
            {
                ShaderWriter& w = m_Writer;
                const ShaderValue fog = fogFactor();
                w.store(w.builtInOutput(spv::BuiltIn::Position, ScalarKind::Float, 4), clipPosition());
                w.store(w.builtInOutput(spv::BuiltIn::PointSize, ScalarKind::Float, 1), w.constant(1.0f));
                const bool flat = m_Key.FlatShading;
                auto color = [&](ID source, std::uint32_t location)
                {
                    w.store(w.output(ScalarKind::Float, 4, location, flat), w.clamp(w.load(source, ScalarKind::Float, 4), 0.0f, 1.0f));
                };
                color(m_Diffuse, DiffuseVarying);
                color(m_Specular, SpecularVarying);
                color(m_BackDiffuse, BackDiffuseVarying);
                color(m_BackSpecular, BackSpecularVarying);
                for (std::uint32_t stage = 0; stage < TextureStages; stage++)
                {
                    w.store(w.output(ScalarKind::Float, 4, FirstTextureVarying + stage), w.load(m_Textures[stage], ScalarKind::Float, 4));
                }
                w.store(w.output(ScalarKind::Float, 4, FogVarying), w.splat(fog, 4));
            }

            const VertexShaderKey& m_Key;
            ShaderWriter m_Writer;
            ID m_Constants = 0;
            std::array<ShaderValue, AttributeCount> m_Inputs{};
            std::array<ID, 12> m_Temporaries{};
            ID m_Position = 0;
            ID m_Diffuse = 0;
            ID m_Specular = 0;
            ID m_BackDiffuse = 0;
            ID m_BackSpecular = 0;
            ID m_Fog = 0;
            ID m_PointSize = 0;
            std::array<ID, TextureStages> m_Textures{};
            ID m_Address = 0;
        };
    }

    std::size_t VertexShaderKeyHash::operator()(const VertexShaderKey& key) const noexcept
    {
        std::size_t hash = 0xCBF29CE484222325ull;
        auto mix = [&](std::uint64_t value)
        {
            hash = (hash ^ value) * 0x100000001B3ull;
        };
        mix(key.Program | key.FlatShading << 1 | static_cast<std::uint32_t>(key.Fog) << 2 | static_cast<std::uint32_t>(key.FogFrom) << 6 | static_cast<std::uint32_t>(key.TextureMatrices) << 10 | static_cast<std::uint64_t>(key.ArrayInputs) << 16);
        for (const AttributeDecode decode : key.Decode)
        {
            mix(static_cast<std::uint64_t>(decode));
        }
        for (const VertexInstruction& instruction : key.Instructions)
        {
            mix(static_cast<std::uint64_t>(instruction[0]) << 32 | instruction[1]);
            mix(static_cast<std::uint64_t>(instruction[2]) << 32 | instruction[3]);
        }
        return hash;
    }

    std::uint16_t vertexShaderInputs(const VertexShaderKey& key)
    {
        if (!key.Program)
        {
            std::uint16_t read = 1u << AttributePosition | 1u << AttributeDiffuse | 1u << AttributeSpecular | 0xFu << AttributeTexture0;
            if (key.Fog != FogFunction::None && key.FogFrom == FogSource::FogCoordinate)
            {
                read |= 1u << AttributeFog;
            }
            return read;
        }
        std::uint16_t read = 0;
        for (const VertexInstruction& words : key.Instructions)
        {
            const Fields fields{ words };
            if (fields.mac() != MACNone || fields.ilu() != ILUNone)
            {
                for (std::uint32_t which = 0; which < 3; which++)
                {
                    if (operand(fields, which).Mux == s_MuxInput)
                    {
                        read |= static_cast<std::uint16_t>(1u << fields.input());
                    }
                }
            }
            if (fields.final())
            {
                break;
            }
        }
        return read;
    }

    std::vector<VertexInstruction> vertexProgram(std::span<const VertexInstruction> slots, std::uint32_t start)
    {
        std::vector<VertexInstruction> instructions;
        for (std::size_t slot = start; slot < slots.size(); slot++)
        {
            instructions.push_back(slots[slot]);
            if (Fields{ slots[slot] }.final())
            {
                break;
            }
        }
        return instructions;
    }

    std::vector<std::uint32_t> translateVertexShader(const VertexShaderKey& key)
    {
        return VertexTranslator(key).translate();
    }
}
