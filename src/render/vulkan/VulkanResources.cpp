#include "render/vulkan/VulkanRenderer.hpp"

#include "Log.hpp"
#include "platform/Paths.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>

// The Vulkan backend's resources: shaders, textures, samplers, the streaming buffers draws
// copy their data through, the descriptor and pipeline layouts, and the pipeline cache.
namespace blackout::render
{
    namespace
    {
        // Each frame slot streams through blocks of this size, adding blocks, larger where
        // one copy needs it, when a frame fills the ones it has.
        constexpr VkDeviceSize s_StreamBlockSize = VkDeviceSize{ 8 } << 20;
        constexpr std::uint32_t s_SetsPerPool = 1024;

        std::size_t combine(std::size_t hash, std::uint64_t value) noexcept
        {
            return hash ^ (static_cast<std::size_t>(value) + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2));
        }

        template <typename Handle>
        std::uint64_t handleBits(Handle handle) noexcept
        {
            // Non-dispatchable handles are pointers or 64-bit integers, depending on the
            // platform.
            if constexpr (std::is_pointer_v<Handle>)
            {
                return reinterpret_cast<std::uintptr_t>(handle);
            }
            else
            {
                return handle;
            }
        }

        VkFilter vulkanFilter(Filter filter)
        {
            return filter == Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        }

        VkSamplerAddressMode vulkanAddress(AddressMode mode)
        {
            switch (mode)
            {
            case AddressMode::Repeat:
                return VK_SAMPLER_ADDRESS_MODE_REPEAT;
            case AddressMode::MirroredRepeat:
                return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            case AddressMode::ClampToEdge:
                return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            case AddressMode::ClampToBorder:
                return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
            }
            return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }

        // The size of a format's blocks: 4 by 4 texels for block-compressed formats, one
        // texel for others.
        struct BlockSize
        {
            std::uint32_t Texels;
            std::uint32_t Bytes;
        };

        BlockSize blockSize(Format format)
        {
            switch (format)
            {
            case Format::BC1:
                return { 4, 8 };
            case Format::BC2:
            case Format::BC3:
                return { 4, 16 };
            default:
                return { 1, 4 };
            }
        }

        VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment)
        {
            return (value + alignment - 1) / alignment * alignment;
        }
    }

    std::size_t VulkanRenderer::DescriptorKeyHash::operator()(const DescriptorKey& key) const noexcept
    {
        std::size_t hash = combine(0, handleBits(key.VertexUniforms));
        hash = combine(hash, handleBits(key.FragmentUniforms));
        hash = combine(hash, key.VertexRange << 32 | key.FragmentRange);
        for (std::uint32_t i = 0; i < binding::TextureSlots; i++)
        {
            hash = combine(hash, handleBits(key.Views[i]));
            hash = combine(hash, handleBits(key.Samplers[i]));
        }
        return hash;
    }

    std::size_t VulkanRenderer::SamplerHash::operator()(const SamplerDescription& description) const noexcept
    {
        std::uint32_t bias = 0;
        std::memcpy(&bias, &description.LevelBias, sizeof(bias));
        const std::uint64_t packed = static_cast<std::uint64_t>(description.Minify) | static_cast<std::uint64_t>(description.Magnify) << 2 |
                                     static_cast<std::uint64_t>(description.Mipmap) << 4 | static_cast<std::uint64_t>(description.U) << 6 |
                                     static_cast<std::uint64_t>(description.V) << 9 | static_cast<std::uint64_t>(description.W) << 12 |
                                     static_cast<std::uint64_t>(description.WhiteBorder) << 15 | std::uint64_t{ bias } << 32;
        return combine(0, packed);
    }

    bool VulkanRenderer::createDrawResources(std::string& failure)
    {
        const VulkanLoader& vk = *m_Vulkan;
        std::array<VkDescriptorSetLayoutBinding, binding::FirstTexture + binding::TextureSlots> bindings{};
        bindings[binding::VertexUniforms] = {
            .binding = binding::VertexUniforms,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        };
        bindings[binding::FragmentUniforms] = {
            .binding = binding::FragmentUniforms,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        for (std::uint32_t i = 0; i < binding::TextureSlots; i++)
        {
            bindings[binding::FirstTexture + i] = {
                .binding = binding::FirstTexture + i,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            };
        }
        const VkDescriptorSetLayoutCreateInfo setLayout{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = static_cast<std::uint32_t>(bindings.size()),
            .pBindings = bindings.data(),
        };
        if (vk.vkCreateDescriptorSetLayout(m_Device, &setLayout, nullptr, &m_SetLayout) != VK_SUCCESS)
        {
            failure = "creating the descriptor set layout failed";
            return false;
        }
        const VkPipelineLayoutCreateInfo pipelineLayout{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 1,
            .pSetLayouts = &m_SetLayout,
        };
        if (vk.vkCreatePipelineLayout(m_Device, &pipelineLayout, nullptr, &m_PipelineLayout) != VK_SUCCESS)
        {
            failure = "creating the pipeline layout failed";
            return false;
        }
        loadPipelineCache();

        // One transparent black texel of each type.
        const std::array<std::byte, 4> black{};
        for (const TextureType type : { TextureType::Texture2D, TextureType::Cube, TextureType::Volume })
        {
            const TextureHandle texture = createTexture({ .Type = type, .Size = { 1, 1 } });
            if (!texture)
            {
                failure = "creating the empty textures failed";
                return false;
            }
            for (std::uint32_t face = 0; face < (type == TextureType::Cube ? 6u : 1u); face++)
            {
                updateTexture(texture, 0, face, black, 4);
            }
            m_EmptyTextures[static_cast<std::size_t>(type)] = texture;
        }
        return true;
    }

    void VulkanRenderer::loadPipelineCache()
    {
        const std::filesystem::path directory = platform::cacheDirectory();
        std::vector<char> data;
        if (!directory.empty())
        {
            m_PipelineCachePath = directory / "vulkan-pipelines.bin";
            std::ifstream file(m_PipelineCachePath, std::ios::binary);
            data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        }
        // The driver checks that the data is its own, and starts empty where it is not.
        const VkPipelineCacheCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
            .initialDataSize = data.size(),
            .pInitialData = data.empty() ? nullptr : data.data(),
        };
        if (m_Vulkan->vkCreatePipelineCache(m_Device, &info, nullptr, &m_PipelineCache) != VK_SUCCESS)
        {
            const VkPipelineCacheCreateInfo empty{ .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
            m_Vulkan->vkCreatePipelineCache(m_Device, &empty, nullptr, &m_PipelineCache);
        }
    }

    void VulkanRenderer::savePipelineCache()
    {
        if (!m_PipelineCache || m_PipelineCachePath.empty())
        {
            return;
        }
        std::size_t size = 0;
        if (m_Vulkan->vkGetPipelineCacheData(m_Device, m_PipelineCache, &size, nullptr) != VK_SUCCESS || size == 0)
        {
            return;
        }
        std::vector<char> data(size);
        if (m_Vulkan->vkGetPipelineCacheData(m_Device, m_PipelineCache, &size, data.data()) != VK_SUCCESS)
        {
            return;
        }
        // Written beside and renamed over, so that a crash leaves the old cache whole.
        std::filesystem::path partial = m_PipelineCachePath;
        partial += ".partial";
        {
            std::ofstream file(partial, std::ios::binary | std::ios::trunc);
            file.write(data.data(), static_cast<std::streamsize>(size));
            if (!file)
            {
                return;
            }
        }
        std::error_code error;
        std::filesystem::rename(partial, m_PipelineCachePath, error);
    }

    VkDeviceMemory VulkanRenderer::allocate(const VkMemoryRequirements& requirements, VkMemoryPropertyFlags wanted, VkMemoryPropertyFlags fallback)
    {
        std::uint32_t type = memoryType(requirements.memoryTypeBits, wanted);
        if (type == std::numeric_limits<std::uint32_t>::max())
        {
            type = memoryType(requirements.memoryTypeBits, fallback);
        }
        if (type == std::numeric_limits<std::uint32_t>::max())
        {
            return VK_NULL_HANDLE;
        }
        const VkMemoryAllocateInfo info{
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = requirements.size,
            .memoryTypeIndex = type,
        };
        VkDeviceMemory memory = VK_NULL_HANDLE;
        if (const VkResult result = m_Vulkan->vkAllocateMemory(m_Device, &info, nullptr, &memory); result != VK_SUCCESS)
        {
            logLine("vulkan: allocating {} bytes failed with {}", requirements.size, static_cast<int>(result));
            return VK_NULL_HANDLE;
        }
        return memory;
    }

    VulkanRenderer::StreamAllocation VulkanRenderer::stream(VkDeviceSize size, VkDeviceSize alignment)
    {
        FrameSlot& slot = *m_Frame;
        while (slot.StreamBlockIndex < slot.Stream.size())
        {
            const StreamBlock& block = slot.Stream[slot.StreamBlockIndex];
            const VkDeviceSize offset = alignUp(slot.StreamUsed, alignment);
            if (offset + size <= block.Size)
            {
                slot.StreamUsed = offset + size;
                return { block.Buffer, offset, block.Mapped + offset };
            }
            slot.StreamBlockIndex++;
            slot.StreamUsed = 0;
        }

        const VulkanLoader& vk = *m_Vulkan;
        StreamBlock block{ .Size = std::max(s_StreamBlockSize, alignUp(size, s_StreamBlockSize)) };
        const VkBufferCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = block.Size,
            .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (const VkResult result = vk.vkCreateBuffer(m_Device, &info, nullptr, &block.Buffer); result != VK_SUCCESS)
        {
            fail("vkCreateBuffer", result);
            return {};
        }
        VkMemoryRequirements requirements;
        vk.vkGetBufferMemoryRequirements(m_Device, block.Buffer, &requirements);
        // Memory the GPU reads quickly and the CPU writes directly where the device has it,
        // or else host memory the GPU reads across the bus.
        constexpr VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        block.Memory = allocate(requirements, host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, host);
        void* mapped = nullptr;
        if (!block.Memory || vk.vkBindBufferMemory(m_Device, block.Buffer, block.Memory, 0) != VK_SUCCESS ||
            vk.vkMapMemory(m_Device, block.Memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
        {
            vk.vkDestroyBuffer(m_Device, block.Buffer, nullptr);
            if (block.Memory)
            {
                vk.vkFreeMemory(m_Device, block.Memory, nullptr);
            }
            fail("streaming buffer allocation", VK_ERROR_OUT_OF_DEVICE_MEMORY);
            return {};
        }
        block.Mapped = static_cast<std::byte*>(mapped);
        slot.Stream.push_back(block);
        slot.StreamBlockIndex = slot.Stream.size() - 1;
        slot.StreamUsed = size;
        return { block.Buffer, 0, block.Mapped };
    }

    ShaderHandle VulkanRenderer::createShader(ShaderStage, std::span<const std::uint32_t> module)
    {
        if (m_Lost || module.empty())
        {
            return {};
        }
        const VkShaderModuleCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = module.size_bytes(),
            .pCode = module.data(),
        };
        VkShaderModule shader = VK_NULL_HANDLE;
        if (const VkResult result = m_Vulkan->vkCreateShaderModule(m_Device, &info, nullptr, &shader); result != VK_SUCCESS)
        {
            logLine("vulkan: vkCreateShaderModule failed with {}", static_cast<int>(result));
            return {};
        }
        const ShaderHandle handle{ m_NextHandle++ };
        m_Shaders.emplace(handle.Value, shader);
        return handle;
    }

    void VulkanRenderer::destroyShader(ShaderHandle handle)
    {
        const auto it = m_Shaders.find(handle.Value);
        if (it == m_Shaders.end())
        {
            return;
        }
        // Pipelines made from it go with it.
        std::vector<VkPipeline> pipelines;
        std::erase_if(m_Pipelines, [&](const auto& entry)
        {
            if (entry.first.VertexShader != handle && entry.first.FragmentShader != handle)
            {
                return false;
            }
            if (entry.second)
            {
                pipelines.push_back(entry.second);
            }
            return true;
        });
        if (std::ranges::find(pipelines, m_BoundPipeline) != pipelines.end())
        {
            m_BoundPipeline = VK_NULL_HANDLE;
        }
        defer([this, module = it->second, pipelines = std::move(pipelines)]
        {
            for (const VkPipeline pipeline : pipelines)
            {
                m_Vulkan->vkDestroyPipeline(m_Device, pipeline, nullptr);
            }
            m_Vulkan->vkDestroyShaderModule(m_Device, module, nullptr);
        });
        m_Shaders.erase(it);
    }

    TextureHandle VulkanRenderer::createTexture(const TextureDescription& description)
    {
        const VulkanLoader& vk = *m_Vulkan;
        const VkFormat format = vulkanFormat(description.PixelFormat);
        if (format == VK_FORMAT_UNDEFINED || isDepth(description.PixelFormat) || (isBlockCompressed(description.PixelFormat) && !m_Capabilities.BlockCompression) ||
            description.Size.Width == 0 || description.Size.Height == 0 || !ensureFrame())
        {
            return {};
        }
        const bool cube = description.Type == TextureType::Cube;
        const bool volume = description.Type == TextureType::Volume;
        const std::uint32_t layers = cube ? 6 : 1;
        const std::uint32_t levels = std::max(description.Levels, 1u);
        Texture texture{ .Description = description };
        texture.Description.Levels = levels;
        const VkImageCreateInfo image{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .flags = cube ? static_cast<VkImageCreateFlags>(VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) : 0u,
            .imageType = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
            .format = format,
            .extent = { description.Size.Width, description.Size.Height, volume ? std::max(description.Depth, 1u) : 1u },
            .mipLevels = levels,
            .arrayLayers = layers,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        if (const VkResult result = vk.vkCreateImage(m_Device, &image, nullptr, &texture.Image); result != VK_SUCCESS)
        {
            logLine("vulkan: vkCreateImage failed with {} for a {}x{} texture", static_cast<int>(result), description.Size.Width, description.Size.Height);
            return {};
        }
        VkMemoryRequirements requirements;
        vk.vkGetImageMemoryRequirements(m_Device, texture.Image, &requirements);
        texture.Memory = allocate(requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
        if (!texture.Memory || vk.vkBindImageMemory(m_Device, texture.Image, texture.Memory, 0) != VK_SUCCESS)
        {
            destroyTextureResources(texture);
            return {};
        }
        const VkImageViewCreateInfo view{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = texture.Image,
            .viewType = cube ? VK_IMAGE_VIEW_TYPE_CUBE : volume ? VK_IMAGE_VIEW_TYPE_3D
                                                                : VK_IMAGE_VIEW_TYPE_2D,
            .format = format,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers },
        };
        if (const VkResult result = vk.vkCreateImageView(m_Device, &view, nullptr, &texture.View); result != VK_SUCCESS)
        {
            destroyTextureResources(texture);
            logLine("vulkan: vkCreateImageView failed with {}", static_cast<int>(result));
            return {};
        }
        // Textures stay ready to sample outside their uploads.
        transition(uploadCommands(texture), texture.Image, { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers }, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        const TextureHandle handle{ m_NextHandle++ };
        m_Textures.emplace(handle.Value, texture);
        return handle;
    }

    VkCommandBuffer VulkanRenderer::uploadCommands(const Texture& texture)
    {
        if (texture.SampledFrame == frameIndex())
        {
            suspendRendering();
            return m_Frame->Commands;
        }
        if (!m_Frame->UploadsBegun)
        {
            const VkCommandBufferBeginInfo begin{
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            };
            m_Vulkan->vkBeginCommandBuffer(m_Frame->Uploads, &begin);
            m_Frame->UploadsBegun = true;
        }
        return m_Frame->Uploads;
    }

    void VulkanRenderer::updateTexture(TextureHandle handle, std::uint32_t level, std::uint32_t face, std::span<const std::byte> texels, std::uint32_t rowPitch)
    {
        const auto it = m_Textures.find(handle.Value);
        if (it == m_Textures.end() || !ensureFrame())
        {
            return;
        }
        Texture& texture = it->second;
        const TextureDescription& description = texture.Description;
        const bool volume = description.Type == TextureType::Volume;
        if (level >= description.Levels || face >= (description.Type == TextureType::Cube ? 6u : 1u))
        {
            return;
        }
        const std::uint32_t width = std::max(description.Size.Width >> level, 1u);
        const std::uint32_t height = std::max(description.Size.Height >> level, 1u);
        const std::uint32_t depth = volume ? std::max(description.Depth >> level, 1u) : 1u;
        const BlockSize block = blockSize(description.PixelFormat);
        const std::uint32_t rows = (height + block.Texels - 1) / block.Texels;
        const std::uint32_t minimumPitch = (width + block.Texels - 1) / block.Texels * block.Bytes;
        const VkDeviceSize size = VkDeviceSize{ rowPitch } * rows * depth;
        if (rowPitch < minimumPitch || rowPitch % block.Bytes != 0 || texels.size() < size)
        {
            logLine("vulkan: texture upload of {} bytes with a {}-byte pitch does not fill level {} of a {}x{} texture", texels.size(), rowPitch, level, description.Size.Width, description.Size.Height);
            return;
        }
        const StreamAllocation staging = stream(size, 16);
        if (!staging.Buffer)
        {
            return;
        }
        std::memcpy(staging.Pointer, texels.data(), size);

        const VkCommandBuffer commands = uploadCommands(texture);
        const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, level, 1, face, 1 };
        transition(commands, texture.Image, range, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const VkBufferImageCopy copy{
            .bufferOffset = staging.Offset,
            .bufferRowLength = rowPitch / block.Bytes * block.Texels,
            .bufferImageHeight = 0,
            .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, face, 1 },
            .imageOffset = { 0, 0, 0 },
            .imageExtent = { width, height, depth },
        };
        m_Vulkan->vkCmdCopyBufferToImage(commands, staging.Buffer, texture.Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        transition(commands, texture.Image, range, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (commands == m_Frame->Commands)
        {
            resumeRendering();
        }
    }

    void VulkanRenderer::destroyTexture(TextureHandle handle)
    {
        const auto it = m_Textures.find(handle.Value);
        if (it == m_Textures.end())
        {
            return;
        }
        defer([this, texture = it->second]() mutable
        {
            destroyTextureResources(texture);
        });
        m_Textures.erase(it);
    }

    void VulkanRenderer::destroyTextureResources(Texture& texture)
    {
        const VulkanLoader& vk = *m_Vulkan;
        if (texture.View)
        {
            vk.vkDestroyImageView(m_Device, texture.View, nullptr);
        }
        if (texture.Image)
        {
            vk.vkDestroyImage(m_Device, texture.Image, nullptr);
        }
        if (texture.Memory)
        {
            vk.vkFreeMemory(m_Device, texture.Memory, nullptr);
        }
        texture = {};
    }

    VkSampler VulkanRenderer::sampler(const SamplerDescription& description)
    {
        if (const auto it = m_Samplers.find(description); it != m_Samplers.end())
        {
            return it->second;
        }
        const VkSamplerCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = vulkanFilter(description.Magnify),
            .minFilter = vulkanFilter(description.Minify),
            .mipmapMode = description.Mipmap == MipmapMode::Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = vulkanAddress(description.U),
            .addressModeV = vulkanAddress(description.V),
            .addressModeW = vulkanAddress(description.W),
            .mipLodBias = description.LevelBias,
            .minLod = 0.0f,
            // Level 0 alone where the texture is not mipmapped.
            .maxLod = description.Mipmap == MipmapMode::None ? 0.25f : VK_LOD_CLAMP_NONE,
            .borderColor = description.WhiteBorder ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
        };
        VkSampler sampler = VK_NULL_HANDLE;
        if (const VkResult result = m_Vulkan->vkCreateSampler(m_Device, &info, nullptr, &sampler); result != VK_SUCCESS)
        {
            fail("vkCreateSampler", result);
        }
        m_Samplers.emplace(description, sampler);
        return sampler;
    }
}
