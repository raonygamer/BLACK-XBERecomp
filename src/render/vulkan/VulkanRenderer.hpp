#pragma once

#include "platform/Window.hpp"
#include "render/Renderer.hpp"
#include "render/vulkan/VulkanLoader.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace blackout::render
{
    // The Vulkan backend. Needs a Vulkan 1.3 device, for dynamic rendering,
    // synchronization2 and timeline semaphores. Records each frame into one command buffer
    // and keeps up to FramesInFlight frames on the GPU. With a window, presents into its
    // swapchain, scaling the title's image to fit; without one, or where the device
    // cannot present to it, renders offscreen.
    class VulkanRenderer final : public Renderer
    {
    public:
        static constexpr std::uint32_t FramesInFlight = 2;

        // Fails with nullptr, and the reason in failure, where the system has no suitable
        // Vulkan device. window may be null; it must outlive the renderer.
        static std::unique_ptr<VulkanRenderer> create(platform::Window* window, std::string& failure);

        // Whether frames reach the window.
        bool presents() const noexcept
        {
            return m_Surface != VK_NULL_HANDLE;
        }

        ~VulkanRenderer() override;

        const Capabilities& capabilities() const noexcept override
        {
            return m_Capabilities;
        }

        TargetHandle createTarget(const TargetDescription& description) override;
        void destroyTarget(TargetHandle target) override;

    protected:
        void onFrameBegin(const FrameInfo& frame) override;
        void onPassBegin(const PassInfo& pass) override;
        void onClear(const PassInfo& pass, const ClearValues& values) override;
        void onPassEnd(const PassInfo& pass) override;
        void onPresent(const PresentInfo& present) override;

    private:
        struct Target
        {
            TargetDescription Description;
            VkImage Image = VK_NULL_HANDLE;
            VkImageView View = VK_NULL_HANDLE;
            VkDeviceMemory Memory = VK_NULL_HANDLE;
            VkImageLayout Layout = VK_IMAGE_LAYOUT_UNDEFINED;
        };

        struct FrameSlot
        {
            VkCommandPool Pool = VK_NULL_HANDLE;
            VkCommandBuffer Commands = VK_NULL_HANDLE;
            // The timeline value the slot's last submission signals.
            std::uint64_t Completion = 0;
            // Signaled when the swapchain image the frame presents into is acquired.
            VkSemaphore Acquired = VK_NULL_HANDLE;
        };

        struct SwapchainImage
        {
            VkImage Image = VK_NULL_HANDLE;
            // Signaled when the frame drawn into the image is ready to present.
            VkSemaphore Rendered = VK_NULL_HANDLE;
        };

        struct RetiredTarget
        {
            Target Resources;
            std::uint64_t Completion;
        };

        VulkanRenderer(std::unique_ptr<VulkanLoader> vulkan, platform::Window* window);

        bool initialize(std::string& failure);
        bool createInstance(std::string& failure);
        bool selectDevice(std::string& failure);
        bool createDevice(std::string& failure);
        bool createFrameSlots(std::string& failure);
        bool deviceCanPresent(VkPhysicalDevice device, std::uint32_t family) const;
        // Makes the swapchain fit the window. Returns false while there is nothing to
        // present into, such as while the window is minimized.
        bool updateSwapchain();
        void destroySwapchain();
        // Records the copy of source into the acquired image, fitted and letterboxed.
        void recordPresentation(Target* source, const SwapchainImage& image);
        void destroyTargetResources(Target& target);
        void releaseFinishedTargets();
        void transition(Target& target, VkImageLayout layout);
        std::uint32_t memoryType(std::uint32_t allowed, VkMemoryPropertyFlags wanted) const;
        void fail(const char* operation, VkResult result);

        std::unique_ptr<VulkanLoader> m_Vulkan;
        platform::Window* m_Window;
        VkInstance m_Instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT m_Messenger = VK_NULL_HANDLE;
        VkPhysicalDevice m_PhysicalDevice = VK_NULL_HANDLE;
        VkPhysicalDeviceMemoryProperties m_MemoryProperties{};
        std::uint32_t m_QueueFamily = 0;
        VkDevice m_Device = VK_NULL_HANDLE;
        VkQueue m_Queue = VK_NULL_HANDLE;
        VkSemaphore m_Timeline = VK_NULL_HANDLE;
        std::uint64_t m_Submitted = 0;
        std::array<FrameSlot, FramesInFlight> m_Slots;
        FrameSlot* m_Frame = nullptr;
        std::unordered_map<std::uint32_t, Target> m_Targets;
        std::uint32_t m_NextTarget = 1;
        std::vector<RetiredTarget> m_Retired;
        VkSurfaceKHR m_Surface = VK_NULL_HANDLE;
        VkSwapchainKHR m_Swapchain = VK_NULL_HANDLE;
        VkFormat m_SwapchainFormat = VK_FORMAT_UNDEFINED;
        VkExtent2D m_SwapchainExtent{};
        std::vector<SwapchainImage> m_SwapchainImages;
        bool m_SwapchainStale = false;
        Capabilities m_Capabilities;
        // Set when the device fails; recording stops, and the title keeps running.
        bool m_Lost = false;
    };
}
