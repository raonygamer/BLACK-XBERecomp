#pragma once

#include "shader/spirv/SPIRVBuilder.hpp"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string_view>
#include <vector>

namespace blackout::shader
{
    // The scalar kind of a value a shader computes.
    enum class ScalarKind : std::uint8_t
    {
        Float,
        Int,
        UInt,
        Bool
    };

    // A value of the function being written: its ID, its scalar kind and its component
    // count, from 1 (a scalar) to 4.
    struct ShaderValue
    {
        SPIRVBuilder::ID ID = 0;
        ScalarKind Kind = ScalarKind::Float;
        std::uint32_t Components = 1;
    };

    // Writes one shader's main function over SPIRVBuilder with typed values, so that
    // translators state the arithmetic instead of SPIR-V's operand lists. Scalars mix
    // with vectors where GLSL would allow it: they are spread across the components first.
    class ShaderWriter
    {
    public:
        using ID = SPIRVBuilder::ID;

        explicit ShaderWriter(spv::ExecutionModel model);

        SPIRVBuilder& builder() noexcept
        {
            return m_Builder;
        }

        // Types.
        ID type(ScalarKind kind, std::uint32_t components = 1);
        ID pointerType(spv::StorageClass storage, ID type);

        // Constants.
        ShaderValue constant(float value);
        ShaderValue constant(std::initializer_list<float> values);
        ShaderValue constantInt(std::int32_t value);
        ShaderValue constantUInt(std::uint32_t value);
        ShaderValue constantBool(bool value);

        // Interface variables, decorated with their location or built-in, and listed for
        // the entry point.
        ID input(ScalarKind kind, std::uint32_t components, std::uint32_t location, bool flat = false);
        ID output(ScalarKind kind, std::uint32_t components, std::uint32_t location, bool flat = false);
        ID builtInInput(spv::BuiltIn builtIn, ScalarKind kind, std::uint32_t components);
        ID builtInOutput(spv::BuiltIn builtIn, ScalarKind kind, std::uint32_t components);

        // A uniform block of vec4 arrays, in std140 layout, at descriptor set 0 and
        // binding. Returns the block variable; members are reached with member().
        ID uniformBlock(std::uint32_t binding, std::span<const std::uint32_t> vec4ArrayLengths, std::string_view name);
        // Element index of member array of a block from uniformBlock.
        ShaderValue member(ID block, std::uint32_t member, ShaderValue index);
        ShaderValue member(ID block, std::uint32_t member, std::uint32_t index);

        // A combined image and sampler at descriptor set 0 and binding.
        ID sampler(std::uint32_t binding, spv::Dim dimension);
        // Samples with implicit level of detail; coordinates as the dimension needs.
        ShaderValue sample(ID sampler, spv::Dim dimension, ShaderValue coordinates);
        // Samples 2D or 3D with coordinates divided by their last component first.
        ShaderValue sampleProjected(ID sampler, ShaderValue coordinates);

        // A Function variable of the main function, with an initial value.
        ID variable(ScalarKind kind, std::uint32_t components, ShaderValue initial);
        ShaderValue load(ID pointer, ScalarKind kind, std::uint32_t components);
        void store(ID pointer, ShaderValue value);
        // Stores the components of a 4-component value that mask selects (x is bit 3, as
        // the NV2A's write masks have it) into a 4-component variable.
        void storeMasked(ID pointer, ShaderValue value, std::uint32_t mask);

        // Components.
        ShaderValue swizzle(ShaderValue value, std::span<const std::uint32_t> components);
        ShaderValue swizzle(ShaderValue value, std::initializer_list<std::uint32_t> components);
        ShaderValue component(ShaderValue value, std::uint32_t index);
        ShaderValue splat(ShaderValue scalar, std::uint32_t components);
        ShaderValue compose(std::span<const ShaderValue> parts);
        ShaderValue compose(std::initializer_list<ShaderValue> parts);
        // A value with the component count, spreading a scalar or dropping components.
        ShaderValue resize(ShaderValue value, std::uint32_t components);

        // Arithmetic, on floats unless noted.
        ShaderValue add(ShaderValue a, ShaderValue b);
        ShaderValue subtract(ShaderValue a, ShaderValue b);
        ShaderValue multiply(ShaderValue a, ShaderValue b);
        ShaderValue divide(ShaderValue a, ShaderValue b);
        ShaderValue negate(ShaderValue a);
        ShaderValue dot(ShaderValue a, ShaderValue b);
        ShaderValue minimum(ShaderValue a, ShaderValue b);
        ShaderValue maximum(ShaderValue a, ShaderValue b);
        ShaderValue clamp(ShaderValue value, float low, float high);
        ShaderValue mix(ShaderValue a, ShaderValue b, ShaderValue weight);
        ShaderValue extended(GLSLstd450 instruction, ShaderValue value);
        ShaderValue floor(ShaderValue value);
        ShaderValue absolute(ShaderValue value);
        ShaderValue exp2(ShaderValue value);
        ShaderValue log2(ShaderValue value);

        // Comparisons, giving booleans with the operands' component count.
        ShaderValue compare(spv::Op opcode, ShaderValue a, ShaderValue b);
        ShaderValue logicalAnd(ShaderValue a, ShaderValue b);
        ShaderValue logicalOr(ShaderValue a, ShaderValue b);
        ShaderValue logicalNot(ShaderValue a);
        ShaderValue isNaN(ShaderValue value);
        ShaderValue isInfinite(ShaderValue value);
        // condition ? whenTrue : whenFalse, a scalar condition choosing whole vectors.
        ShaderValue select(ShaderValue condition, ShaderValue whenTrue, ShaderValue whenFalse);
        // 1.0 where condition holds, 0.0 where not.
        ShaderValue toFloat(ShaderValue condition);

        // Conversions.
        ShaderValue convertToInt(ShaderValue value);
        ShaderValue convertToFloat(ShaderValue value);
        ShaderValue bitcast(ShaderValue value, ScalarKind kind);
        ShaderValue integer(spv::Op opcode, ShaderValue a, ShaderValue b);

        // Discards the fragment where condition holds.
        void discardIf(ShaderValue condition);

        // Ends main and returns the module.
        std::vector<std::uint32_t> finish();

    private:
        ShaderValue value(ID id, ScalarKind kind, std::uint32_t components) const noexcept
        {
            return { id, kind, components };
        }

        // Both operands with one component count, the larger, spreading scalars.
        std::pair<ShaderValue, ShaderValue> match(ShaderValue a, ShaderValue b);
        ShaderValue binary(spv::Op opcode, ShaderValue a, ShaderValue b);
        ID interfaceVariable(spv::StorageClass storage, ScalarKind kind, std::uint32_t components);

        SPIRVBuilder m_Builder;
        spv::ExecutionModel m_Model;
        ID m_Main = 0;
        std::vector<ID> m_Interface;
        std::vector<ID> m_StridedArrays;
    };
}
