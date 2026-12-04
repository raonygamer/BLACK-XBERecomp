#include "shader/spirv/SPIRVBuilder.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstring>

namespace blackout::shader
{
    namespace
    {
        constexpr std::uint32_t s_Generator = 0;

        void emit(std::vector<std::uint32_t>& section, spv::Op opcode, std::span<const std::uint32_t> operands)
        {
            const auto words = static_cast<std::uint32_t>(operands.size() + 1);
            section.push_back(words << 16 | static_cast<std::uint32_t>(opcode));
            section.insert(section.end(), operands.begin(), operands.end());
        }

        void emit(std::vector<std::uint32_t>& section, spv::Op opcode, std::initializer_list<std::uint32_t> operands)
        {
            emit(section, opcode, std::span<const std::uint32_t>(operands.begin(), operands.size()));
        }

        // A literal string: UTF-8, zero terminated, padded to whole words.
        void appendString(std::vector<std::uint32_t>& words, std::string_view text)
        {
            const std::size_t count = text.size() / 4 + 1;
            const std::size_t first = words.size();
            words.resize(first + count, 0);
            std::memcpy(words.data() + first, text.data(), text.size());
        }

        template <typename Enum>
        constexpr std::uint32_t word(Enum value) noexcept
        {
            return static_cast<std::uint32_t>(value);
        }
    }

    std::size_t SPIRVBuilder::KeyHash::operator()(const std::vector<std::uint32_t>& key) const noexcept
    {
        std::size_t hash = 0xCBF29CE484222325ull;
        for (const std::uint32_t value : key)
        {
            hash = (hash ^ value) * 0x100000001B3ull;
        }
        return hash;
    }

    SPIRVBuilder::SPIRVBuilder(std::uint32_t version) :
        m_Version(version)
    {
    }

    void SPIRVBuilder::capability(spv::Capability capability)
    {
        if (std::ranges::find(m_CapabilityList, capability) == m_CapabilityList.end())
        {
            m_CapabilityList.push_back(capability);
        }
    }

    SPIRVBuilder::ID SPIRVBuilder::glslInstructions()
    {
        if (!m_GLSL)
        {
            m_GLSL = reserve();
            std::vector<std::uint32_t> operands{ m_GLSL };
            appendString(operands, "GLSL.std.450");
            emit(m_Imports, spv::Op::OpExtInstImport, operands);
        }
        return m_GLSL;
    }

    void SPIRVBuilder::entryPoint(spv::ExecutionModel model, ID function, std::string_view name, std::span<const ID> interface)
    {
        std::vector<std::uint32_t> operands{ word(model), function };
        appendString(operands, name);
        operands.insert(operands.end(), interface.begin(), interface.end());
        emit(m_EntryPoints, spv::Op::OpEntryPoint, operands);
    }

    void SPIRVBuilder::executionMode(ID function, spv::ExecutionMode mode, std::initializer_list<std::uint32_t> literals)
    {
        std::vector<std::uint32_t> operands{ function, word(mode) };
        operands.insert(operands.end(), literals);
        emit(m_ExecutionModes, spv::Op::OpExecutionMode, operands);
    }

    void SPIRVBuilder::name(ID target, std::string_view name)
    {
        std::vector<std::uint32_t> operands{ target };
        appendString(operands, name);
        emit(m_Debug, spv::Op::OpName, operands);
    }

    void SPIRVBuilder::decorate(ID target, spv::Decoration decoration, std::initializer_list<std::uint32_t> literals)
    {
        std::vector<std::uint32_t> operands{ target, word(decoration) };
        operands.insert(operands.end(), literals);
        emit(m_Annotations, spv::Op::OpDecorate, operands);
    }

    void SPIRVBuilder::decorateMember(ID structure, std::uint32_t member, spv::Decoration decoration, std::initializer_list<std::uint32_t> literals)
    {
        std::vector<std::uint32_t> operands{ structure, member, word(decoration) };
        operands.insert(operands.end(), literals);
        emit(m_Annotations, spv::Op::OpMemberDecorate, operands);
    }

    SPIRVBuilder::ID SPIRVBuilder::unique(spv::Op opcode, std::initializer_list<std::uint32_t> operands, bool hasType)
    {
        return unique(opcode, std::span<const std::uint32_t>(operands.begin(), operands.size()), hasType);
    }

