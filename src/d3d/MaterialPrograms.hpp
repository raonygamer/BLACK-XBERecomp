#pragma once
#include "gpu/shaders.h"
#include <array>
#include <blackout/GuestMaterial.hpp>
#include <memory>

struct ID3D12GraphicsCommandList;

namespace d3d
{
    class MaterialPrograms
    {
    public:
        void bind(unsigned stage, std::uint32_t data);
        static const blackout::GuestMaterial& service();
        static const blackout::GuestMaterialParameters& parametersService();
        void bindParameters(ID3D12GraphicsCommandList& commands, unsigned rootIndex) const;
        static void retire(std::uint32_t texture);
        static void initialize();
        std::uint64_t shaderKey(std::uint64_t key) const;
        std::string shaderSource(const gpu::PixelKey& key) const;

        struct Program
        {
            std::string Source;
            std::uint64_t Hash;
        };

        const Program* stage(unsigned index) const
        {
            return m_Stages[index].get();
        }

    private:
        std::array<blackout::GuestMaterialParameters::Values, 4> m_Parameters{};
        unsigned m_ParameterCount{};
        std::array<std::shared_ptr<const Program>, 4> m_Stages;
    };
}
