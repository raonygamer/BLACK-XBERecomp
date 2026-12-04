#pragma once

#include "render/Renderer.hpp"
#include "shader/nv2a/FragmentShaderTranslator.hpp"
#include "shader/nv2a/VertexShaderTranslator.hpp"

#include <unordered_map>

namespace blackout::nv2a
{
    // The renderer's shaders for the NV2A state draws used, translated when a draw first
    // needs one and kept, keyed on what changes their code.
    class ShaderCache
    {
    public:
        explicit ShaderCache(render::Renderer& renderer);
        ~ShaderCache();
        ShaderCache(const ShaderCache&) = delete;
        ShaderCache& operator=(const ShaderCache&) = delete;

        render::ShaderHandle vertexShader(const shader::nv2a::VertexShaderKey& key);
        render::ShaderHandle fragmentShader(const shader::nv2a::FragmentShaderKey& key);

    private:
        render::Renderer& m_Renderer;
        std::unordered_map<shader::nv2a::VertexShaderKey, render::ShaderHandle, shader::nv2a::VertexShaderKeyHash> m_Vertex;
        std::unordered_map<shader::nv2a::FragmentShaderKey, render::ShaderHandle, shader::nv2a::FragmentShaderKeyHash> m_Fragment;
    };
}