    SPIRVBuilder::ID SPIRVBuilder::unique(spv::Op opcode, std::span<const std::uint32_t> operands, bool hasType)
    {
        std::vector<std::uint32_t> key;
        key.reserve(operands.size() + 1);
        key.push_back(word(opcode));
        key.insert(key.end(), operands.begin(), operands.end());
        if (const auto it = m_Unique.find(key); it != m_Unique.end())
        {
            return it->second;
        }
        const ID id = reserve();
        // The result ID follows the result type where there is one.
        std::vector<std::uint32_t> instruction;
        instruction.reserve(operands.size() + 1);
        if (hasType)
        {
            instruction.push_back(operands[0]);
            instruction.push_back(id);
            instruction.insert(instruction.end(), operands.begin() + 1, operands.end());
        }
        else
        {
            instruction.push_back(id);
            instruction.insert(instruction.end(), operands.begin(), operands.end());
        }
        emit(m_Globals, opcode, instruction);
        m_Unique.emplace(std::move(key), id);
        return id;
    }

    SPIRVBuilder::ID SPIRVBuilder::typeVoid()
    {
        return unique(spv::Op::OpTypeVoid, {});
    }

    SPIRVBuilder::ID SPIRVBuilder::typeBool()
    {
        return unique(spv::Op::OpTypeBool, {});
    }

    SPIRVBuilder::ID SPIRVBuilder::typeFloat(std::uint32_t width)
    {
        return unique(spv::Op::OpTypeFloat, { width });
    }

    SPIRVBuilder::ID SPIRVBuilder::typeInt(std::uint32_t width, bool isSigned)
    {
        return unique(spv::Op::OpTypeInt, { width, isSigned ? 1u : 0u });
    }

    SPIRVBuilder::ID SPIRVBuilder::typeVector(ID component, std::uint32_t count)
    {
        return unique(spv::Op::OpTypeVector, { component, count });
    }

    SPIRVBuilder::ID SPIRVBuilder::typeMatrix(ID column, std::uint32_t columns)
    {
        return unique(spv::Op::OpTypeMatrix, { column, columns });
    }

    SPIRVBuilder::ID SPIRVBuilder::typeArray(ID element, ID length)
    {
        return unique(spv::Op::OpTypeArray, { element, length });
    }

    SPIRVBuilder::ID SPIRVBuilder::typeStruct(std::span<const ID> members)
    {
        const ID id = reserve();
        std::vector<std::uint32_t> operands{ id };
        operands.insert(operands.end(), members.begin(), members.end());
        emit(m_Globals, spv::Op::OpTypeStruct, operands);
        return id;
    }

    SPIRVBuilder::ID SPIRVBuilder::typePointer(spv::StorageClass storage, ID type)
    {
        return unique(spv::Op::OpTypePointer, { word(storage), type });
    }

    SPIRVBuilder::ID SPIRVBuilder::typeFunction(ID returnType, std::span<const ID> parameters)
    {
        std::vector<std::uint32_t> operands{ returnType };
        operands.insert(operands.end(), parameters.begin(), parameters.end());
        return unique(spv::Op::OpTypeFunction, operands, false);
    }

    SPIRVBuilder::ID SPIRVBuilder::typeImage(ID sampledType, spv::Dim dimension, bool depth, bool arrayed, bool multisampled, std::uint32_t sampled, spv::ImageFormat format)
    {
        return unique(spv::Op::OpTypeImage, { sampledType, word(dimension), depth ? 1u : 0u, arrayed ? 1u : 0u, multisampled ? 1u : 0u, sampled, word(format) });
    }

    SPIRVBuilder::ID SPIRVBuilder::typeSampledImage(ID image)
    {
        return unique(spv::Op::OpTypeSampledImage, { image });
    }

    SPIRVBuilder::ID SPIRVBuilder::constantBool(bool value)
    {
        return unique(value ? spv::Op::OpConstantTrue : spv::Op::OpConstantFalse, { typeBool() }, true);
    }

    SPIRVBuilder::ID SPIRVBuilder::constantFloat(float value)
    {
        return unique(spv::Op::OpConstant, { typeFloat(), std::bit_cast<std::uint32_t>(value) }, true);
    }

    SPIRVBuilder::ID SPIRVBuilder::constantInt(std::int32_t value)
    {
        return unique(spv::Op::OpConstant, { typeInt(32, true), static_cast<std::uint32_t>(value) }, true);
    }

    SPIRVBuilder::ID SPIRVBuilder::constantUInt(std::uint32_t value)
    {
        return unique(spv::Op::OpConstant, { typeInt(32, false), value }, true);
    }

