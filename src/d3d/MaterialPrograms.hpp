#pragma once
#include "gpu/shaders.h"
#include <array>
#include <blackout/GuestMaterial.hpp>
#include <memory>

namespace d3d
{
    class MaterialPrograms
    {
    public:
        void bind(unsigned stage, std::uint32_t data);
        static const blackout::GuestMaterial& service();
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
        std::array<std::shared_ptr<const Program>, 4> m_Stages;
    };
}
