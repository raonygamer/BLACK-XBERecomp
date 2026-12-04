#include "render/RendererFactory.hpp"

#include "Log.hpp"
#include "render/null/NullRenderer.hpp"
#include "render/vulkan/VulkanRenderer.hpp"

#include <string>

namespace blackout::render
{
    std::unique_ptr<Renderer> createRenderer()
    {
        std::string failure;
        if (auto vulkan = VulkanRenderer::create(failure))
        {
            logLine("graphics: Vulkan on {}", vulkan->capabilities().DeviceName);
            return vulkan;
        }
        logLine("graphics: Vulkan is unavailable: {}", failure);
        // The OpenGL backend comes with presentation, which it needs a window for.
        logLine("graphics: nothing will be drawn");
        return std::make_unique<NullRenderer>();
    }
}
