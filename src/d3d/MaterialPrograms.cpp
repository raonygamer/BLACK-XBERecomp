#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "MaterialPrograms.hpp"
#include "gpu/texture.h"
#include "kernel/memory.h"
#include <algorithm>
#include <bit>
#include <d3d12.h>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace d3d
{
    namespace
    {
        std::shared_mutex s_Lock;

        struct Material
        {
            std::shared_ptr<const MaterialPrograms::Program> Shader;
            blackout::GuestMaterialParameters::Values Parameters{};
        };

        std::unordered_map<std::uint32_t, Material> s_Materials;
        thread_local const MaterialPrograms* s_Active{};
        thread_local const gpu::PixelKey* s_Key{};

        class MaterialHooks final : public gpu::ShaderHooks
        {
        public:
            std::string Shadow() const override
            {
                auto helpers = ShaderHooks::Shadow();
                bool declared = false;
                if (s_Active)
                    for (unsigned i = 0; i < 4; ++i)
                        if (const auto* program = s_Active->stage(i))
                        {
                            if (!declared)
                            {
                                helpers += "\n#define BLACKOUT_MATERIAL_PARAMETERS 1\ncbuffer MaterialParameters : register(b2) { float4 materialValues[4]; };\n";
                                declared = true;
                            }
                            const auto index = std::to_string(i);
                            helpers += "\nnamespace material" + index + " {\nfloat4 materialParameters() { return materialValues[" + index + "]; }\n" + program->Source + "\n}\n";
                        }
                return helpers;
            }

            std::string Fetched(const gpu::TexInfo&, int index) const override
            {
                if (!s_Active || !s_Active->stage(index) || (s_Key->programmable && ((s_Key->tex_modes >> (index * 5)) & 31) != 1))
                    return {};
                const auto i = std::to_string(index), tc = "tc" + i;
                const bool projected = s_Key->programmable || ((s_Key->proj >> index) & 1);
                return "t" + i + " = material" + i + "::sampleMaterial(tex" + i + ", smp" + i + ", (" + tc + ".xy" + (projected ? " / " + tc + ".w" : "") + ") + texsize[" + i + "].zw);\n";
            }
        };

        bool attach(std::uint32_t texture, const char* source)
        {
            if (texture < mem::kSystemBase || texture - mem::kSystemBase >= mem::kSystemSize || !mem::IsCommitted(texture) || !source || !*source)
                return false;
            gpu::TextureDesc descriptor;
            if (!gpu::Describe(texture, descriptor) || descriptor.data < mem::kSystemBase || descriptor.data - mem::kSystemBase >= mem::kSystemSize)
                return false;
            try
            {
                auto program = std::make_shared<MaterialPrograms::Program>(std::string(source), std::hash<std::string_view>{}(source));
                std::unique_lock lock(s_Lock);
                return s_Materials.emplace(descriptor.data, Material{ std::move(program) }).second;
            }
            catch (...)
            {
                return false;
            }
        }
    }

    const blackout::GuestMaterial& MaterialPrograms::service()
    {
        static constexpr blackout::GuestMaterial s_Service{ attach };
        return s_Service;
    }

    const blackout::GuestMaterialParameters& MaterialPrograms::parametersService()
    {
        static constexpr blackout::GuestMaterialParameters s_Service{ [](std::uint32_t texture, const blackout::GuestMaterialParameters::Values& values)
        {
            if (texture < mem::kSystemBase || texture - mem::kSystemBase >= mem::kSystemSize || !mem::IsCommitted(texture))
                return false;
            gpu::TextureDesc descriptor;
            if (!gpu::Describe(texture, descriptor))
                return false;
            std::unique_lock lock(s_Lock);
            auto found = s_Materials.find(descriptor.data);
            if (found == s_Materials.end())
                return false;
            found->second.Parameters = values;
            return true;
        } };
        return s_Service;
    }

    void MaterialPrograms::initialize()
    {
        static const MaterialHooks s_Hooks;
        gpu::g_shader_hooks = &s_Hooks;
    }

    void MaterialPrograms::retire(std::uint32_t texture)
    {
        gpu::TextureDesc descriptor;
        if (!gpu::Describe(texture, descriptor))
            return;
        std::unique_lock lock(s_Lock);
        s_Materials.erase(descriptor.data);
    }

    void MaterialPrograms::bind(unsigned stage, std::uint32_t data)
    {
        if (data < mem::kSystemBase || data - mem::kSystemBase >= mem::kSystemSize)
            return;
        std::shared_lock lock(s_Lock);
        if (auto found = s_Materials.find(data); found != s_Materials.end())
        {
            m_Stages[stage] = found->second.Shader;
            m_Parameters[stage] = found->second.Parameters;
            m_ParameterCount = std::max(m_ParameterCount, stage + 1);
        }
    }

    void MaterialPrograms::bindParameters(ID3D12GraphicsCommandList& commands, unsigned rootIndex) const
    {
        if (m_ParameterCount)
            commands.SetGraphicsRoot32BitConstants(rootIndex, 4 * m_ParameterCount, m_Parameters.data(), 0);
    }

    std::uint64_t MaterialPrograms::shaderKey(std::uint64_t key) const
    {
        for (unsigned i = 0; i < 4; ++i)
            if (auto* p = stage(i))
                key = (std::rotl(key, 17) ^ p->Hash ^ (i + 1)) * 0x9e3779b185ebca87ull;
        return key;
    }

    std::string MaterialPrograms::shaderSource(const gpu::PixelKey& key) const
    {
        struct Scope
        {
            ~Scope()
            {
                s_Active = nullptr;
                s_Key = nullptr;
            }
        } scope;

        s_Active = this;
        s_Key = &key;
        return gpu::PixelHlsl(key);
    }
}
