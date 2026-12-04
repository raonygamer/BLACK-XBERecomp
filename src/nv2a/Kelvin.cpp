#include "nv2a/Kelvin.hpp"

#include <bit>

namespace blackout::nv2a
{
    namespace
    {
        bool inRange(std::uint32_t method, std::uint32_t first, std::uint32_t words) noexcept
        {
            return method >= first && method < first + words * 4;
        }

        float signedShort(std::uint32_t bits) noexcept
        {
            return static_cast<float>(static_cast<std::int16_t>(bits & 0xFFFF));
        }
    }

    Kelvin::Kelvin()
    {
        // Attributes without a value read as (0, 0, 0, 1).
        for (Vector& attribute : m_InlineAttributes)
        {
            attribute = { 0.0f, 0.0f, 0.0f, 1.0f };
        }
    }

    float Kelvin::floatValue(std::uint32_t method) const noexcept
    {
        return std::bit_cast<float>(value(method));
    }

    void Kelvin::storeConstant(std::uint32_t row, std::uint32_t component, std::uint32_t value)
    {
        if (row < kelvin::ConstantRegisters)
        {
            m_Constants[row][component] = std::bit_cast<float>(value);
            m_VertexUniformGeneration++;
        }
    }

    void Kelvin::storeMatrix(std::uint32_t method, std::uint32_t base, std::uint32_t firstRow, std::uint32_t rowsApart)
    {
        // Matrices of 16 floats, each row a constant register.
        const std::uint32_t word = (method - base) / 4;
        const std::uint32_t matrix = word / 16;
        const std::uint32_t entry = word % 16;
        storeConstant(firstRow + matrix * rowsApart + entry / 4, entry % 4, value(method));
    }

    void Kelvin::setAttribute(std::uint32_t attribute, std::uint32_t component, float value)
    {
        m_InlineAttributes[attribute][component] = value;
        m_VertexUniformGeneration++;
    }

    Kelvin::Effect Kelvin::store(std::uint32_t method, std::uint32_t value)
    {
        method &= kelvin::MethodSpace - 4;
        m_Methods[method / 4] = value;
        using namespace kelvin;
        if (inRange(method, SetTransformProgram, SetTransformProgramWords))
        {
            const std::uint32_t word = (method - SetTransformProgram) / 4 % 4;
            if (m_ProgramLoad < ProgramSlots)
            {
                m_Program[m_ProgramLoad][word] = value;
            }
            m_ProgramLoad += word == 3;
        }
        else if (inRange(method, SetTransformConstant, SetTransformConstantWords))
        {
            const std::uint32_t word = (method - SetTransformConstant) / 4 % 4;
            storeConstant(m_ConstantLoad, word, value);
            m_ConstantLoad += word == 3;
        }
        else if (method == SetTransformProgramLoad)
        {
            m_ProgramLoad = value;
        }
        else if (method == SetTransformConstantLoad)
        {
            m_ConstantLoad = value;
        }
        else if (inRange(method, SetCompositeMatrix, 16))
        {
            storeMatrix(method, SetCompositeMatrix, CompositeMatrixRow, 8);
        }
        else if (inRange(method, SetProjectionMatrix, 16))
        {
            storeMatrix(method, SetProjectionMatrix, ProjectionMatrixRow, 8);
        }
        else if (inRange(method, SetModelViewMatrix, 64))
        {
            storeMatrix(method, SetModelViewMatrix, ModelViewMatrixRow, 8);
        }
        else if (inRange(method, SetInverseModelViewMatrix, 64))
        {
            storeMatrix(method, SetInverseModelViewMatrix, InverseModelViewMatrixRow, 8);
        }
        else if (inRange(method, SetTextureMatrix, 64))
        {
            storeMatrix(method, SetTextureMatrix, TextureMatrixRow, 8);
        }
        else if (inRange(method, SetFogPlane, 4))
        {
            storeConstant(FogPlaneRow, (method - SetFogPlane) / 4, value);
        }
        else if (inRange(method, SetViewportScale, 4))
        {
            storeConstant(ViewportScaleRow, (method - SetViewportScale) / 4, value);
        }
        else if (inRange(method, SetViewportOffset, 4))
        {
            storeConstant(ViewportOffsetRow, (method - SetViewportOffset) / 4, value);
        }
        else if (inRange(method, SetFogParams, 3))
        {
            m_VertexUniformGeneration++;
        }
        else if (inRange(method, SetVertexData2F, 32))
        {
            const std::uint32_t word = (method - SetVertexData2F) / 4;
            setAttribute(word / 2, word % 2, std::bit_cast<float>(value));
            if (word % 2 == 1)
            {
                setAttribute(word / 2, 2, 0.0f);
                setAttribute(word / 2, 3, 1.0f);
                return word / 2 == PositionAttribute ? Effect::Vertex : Effect::None;
            }
        }
        else if (inRange(method, SetVertexData2S, 16))
        {
            const std::uint32_t attribute = (method - SetVertexData2S) / 4;
            m_InlineAttributes[attribute] = { signedShort(value), signedShort(value >> 16), 0.0f, 1.0f };
            m_VertexUniformGeneration++;
            return attribute == PositionAttribute ? Effect::Vertex : Effect::None;
        }
        else if (inRange(method, SetVertexData4UB, 16))
        {
            const std::uint32_t attribute = (method - SetVertexData4UB) / 4;
            for (std::uint32_t i = 0; i < 4; i++)
            {
                m_InlineAttributes[attribute][i] = static_cast<float>(value >> (i * 8) & 0xFF) / 255.0f;
            }
            m_VertexUniformGeneration++;
            return attribute == PositionAttribute ? Effect::Vertex : Effect::None;
        }
        else if (inRange(method, SetVertexData4S, 32))
        {
            const std::uint32_t word = (method - SetVertexData4S) / 4;
            setAttribute(word / 2, word % 2 * 2, signedShort(value));
            setAttribute(word / 2, word % 2 * 2 + 1, signedShort(value >> 16));
            return word % 2 == 1 && word / 2 == PositionAttribute ? Effect::Vertex : Effect::None;
        }
        else if (inRange(method, SetVertexData4F, 64))
        {
            const std::uint32_t word = (method - SetVertexData4F) / 4;
            setAttribute(word / 4, word % 4, std::bit_cast<float>(value));
            return word % 4 == 3 && word / 4 == PositionAttribute ? Effect::Vertex : Effect::None;
        }
        else if (inRange(method, SetVertex3F, 3))
        {
            const std::uint32_t component = (method - SetVertex3F) / 4;
            setAttribute(PositionAttribute, component, std::bit_cast<float>(value));
            if (component == 2)
            {
                setAttribute(PositionAttribute, 3, 1.0f);
                return Effect::Vertex;
            }
        }
        else if (inRange(method, SetVertex4F, 4))
        {
            const std::uint32_t component = (method - SetVertex4F) / 4;
            setAttribute(PositionAttribute, component, std::bit_cast<float>(value));
            return component == 3 ? Effect::Vertex : Effect::None;
        }
        else if (method == SetDiffuseColor4UB)
        {
            // Stored as D3DCOLOR: blue in the low byte.
            m_InlineAttributes[DiffuseAttribute] = {
                static_cast<float>(value >> 16 & 0xFF) / 255.0f,
                static_cast<float>(value >> 8 & 0xFF) / 255.0f,
                static_cast<float>(value & 0xFF) / 255.0f,
                static_cast<float>(value >> 24) / 255.0f,
            };
            m_VertexUniformGeneration++;
        }
        return Effect::None;
    }
}
