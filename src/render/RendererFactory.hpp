#pragma once

#include "render/Renderer.hpp"

#include <memory>

namespace blackout::render
{
    // The best renderer the system supports: Vulkan, or else none, which keeps the title
    // running without drawing. OpenGL comes between them once Blackout has a window.
    std::unique_ptr<Renderer> createRenderer();
}
