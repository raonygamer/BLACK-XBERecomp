#include "MaterialPrograms.hpp"
#include "gpu/texture.h"
#include "kernel/memory.h"
#include <bit>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace d3d
{
    namespace
    {
        std::shared_mutex s_Lock;
        std::unordered_map<std::uint32_t, std::shared_ptr<const MaterialPrograms::Program>> s_Materials;
        thread_local const MaterialPrograms* s_Active{};
        thread_local const gpu::PixelKey* s_Key{};

        class MaterialHooks final : public gpu::ShaderHooks
        {
        public:
            std::string Shadow() const override
            {
                auto helpers = ShaderHooks::Shadow();
                if (s_Active)
                    for (unsigned i = 0; i < 4; ++i)
                        if (const auto* program = s_Active->stage(i))
                            helpers += "\nnamespace material" + std::to_string(i) + " {\n" + program->Source + "\n}\n";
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
                return s_Materials.emplace(descriptor.data, std::move(program)).second;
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
            m_Stages[stage] = found->second;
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
