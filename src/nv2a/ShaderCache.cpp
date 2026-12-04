#include "nv2a/ShaderCache.hpp"

#include "Log.hpp"

namespace blackout::nv2a
{
    ShaderCache::ShaderCache(render::Renderer& renderer) :
        m_Renderer(renderer)
    {
    }

    ShaderCache::~ShaderCache()
    {
        for (const auto& [key, shader] : m_Vertex)
        {
            m_Renderer.destroyShader(shader);
        }
        for (const auto& [key, shader] : m_Fragment)
        {
            m_Renderer.destroyShader(shader);
        }
    }

    render::ShaderHandle ShaderCache::vertexShader(const shader::nv2a::VertexShaderKey& key)
    {
        if (const auto it = m_Vertex.find(key); it != m_Vertex.end())
        {
            return it->second;
        }
        // Failures are kept too, so that they are not retried at every draw.
        const render::ShaderHandle shader = m_Renderer.createShader(render::ShaderStage::Vertex, shader::nv2a::translateVertexShader(key));
        if (!shader)
        {
            logLine("nv2a: a vertex shader of {} instructions could not be made", key.Instructions.size());
        }
        m_Vertex.emplace(key, shader);
        return shader;
    }

    render::ShaderHandle ShaderCache::fragmentShader(const shader::nv2a::FragmentShaderKey& key)
    {
        if (const auto it = m_Fragment.find(key); it != m_Fragment.end())
        {
            return it->second;
        }
        const render::ShaderHandle shader = m_Renderer.createShader(render::ShaderStage::Fragment, shader::nv2a::translateFragmentShader(key));
        if (!shader)
        {
            logLine("nv2a: a fragment shader of {} combiner stages could not be made", key.CombinerControl & 0xFF);
        }
        m_Fragment.emplace(key, shader);
        return shader;
    }
}
