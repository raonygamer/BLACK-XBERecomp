#pragma once

#include "platform/Window.hpp"
#include "render/Renderer.hpp"
#include "render/vulkan/VulkanLoader.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace blackout::render
{
    // The Vulkan backend. Needs a Vulkan 1.3 device, for dynamic rendering,
    // synchronization2, timeline semaphores and extended dynamic state. Records each frame
    // into one command buffer, after a second one that holds the frame's texture uploads,
    // and keeps up to FramesInFlight frames on the GPU. With a window, presents into its
    // swapchain, scaling the title's image to fit; without one, or where the device
    // cannot present to it, renders offscreen.
    //
    // Draws stream their vertices, indices and uniforms through a buffer each frame slot
    // owns. Pipelines are made when a draw first needs them and kept, with a pipeline
    // cache saved to disk; everything else a draw sets is dynamic state.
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
        ShaderHandle createShader(ShaderStage stage, std::span<const std::uint32_t> module) override;
        void destroyShader(ShaderHandle shader) override;
        TextureHandle createTexture(const TextureDescription& description) override;
        void updateTexture(TextureHandle texture, std::uint32_t level, std::uint32_t face, std::span<const std::byte> texels, std::uint32_t rowPitch) override;
        void destroyTexture(TextureHandle texture) override;

    protected:
        void onFrameBegin(const FrameInfo& frame) override;
        void onPassBegin(const PassInfo& pass) override;
        void onClear(const PassInfo& pass, const ClearValues& values) override;
        void onDraw(const PassInfo& pass, const DrawCall& call) override;
        void onPassEnd(const PassInfo& pass) override;
        void onPresent(const PresentInfo& present) override;

    private:
        struct Target
        {
            TargetDescription Description;
            VkImage Image = VK_NULL_HANDLE;
            VkImageView View = VK_NULL_HANDLE;
            // The depth aspect alone, for a depth and stencil target sampled as a texture;
            // View for others.
            VkImageView SampleView = VK_NULL_HANDLE;
            VkDeviceMemory Memory = VK_NULL_HANDLE;
            VkImageLayout Layout = VK_IMAGE_LAYOUT_UNDEFINED;
        };

        struct Texture
        {
            TextureDescription Description;
            VkImage Image = VK_NULL_HANDLE;
            VkImageView View = VK_NULL_HANDLE;
            VkDeviceMemory Memory = VK_NULL_HANDLE;
            // The last frame a draw sampled it in. Updates after that, in the same frame,
            // are recorded in order with the draws rather than ahead of them.
            std::uint64_t SampledFrame = ~std::uint64_t{ 0 };
        };

        // A persistently mapped buffer draws stream data through.
        struct StreamBlock
        {
            VkBuffer Buffer = VK_NULL_HANDLE;
            VkDeviceMemory Memory = VK_NULL_HANDLE;
            std::byte* Mapped = nullptr;
            VkDeviceSize Size = 0;
        };

        struct StreamAllocation
        {
            VkBuffer Buffer = VK_NULL_HANDLE;
            VkDeviceSize Offset = 0;
            std::byte* Pointer = nullptr;
        };

        // What a descriptor set holds; draws that hold the same share one set a frame.
        struct DescriptorKey
        {
            VkBuffer VertexUniforms = VK_NULL_HANDLE;
            VkBuffer FragmentUniforms = VK_NULL_HANDLE;
            VkDeviceSize VertexRange = 0;
            VkDeviceSize FragmentRange = 0;
            std::array<VkImageView, binding::TextureSlots> Views{};
            std::array<VkSampler, binding::TextureSlots> Samplers{};

            friend bool operator==(const DescriptorKey&, const DescriptorKey&) = default;
        };

        struct DescriptorKeyHash
        {
            std::size_t operator()(const DescriptorKey& key) const noexcept;
        };

        struct PipelineHash
        {
            std::size_t operator()(const PipelineDescription& description) const noexcept
            {
                return hashOf(description);
            }
        };

        struct SamplerHash
        {
            std::size_t operator()(const SamplerDescription& description) const noexcept;
        };

        // The uniforms a draw streamed, for the next draw with the same version to reuse.
        struct StreamedUniforms
        {
            std::uint64_t Version = 0;
            VkBuffer Buffer = VK_NULL_HANDLE;
            VkDeviceSize Offset = 0;
            VkDeviceSize Size = 0;
        };

        struct FrameSlot
        {
            VkCommandPool Pool = VK_NULL_HANDLE;
            VkCommandBuffer Commands = VK_NULL_HANDLE;
            // Texture uploads, submitted ahead of Commands.
            VkCommandBuffer Uploads = VK_NULL_HANDLE;
            bool UploadsBegun = false;
            // The timeline value the slot's last submission signals.
            std::uint64_t Completion = 0;
            // Signaled when the swapchain image the frame presents into is acquired.
            VkSemaphore Acquired = VK_NULL_HANDLE;
            std::vector<StreamBlock> Stream;
            std::size_t StreamBlockIndex = 0;
            VkDeviceSize StreamUsed = 0;
            std::vector<VkDescriptorPool> DescriptorPools;
            std::size_t DescriptorPoolIndex = 0;
            std::unordered_map<DescriptorKey, VkDescriptorSet, DescriptorKeyHash> DescriptorSets;
        };

        struct SwapchainImage
        {
            VkImage Image = VK_NULL_HANDLE;
            // Signaled when the frame drawn into the image is ready to present.
            VkSemaphore Rendered = VK_NULL_HANDLE;
        };

        // Destruction of something recorded frames may still use, once they have finished.
        struct Deferred
        {
            std::uint64_t Completion;
            std::function<void()> Destroy;
        };

        VulkanRenderer(std::unique_ptr<VulkanLoader> vulkan, platform::Window* window);

        bool initialize(std::string& failure);
        bool createInstance(std::string& failure);
        bool selectDevice(std::string& failure);
        bool createDevice(std::string& failure);
        bool createFrameSlots(std::string& failure);
        bool createDrawResources(std::string& failure);
        // Opens the frame slot for the frame about to be recorded, if none is open, so that
        // resources can be uploaded between frames too.
        bool ensureFrame();
        bool deviceCanPresent(VkPhysicalDevice device, std::uint32_t family) const;
        // Makes the swapchain fit the window. Returns false while there is nothing to
        // present into, such as while the window is minimized.
        bool updateSwapchain();
        void destroySwapchain();
        // Records the copy of source into the acquired image, fitted and letterboxed.
        void recordPresentation(Target* source, const SwapchainImage& image);
        void destroyTargetResources(Target& target);
        void destroyTextureResources(Texture& texture);
        void defer(std::function<void()> destroy);
        void releaseFinished();
        void transition(Target& target, VkImageLayout layout);
        void transition(VkCommandBuffer commands, VkImage image, VkImageSubresourceRange range, VkImageLayout from, VkImageLayout to);
        // Starts and stops the open pass's rendering, which barriers and copies must be
        // outside of.
        void beginRendering();
        void suspendRendering();
        void resumeRendering();
        StreamAllocation stream(VkDeviceSize size, VkDeviceSize alignment);
        VkDeviceMemory allocate(const VkMemoryRequirements& requirements, VkMemoryPropertyFlags wanted, VkMemoryPropertyFlags fallback);
        VkPipeline pipeline(const PipelineDescription& description);
        VkSampler sampler(const SamplerDescription& description);
        VkDescriptorSet descriptorSet(const DescriptorKey& key);
        // Where the frame's uploads to a texture are recorded: ahead of the frame, or in
        // order with its draws where one already sampled the texture.
        VkCommandBuffer uploadCommands(const Texture& texture);
        VkFormat vulkanFormat(Format format) const;
        void loadPipelineCache();
        void savePipelineCache();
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
        std::vector<Deferred> m_Deferred;
        std::unordered_map<std::uint32_t, VkShaderModule> m_Shaders;
        std::unordered_map<std::uint32_t, Texture> m_Textures;
        std::uint32_t m_NextHandle = 1;
        // Empty textures of each type, for slots a draw leaves empty.
        std::array<TextureHandle, 3> m_EmptyTextures{};
        VkDescriptorSetLayout m_SetLayout = VK_NULL_HANDLE;
        VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
        VkPipelineCache m_PipelineCache = VK_NULL_HANDLE;
        std::filesystem::path m_PipelineCachePath;
        std::unordered_map<PipelineDescription, VkPipeline, PipelineHash> m_Pipelines;
        std::unordered_map<SamplerDescription, VkSampler, SamplerHash> m_Samplers;
        VkFormat m_DepthStencilFormat = VK_FORMAT_UNDEFINED;
        VkDeviceSize m_UniformAlignment = 256;
        // The open pass, whose rendering is open while m_Rendering is set.
        std::optional<PassInfo> m_Pass;
        bool m_Rendering = false;
        VkPipeline m_BoundPipeline = VK_NULL_HANDLE;
        StreamedUniforms m_VertexUniforms;
        StreamedUniforms m_FragmentUniforms;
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