    SPIRVBuilder::ID SPIRVBuilder::constantComposite(ID type, std::span<const ID> constituents)
    {
        std::vector<std::uint32_t> operands{ type };
        operands.insert(operands.end(), constituents.begin(), constituents.end());
        return unique(spv::Op::OpConstantComposite, operands, true);
    }

    SPIRVBuilder::ID SPIRVBuilder::globalVariable(ID pointerType, spv::StorageClass storage)
    {
        assert(storage != spv::StorageClass::Function);
        const ID id = reserve();
        emit(m_Globals, spv::Op::OpVariable, { pointerType, id, word(storage) });
        return id;
    }

    SPIRVBuilder::ID SPIRVBuilder::beginFunction(ID returnType, ID functionType, spv::FunctionControlMask control)
    {
        assert(!m_InFunction);
        m_InFunction = true;
        const ID id = reserve();
        emit(m_FunctionHead, spv::Op::OpFunction, { returnType, id, word(control), functionType });
        emit(m_FunctionHead, spv::Op::OpLabel, { reserve() });
        return id;
    }

    SPIRVBuilder::ID SPIRVBuilder::functionVariable(ID pointerType)
    {
        assert(m_InFunction);
        const ID id = reserve();
        emit(m_FunctionVariables, spv::Op::OpVariable, { pointerType, id, word(spv::StorageClass::Function) });
        return id;
    }

    SPIRVBuilder::ID SPIRVBuilder::block(ID label)
    {
        assert(m_InFunction);
        const ID id = label ? label : reserve();
        emit(m_FunctionBody, spv::Op::OpLabel, { id });
        return id;
    }

    void SPIRVBuilder::endFunction()
    {
        assert(m_InFunction);
        m_Functions.insert(m_Functions.end(), m_FunctionHead.begin(), m_FunctionHead.end());
        m_Functions.insert(m_Functions.end(), m_FunctionVariables.begin(), m_FunctionVariables.end());
        m_Functions.insert(m_Functions.end(), m_FunctionBody.begin(), m_FunctionBody.end());
        emit(m_Functions, spv::Op::OpFunctionEnd, {});
        m_FunctionHead.clear();
        m_FunctionVariables.clear();
        m_FunctionBody.clear();
        m_InFunction = false;
    }

    SPIRVBuilder::ID SPIRVBuilder::op(spv::Op opcode, ID resultType, std::initializer_list<std::uint32_t> operands)
    {
        return op(opcode, resultType, std::span<const std::uint32_t>(operands.begin(), operands.size()));
    }

    SPIRVBuilder::ID SPIRVBuilder::op(spv::Op opcode, ID resultType, std::span<const std::uint32_t> operands)
    {
        assert(m_InFunction);
        const ID id = reserve();
        const auto words = static_cast<std::uint32_t>(operands.size() + 3);
        m_FunctionBody.push_back(words << 16 | word(opcode));
        m_FunctionBody.push_back(resultType);
        m_FunctionBody.push_back(id);
        m_FunctionBody.insert(m_FunctionBody.end(), operands.begin(), operands.end());
        return id;
    }

    void SPIRVBuilder::opVoid(spv::Op opcode, std::initializer_list<std::uint32_t> operands)
    {
        assert(m_InFunction);
        emit(m_FunctionBody, opcode, operands);
    }

    SPIRVBuilder::ID SPIRVBuilder::glsl(ID resultType, GLSLstd450 instruction, std::initializer_list<ID> operands)
    {
        std::vector<std::uint32_t> words{ glslInstructions(), static_cast<std::uint32_t>(instruction) };
        words.insert(words.end(), operands);
        return op(spv::Op::OpExtInst, resultType, words);
    }

    std::vector<std::uint32_t> SPIRVBuilder::finish() const
    {
        assert(!m_InFunction);
        std::vector<std::uint32_t> module{ spv::MagicNumber, m_Version, s_Generator, m_Bound, 0 };
        for (const spv::Capability capability : m_CapabilityList)
        {
            emit(module, spv::Op::OpCapability, { word(capability) });
        }
        module.insert(module.end(), m_Imports.begin(), m_Imports.end());
        emit(module, spv::Op::OpMemoryModel, { word(spv::AddressingModel::Logical), word(spv::MemoryModel::GLSL450) });
        for (const auto* section : { &m_EntryPoints, &m_ExecutionModes, &m_Debug, &m_Annotations, &m_Globals, &m_Functions })
        {
            module.insert(module.end(), section->begin(), section->end());
        }
        return module;
    }
}
