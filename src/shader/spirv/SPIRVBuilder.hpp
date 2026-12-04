#pragma once

#include <spirv/unified1/GLSL.std.450.h>
#include <spirv/unified1/spirv.hpp11>

#include <cstdint>
#include <initializer_list>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace blackout::shader
{
    // Builds a SPIR-V module in one pass, with the sections in the order the specification
    // lays them out whatever order they are added in. Types and constants are made once
    // each: asking for the same one again returns the same ID. Structures are the
    // exception, since their decorations tell otherwise equal ones apart.
    class SPIRVBuilder
    {
    public:
        using ID = std::uint32_t;

        // SPIR-V 1.3: Vulkan 1.1 and later take it, and SPIRV-Cross turns it into GLSL.
        static constexpr std::uint32_t DefaultVersion = 0x00010300;

        explicit SPIRVBuilder(std::uint32_t version = DefaultVersion);

        // A new ID, for forward references such as a branch to a block not begun yet.
        ID reserve() noexcept
        {
            return m_Bound++;
        }

        void capability(spv::Capability capability);
        // The GLSL.std.450 instruction set, imported on first use.
        ID glslInstructions();
        void entryPoint(spv::ExecutionModel model, ID function, std::string_view name, std::span<const ID> interface);
        void executionMode(ID function, spv::ExecutionMode mode, std::initializer_list<std::uint32_t> literals = {});
        void name(ID target, std::string_view name);
        void decorate(ID target, spv::Decoration decoration, std::initializer_list<std::uint32_t> literals = {});
        void decorateMember(ID structure, std::uint32_t member, spv::Decoration decoration, std::initializer_list<std::uint32_t> literals = {});

        ID typeVoid();
        ID typeBool();
        ID typeFloat(std::uint32_t width = 32);
        ID typeInt(std::uint32_t width = 32, bool isSigned = true);
        ID typeVector(ID component, std::uint32_t count);
        ID typeMatrix(ID column, std::uint32_t columns);
        ID typeArray(ID element, ID length);
        ID typeStruct(std::span<const ID> members);
        ID typePointer(spv::StorageClass storage, ID type);
        ID typeFunction(ID returnType, std::span<const ID> parameters = {});
        ID typeImage(ID sampledType, spv::Dim dimension, bool depth, bool arrayed, bool multisampled, std::uint32_t sampled, spv::ImageFormat format);
        ID typeSampledImage(ID image);

        ID constantBool(bool value);
        ID constantFloat(float value);
        ID constantInt(std::int32_t value);
        ID constantUInt(std::uint32_t value);
        ID constantComposite(ID type, std::span<const ID> constituents);

        // A variable outside any function, in storage other than Function.
        ID globalVariable(ID pointerType, spv::StorageClass storage);

        // Begins a function, then its first block.
        ID beginFunction(ID returnType, ID functionType, spv::FunctionControlMask control = spv::FunctionControlMask::MaskNone);
        // A Function variable of the open function; placed at the start of its first block
        // as SPIR-V requires, wherever it is asked for.
        ID functionVariable(ID pointerType);
        // Begins a block with a new label, or with label when given one from reserve().
        ID block(ID label = 0);
        void endFunction();

        // An instruction of the open function with a result.
        ID op(spv::Op opcode, ID resultType, std::initializer_list<std::uint32_t> operands);
        ID op(spv::Op opcode, ID resultType, std::span<const std::uint32_t> operands);
        // An instruction of the open function without a result or result type.
        void opVoid(spv::Op opcode, std::initializer_list<std::uint32_t> operands = {});
        ID glsl(ID resultType, GLSLstd450 instruction, std::initializer_list<ID> operands);

        // The module's words, ready for a driver or SPIRV-Cross.
        std::vector<std::uint32_t> finish() const;

    private:
        struct KeyHash
        {
            std::size_t operator()(const std::vector<std::uint32_t>& key) const noexcept;
        };

        // A type or constant, made on first request; the key is its opcode and operands.
        ID unique(spv::Op opcode, std::initializer_list<std::uint32_t> operands, bool hasType = false);
        ID unique(spv::Op opcode, std::span<const std::uint32_t> operands, bool hasType);

        std::uint32_t m_Version;
        ID m_Bound = 1;
        ID m_GLSL = 0;
        std::vector<spv::Capability> m_CapabilityList;
        std::vector<std::uint32_t> m_Imports;
        std::vector<std::uint32_t> m_EntryPoints;
        std::vector<std::uint32_t> m_ExecutionModes;
        std::vector<std::uint32_t> m_Debug;
        std::vector<std::uint32_t> m_Annotations;
        std::vector<std::uint32_t> m_Globals;
        std::vector<std::uint32_t> m_Functions;
        std::unordered_map<std::vector<std::uint32_t>, ID, KeyHash> m_Unique;

        // The open function: its OpFunction and first label, its Function variables, and
        // the rest.
        std::vector<std::uint32_t> m_FunctionHead;
        std::vector<std::uint32_t> m_FunctionVariables;
        std::vector<std::uint32_t> m_FunctionBody;
        bool m_InFunction = false;
    };
}
