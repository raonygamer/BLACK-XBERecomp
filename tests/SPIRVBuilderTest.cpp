#include "Check.hpp"

#include "shader/spirv/SPIRVBuilder.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

namespace blackout::tests
{
    namespace
    {
        using shader::SPIRVBuilder;
        using ID = SPIRVBuilder::ID;

        // Checks a module with spirv-val where the build found one.
        bool valid(const std::vector<std::uint32_t>& module, std::string_view name)
        {
#ifdef BLACKOUT_SPIRV_VAL
            const std::filesystem::path path = std::filesystem::temp_directory_path() / std::format("blackout-test-{}.spv", name);
            {
                std::ofstream file(path, std::ios::binary);
                file.write(reinterpret_cast<const char*>(module.data()), static_cast<std::streamsize>(module.size() * 4));
            }
            const std::string command = std::format("\"{}\" --target-env vulkan1.1 \"{}\"", BLACKOUT_SPIRV_VAL, path.string());
            const bool passed = std::system(command.c_str()) == 0;
            std::filesystem::remove(path);
            return passed;
#else
            static_cast<void>(name);
            return module.size() > 5 && module[0] == spv::MagicNumber;
#endif
        }

        // A vertex shader that scales its position by a constant and passes its color on.
        std::vector<std::uint32_t> vertexShader()
        {
            SPIRVBuilder builder;
            builder.capability(spv::Capability::Shader);
            const ID floatType = builder.typeFloat();
            const ID vec4 = builder.typeVector(floatType, 4);
            const ID inputVec4 = builder.typePointer(spv::StorageClass::Input, vec4);
            const ID outputVec4 = builder.typePointer(spv::StorageClass::Output, vec4);

            const ID position = builder.globalVariable(inputVec4, spv::StorageClass::Input);
            const ID color = builder.globalVariable(inputVec4, spv::StorageClass::Input);
            const ID outPosition = builder.globalVariable(outputVec4, spv::StorageClass::Output);
            const ID outColor = builder.globalVariable(outputVec4, spv::StorageClass::Output);
            builder.decorate(position, spv::Decoration::Location, { 0 });
            builder.decorate(color, spv::Decoration::Location, { 1 });
            builder.decorate(outPosition, spv::Decoration::BuiltIn, { static_cast<std::uint32_t>(spv::BuiltIn::Position) });
            builder.decorate(outColor, spv::Decoration::Location, { 0 });
            builder.name(position, "position");

            const ID voidType = builder.typeVoid();
            const ID main = builder.beginFunction(voidType, builder.typeFunction(voidType));
            const ID scratch = builder.functionVariable(builder.typePointer(spv::StorageClass::Function, vec4));
            const ID loaded = builder.op(spv::Op::OpLoad, vec4, { position });
            const ID half = builder.constantFloat(0.5f);
            const std::array<ID, 4> halves = { half, half, half, builder.constantFloat(1.0f) };
            const ID scale = builder.constantComposite(vec4, halves);
            const ID scaled = builder.op(spv::Op::OpFMul, vec4, { loaded, scale });
            builder.opVoid(spv::Op::OpStore, { scratch, scaled });
            const ID clamped = builder.glsl(vec4, GLSLstd450FClamp, { builder.op(spv::Op::OpLoad, vec4, { scratch }), builder.constantComposite(vec4, std::array{ builder.constantFloat(-1.0f), builder.constantFloat(-1.0f), builder.constantFloat(-1.0f), builder.constantFloat(-1.0f) }), builder.constantComposite(vec4, std::array{ builder.constantFloat(1.0f), builder.constantFloat(1.0f), builder.constantFloat(1.0f), builder.constantFloat(1.0f) }) });
            builder.opVoid(spv::Op::OpStore, { outPosition, clamped });
            builder.opVoid(spv::Op::OpStore, { outColor, builder.op(spv::Op::OpLoad, vec4, { color }) });
            builder.opVoid(spv::Op::OpReturn);
            builder.endFunction();
            const std::array<ID, 4> interface = { position, color, outPosition, outColor };
            builder.entryPoint(spv::ExecutionModel::Vertex, main, "main", interface);
            return builder.finish();
        }

        // A fragment shader with a branch, writing its input color or black.
        std::vector<std::uint32_t> fragmentShader()
        {
            SPIRVBuilder builder;
            builder.capability(spv::Capability::Shader);
            const ID floatType = builder.typeFloat();
            const ID vec4 = builder.typeVector(floatType, 4);
            const ID color = builder.globalVariable(builder.typePointer(spv::StorageClass::Input, vec4), spv::StorageClass::Input);
            const ID target = builder.globalVariable(builder.typePointer(spv::StorageClass::Output, vec4), spv::StorageClass::Output);
            builder.decorate(color, spv::Decoration::Location, { 0 });
            builder.decorate(target, spv::Decoration::Location, { 0 });

            const ID voidType = builder.typeVoid();
            const ID main = builder.beginFunction(voidType, builder.typeFunction(voidType));
            const ID loaded = builder.op(spv::Op::OpLoad, vec4, { color });
            const ID alpha = builder.op(spv::Op::OpCompositeExtract, floatType, { loaded, 3 });
            const ID visible = builder.op(spv::Op::OpFOrdGreaterThan, builder.typeBool(), { alpha, builder.constantFloat(0.0f) });
            const ID write = builder.reserve();
            const ID black = builder.reserve();
            const ID merge = builder.reserve();
            builder.opVoid(spv::Op::OpSelectionMerge, { merge, 0 });
            builder.opVoid(spv::Op::OpBranchConditional, { visible, write, black });
            builder.block(write);
            builder.opVoid(spv::Op::OpStore, { target, loaded });
            builder.opVoid(spv::Op::OpBranch, { merge });
            builder.block(black);
            const ID zero = builder.constantFloat(0.0f);
            builder.opVoid(spv::Op::OpStore, { target, builder.constantComposite(vec4, std::array{ zero, zero, zero, zero }) });
            builder.opVoid(spv::Op::OpBranch, { merge });
            builder.block(merge);
            builder.opVoid(spv::Op::OpReturn);
            builder.endFunction();
            const std::array<ID, 2> interface = { color, target };
            builder.entryPoint(spv::ExecutionModel::Fragment, main, "main", interface);
            builder.executionMode(main, spv::ExecutionMode::OriginUpperLeft);
            return builder.finish();
        }

        const TestCase s_Shaders("The SPIR-V builder makes valid vertex and fragment shaders", []
        {
            BLACKOUT_CHECK(valid(vertexShader(), "vertex"));
            BLACKOUT_CHECK(valid(fragmentShader(), "fragment"));
        });

        const TestCase s_Unique("Types and constants are made once each", []
        {
            SPIRVBuilder builder;
            const ID floatType = builder.typeFloat();
            BLACKOUT_CHECK(builder.typeFloat() == floatType);
            BLACKOUT_CHECK(builder.typeVector(floatType, 4) == builder.typeVector(floatType, 4));
            BLACKOUT_CHECK(builder.typeVector(floatType, 4) != builder.typeVector(floatType, 3));
            BLACKOUT_CHECK(builder.constantFloat(1.0f) == builder.constantFloat(1.0f));
            BLACKOUT_CHECK(builder.constantFloat(1.0f) != builder.constantUInt(0x3F800000));
            BLACKOUT_CHECK(builder.typeInt(32, true) != builder.typeInt(32, false));
            const std::array<ID, 1> members = { floatType };
            BLACKOUT_CHECK(builder.typeStruct(members) != builder.typeStruct(members));
        });
    }
}
