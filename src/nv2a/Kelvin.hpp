#pragma once

#include "nv2a/KelvinMethods.hpp"
#include "nv2a/MethodDecoder.hpp"

#include <array>
#include <cstdint>

namespace blackout::nv2a
{
    // The state of the NV2A's 3D class as the title's methods leave it: the last value of
    // each method, and the memories that methods load, the vertex program and its
    // constants. Renderers read it when they translate a draw.
    class Kelvin final : public MethodSink
    {
    public:
        using Instruction = std::array<std::uint32_t, 4>;
        using Constant = std::array<float, 4>;

        void method(std::uint32_t subchannel, std::uint32_t method, std::uint32_t value) override;

        // The value last written to method.
        std::uint32_t value(std::uint32_t method) const noexcept
        {
            return m_Methods[(method & (kelvin::MethodSpace - 4)) / 4];
        }

        const std::array<Instruction, kelvin::ProgramSlots>& program() const noexcept
        {
            return m_Program;
        }

        const std::array<Constant, kelvin::ConstantRegisters>& constants() const noexcept
        {
            return m_Constants;
        }

        // Increase when the program or constants change, so that translations made from
        // them are redone only when they must be.
        std::uint64_t programGeneration() const noexcept
        {
            return m_ProgramGeneration;
        }

        std::uint64_t constantGeneration() const noexcept
        {
            return m_ConstantGeneration;
        }

    private:
        std::array<std::uint32_t, kelvin::MethodSpace / 4> m_Methods{};
        std::array<Instruction, kelvin::ProgramSlots> m_Program{};
        std::array<Constant, kelvin::ConstantRegisters> m_Constants{};
        std::uint32_t m_ProgramLoad = 0;
        std::uint32_t m_ConstantLoad = 0;
        std::uint64_t m_ProgramGeneration = 0;
        std::uint64_t m_ConstantGeneration = 0;
        bool m_ReportedSubchannel = false;
        bool m_ReportedDraw = false;
    };
}
