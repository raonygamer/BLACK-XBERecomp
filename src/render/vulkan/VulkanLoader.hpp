#pragma once

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <memory>

// The Vulkan functions Blackout calls, loaded from the system's Vulkan loader at run time,
// so that Blackout starts without one and falls back to another backend.
#define BLACKOUT_VULKAN_GLOBAL_FUNCTIONS(X) \
    X(vkCreateInstance)                     \
    X(vkEnumerateInstanceVersion)           \
    X(vkEnumerateInstanceLayerProperties)   \
    X(vkEnumerateInstanceExtensionProperties)

#define BLACKOUT_VULKAN_INSTANCE_FUNCTIONS(X)   \
    X(vkDestroyInstance)                        \
    X(vkEnumeratePhysicalDevices)               \
    X(vkGetPhysicalDeviceProperties)            \
    X(vkGetPhysicalDeviceFeatures2)             \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceMemoryProperties)      \
    X(vkEnumerateDeviceExtensionProperties)     \
    X(vkCreateDevice)                           \
    X(vkGetDeviceProcAddr)

// Present only with VK_EXT_debug_utils, which validation runs enable.
#define BLACKOUT_VULKAN_DEBUG_FUNCTIONS(X) \
    X(vkCreateDebugUtilsMessengerEXT)      \
    X(vkDestroyDebugUtilsMessengerEXT)

// Present with a window: VK_KHR_surface and VK_KHR_swapchain.
#define BLACKOUT_VULKAN_SURFACE_FUNCTIONS(X)     \
    X(vkDestroySurfaceKHR)                       \
    X(vkGetPhysicalDeviceSurfaceSupportKHR)      \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR)

#define BLACKOUT_VULKAN_SWAPCHAIN_FUNCTIONS(X) \
    X(vkCreateSwapchainKHR)                    \
    X(vkDestroySwapchainKHR)                   \
    X(vkGetSwapchainImagesKHR)                 \
    X(vkAcquireNextImageKHR)                   \
    X(vkQueuePresentKHR)

#define BLACKOUT_VULKAN_DEVICE_FUNCTIONS(X) \
    X(vkDestroyDevice)                      \
    X(vkGetDeviceQueue)                     \
    X(vkDeviceWaitIdle)                     \
    X(vkCreateCommandPool)                  \
    X(vkDestroyCommandPool)                 \
    X(vkResetCommandPool)                   \
    X(vkAllocateCommandBuffers)             \
    X(vkBeginCommandBuffer)                 \
    X(vkEndCommandBuffer)                   \
    X(vkQueueSubmit2)                       \
    X(vkCreateSemaphore)                    \
    X(vkDestroySemaphore)                   \
    X(vkWaitSemaphores)                     \
    X(vkCreateImage)                        \
    X(vkDestroyImage)                       \
    X(vkGetImageMemoryRequirements)         \
    X(vkAllocateMemory)                     \
    X(vkFreeMemory)                         \
    X(vkBindImageMemory)                    \
    X(vkCreateImageView)                    \
    X(vkDestroyImageView)                   \
    X(vkCmdPipelineBarrier2)                \
    X(vkCmdBeginRendering)                  \
    X(vkCmdEndRendering)                    \
    X(vkCmdClearAttachments)                \
    X(vkCmdClearColorImage)                 \
    X(vkCmdBlitImage)

namespace blackout::render
{
    // The system's Vulkan loader and the functions loaded from it. The members keep the
    // Vulkan names.
    class VulkanLoader
    {
    public:
        // Fails with nullptr where the system has no Vulkan loader.
        static std::unique_ptr<VulkanLoader> load();

        ~VulkanLoader();
        VulkanLoader(const VulkanLoader&) = delete;
        VulkanLoader& operator=(const VulkanLoader&) = delete;

        // Each fails where a function the renderer needs is missing.
        bool loadInstanceFunctions(VkInstance instance);
        void loadDebugFunctions(VkInstance instance);
        bool loadDeviceFunctions(VkDevice device);
        bool loadSurfaceFunctions(VkInstance instance);
        bool loadSwapchainFunctions(VkDevice device);

        PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
#define BLACKOUT_VULKAN_MEMBER(name) PFN_##name name = nullptr;
        BLACKOUT_VULKAN_GLOBAL_FUNCTIONS(BLACKOUT_VULKAN_MEMBER)
        BLACKOUT_VULKAN_INSTANCE_FUNCTIONS(BLACKOUT_VULKAN_MEMBER)
        BLACKOUT_VULKAN_DEBUG_FUNCTIONS(BLACKOUT_VULKAN_MEMBER)
        BLACKOUT_VULKAN_DEVICE_FUNCTIONS(BLACKOUT_VULKAN_MEMBER)
        BLACKOUT_VULKAN_SURFACE_FUNCTIONS(BLACKOUT_VULKAN_MEMBER)
        BLACKOUT_VULKAN_SWAPCHAIN_FUNCTIONS(BLACKOUT_VULKAN_MEMBER)
#undef BLACKOUT_VULKAN_MEMBER

    private:
        explicit VulkanLoader(void* library) noexcept;

        void* m_Library;
    };
}
