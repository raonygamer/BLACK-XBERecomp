#include "nv2a/Kelvin.hpp"

#include "Log.hpp"

#include <bit>

namespace blackout::nv2a
{
    namespace
    {
        // The XDK binds the 3D class to subchannel 0.
        constexpr std::uint32_t s_KelvinSubchannel = 0;

        bool inRange(std::uint32_t method, std::uint32_t first, std::uint32_t words) noexcept
        {
            return method >= first && method < first + words * 4;
        }
    }

    void Kelvin::method(std::uint32_t subchannel, std::uint32_t method, std::uint32_t value)
    {
        if (subchannel != s_KelvinSubchannel)
        {
            if (!m_ReportedSubchannel)
            {
                logLine("nv2a: methods of subchannel {} are ignored (method {:#06x})", subchannel, method);
                m_ReportedSubchannel = true;
            }
            return;
        }
        m_Methods[method / 4] = value;
        if (inRange(method, kelvin::SetTransformProgram, kelvin::SetTransformProgramWords))
        {
            const std::uint32_t word = (method - kelvin::SetTransformProgram) / 4 % 4;
            if (m_ProgramLoad < kelvin::ProgramSlots)
            {
                m_Program[m_ProgramLoad][word] = value;
            }
            if (word == 3)
            {
                m_ProgramLoad++;
                m_ProgramGeneration++;
            }
        }
        else if (inRange(method, kelvin::SetTransformConstant, kelvin::SetTransformConstantWords))
        {
            const std::uint32_t word = (method - kelvin::SetTransformConstant) / 4 % 4;
            if (m_ConstantLoad < kelvin::ConstantRegisters)
            {
                m_Constants[m_ConstantLoad][word] = std::bit_cast<float>(value);
            }
            if (word == 3)
            {
                m_ConstantLoad++;
                m_ConstantGeneration++;
            }
        }
        else if (method == kelvin::SetTransformProgramLoad)
        {
            m_ProgramLoad = value;
        }
        else if (method == kelvin::SetTransformConstantLoad)
        {
            m_ConstantLoad = value;
        }
        else if (method == kelvin::SetBeginEnd && value != 0 && !m_ReportedDraw)
        {
            logLine("nv2a: a draw written as methods is not translated yet");
            m_ReportedDraw = true;
        }
    }
}
