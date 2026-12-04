#include "platform/Window.hpp"

#include "Log.hpp"
#include "platform/SDLSession.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <string>

namespace blackout::platform
{
    std::unique_ptr<Window> Window::create(std::string_view title, PixelSize size)
    {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        {
            logLine("platform: no display: {}", SDL_GetError());
            return nullptr;
        }
        const std::uint32_t stopEvent = SDL_RegisterEvents(1);
        const std::string name(title);
        SDL_Window* window = SDL_CreateWindow(name.c_str(), static_cast<int>(size.Width), static_cast<int>(size.Height), SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window || stopEvent == 0)
        {
            logLine("platform: no window: {}", SDL_GetError());
            if (window)
            {
                SDL_DestroyWindow(window);
            }
            quitSubsystem(SDL_INIT_VIDEO);
            return nullptr;
        }
        std::unique_ptr<Window> result(new Window(window, stopEvent));
        result->updatePixelSize();
        return result;
    }

    Window::Window(SDL_Window* window, std::uint32_t stopEvent) noexcept :
        m_Window(window),
        m_StopEvent(stopEvent)
    {
    }

    Window::~Window()
    {
        SDL_DestroyWindow(m_Window);
        quitSubsystem(SDL_INIT_VIDEO);
    }

    std::vector<const char*> Window::vulkanInstanceExtensions() const
    {
        Uint32 count = 0;
        const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
        if (!names)
        {
            return {};
        }
        return { names, names + count };
    }

    VkSurfaceKHR Window::createVulkanSurface(VkInstance instance) const
    {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(m_Window, instance, nullptr, &surface))
        {
            logLine("platform: no Vulkan surface: {}", SDL_GetError());
            return VK_NULL_HANDLE;
        }
        return surface;
    }

    PixelSize Window::pixelSize() const noexcept
    {
        const std::uint64_t packed = m_PixelSize.load(std::memory_order_relaxed);
        return { static_cast<std::uint32_t>(packed >> 32), static_cast<std::uint32_t>(packed) };
    }

    void Window::updatePixelSize() noexcept
    {
        int width = 0;
        int height = 0;
        if ((SDL_GetWindowFlags(m_Window) & SDL_WINDOW_MINIMIZED) == 0)
        {
            SDL_GetWindowSizeInPixels(m_Window, &width, &height);
        }
        m_PixelSize.store(std::uint64_t(static_cast<std::uint32_t>(width)) << 32 | static_cast<std::uint32_t>(height), std::memory_order_relaxed);
    }

    bool Window::run()
    {
        SDL_Event event;
        while (SDL_WaitEvent(&event))
        {
            switch (event.type)
            {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                return true;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_MINIMIZED:
            case SDL_EVENT_WINDOW_RESTORED:
                updatePixelSize();
                break;
            default:
                if (event.type == m_StopEvent)
                {
                    return false;
                }
                break;
            }
        }
        logLine("platform: waiting for events failed: {}", SDL_GetError());
        return false;
    }

    void Window::stop()
    {
        SDL_Event event{};
        event.type = m_StopEvent;
        SDL_PushEvent(&event);
    }
}
