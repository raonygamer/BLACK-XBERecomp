#pragma once

#include "nv2a/KelvinMethods.hpp"

#include <array>
#include <cstdint>

namespace blackout::nv2a
{
    // The state of the NV2A's 3D class as the title's methods leave it: the last value of
    // each method, the vertex program and the transform constants, which the
    // fixed-function matrices and viewport share, and each attribute's inline value. The
    // GPU translates draws from it.
    class Kelvin final
    {
    public:
        using Instruction = std::array<std::uint32_t, 4>;
        using Vector = std::array<float, 4>;

        // What storing a method finished.
        enum class Effect : std::uint8_t
        {
            None,
            // The inline position was written whole: an immediate-mode vertex.
            Vertex
        };

        Kelvin();

        Effect store(std::uint32_t method, std::uint32_t value);

        // The value last written to method.
        std::uint32_t value(std::uint32_t method) const noexcept
        {
            return m_Methods[(method & (kelvin::MethodSpace - 4)) / 4];
        }

        float floatValue(std::uint32_t method) const noexcept;

        const std::array<Instruction, kelvin::ProgramSlots>& program() const noexcept
        {
            return m_Program;
        }

        const std::array<Vector, kelvin::ConstantRegisters>& constants() const noexcept
        {
            return m_Constants;
        }

        const std::array<Vector, kelvin::Attributes>& inlineAttributes() const noexcept
        {
            return m_InlineAttributes;
        }

        // Increases when the constants, the inline attributes or the fog parameters change,
        // so that copies of them are made again only then.
        std::uint64_t vertexUniformGeneration() const noexcept
        {
            return m_VertexUniformGeneration;
        }

    private:
        void storeConstant(std::uint32_t row, std::uint32_t component, std::uint32_t value);
        void storeMatrix(std::uint32_t method, std::uint32_t base, std::uint32_t firstRow, std::uint32_t rowsApart);
        void setAttribute(std::uint32_t attribute, std::uint32_t component, float value);

        std::array<std::uint32_t, kelvin::MethodSpace / 4> m_Methods{};
        std::array<Instruction, kelvin::ProgramSlots> m_Program{};
        std::array<Vector, kelvin::ConstantRegisters> m_Constants{};
        std::array<Vector, kelvin::Attributes> m_InlineAttributes{};
        std::uint32_t m_ProgramLoad = 0;
        std::uint32_t m_ConstantLoad = 0;
        std::uint64_t m_VertexUniformGeneration = 1;
    };
}
