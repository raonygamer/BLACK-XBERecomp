#include "render/RendererFactory.hpp"

#include "Log.hpp"
#include "render/null/NullRenderer.hpp"
#include "render/vulkan/VulkanRenderer.hpp"

#include <string>

namespace blackout::render
{
    std::unique_ptr<Renderer> createRenderer(platform::Window* window)
    {
        std::string failure;
        if (auto vulkan = VulkanRenderer::create(window, failure))
        {
            logLine("graphics: Vulkan on {}{}", vulkan->capabilities().DeviceName, vulkan->presents() ? "" : ", offscreen");
            return vulkan;
        }
        logLine("graphics: Vulkan is unavailable: {}", failure);
        logLine("graphics: nothing will be drawn");
        return std::make_unique<NullRenderer>();
    }
}
