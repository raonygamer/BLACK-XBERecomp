#include "render/vulkan/VulkanRenderer.hpp"

#include "Log.hpp"

#include <algorithm>
#include <cstring>

// The Vulkan backend's draws: pipelines, descriptor sets and the commands of a draw.
namespace blackout::render
{
    namespace
    {
        VkFormat vertexFormat(VertexFormat format)
        {
            const std::uint32_t count = std::clamp<std::uint32_t>(format.Count, 1, 4) - 1;
            switch (format.Type)
            {
            case VertexComponent::Float32:
                return std::array{ VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT }[count];
            case VertexComponent::UNorm8:
                return std::array{ VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM }[count];
            case VertexComponent::UNorm8BGRA:
                return VK_FORMAT_B8G8R8A8_UNORM;
            case VertexComponent::SNorm16:
                return std::array{ VK_FORMAT_R16_SNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16A16_SNORM }[count];
            case VertexComponent::SInt16:
                return std::array{ VK_FORMAT_R16_SSCALED, VK_FORMAT_R16G16_SSCALED, VK_FORMAT_R16G16B16_SSCALED, VK_FORMAT_R16G16B16A16_SSCALED }[count];
            case VertexComponent::UInt32:
                return std::array{ VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT }[count];
            }
            return VK_FORMAT_UNDEFINED;
        }

        VkPrimitiveTopology vulkanTopology(Topology topology)
        {
            switch (topology)
            {
            case Topology::Points:
                return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
            case Topology::Lines:
                return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
            case Topology::LineStrip:
                return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
            case Topology::Triangles:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            case Topology::TriangleStrip:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
            case Topology::TriangleFan:
                return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
            }
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        }

        VkBlendFactor vulkanBlendFactor(BlendFactor factor)
        {
            switch (factor)
            {
            case BlendFactor::Zero:
                return VK_BLEND_FACTOR_ZERO;
            case BlendFactor::One:
                return VK_BLEND_FACTOR_ONE;
            case BlendFactor::SourceColor:
                return VK_BLEND_FACTOR_SRC_COLOR;
            case BlendFactor::InverseSourceColor:
                return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
            case BlendFactor::SourceAlpha:
                return VK_BLEND_FACTOR_SRC_ALPHA;
            case BlendFactor::InverseSourceAlpha:
                return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            case BlendFactor::DestinationAlpha:
                return VK_BLEND_FACTOR_DST_ALPHA;
            case BlendFactor::InverseDestinationAlpha:
                return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
            case BlendFactor::DestinationColor:
                return VK_BLEND_FACTOR_DST_COLOR;
            case BlendFactor::InverseDestinationColor:
                return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
            case BlendFactor::SourceAlphaSaturate:
                return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
            case BlendFactor::ConstantColor:
                return VK_BLEND_FACTOR_CONSTANT_COLOR;
            case BlendFactor::InverseConstantColor:
                return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
            case BlendFactor::ConstantAlpha:
                return VK_BLEND_FACTOR_CONSTANT_ALPHA;
            case BlendFactor::InverseConstantAlpha:
                return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
            }
            return VK_BLEND_FACTOR_ONE;
        }

        VkBlendOp vulkanBlendOperation(BlendOperation operation)
        {
            switch (operation)
            {
            case BlendOperation::Add:
                return VK_BLEND_OP_ADD;
            case BlendOperation::Subtract:
                return VK_BLEND_OP_SUBTRACT;
            case BlendOperation::ReverseSubtract:
                return VK_BLEND_OP_REVERSE_SUBTRACT;
            case BlendOperation::Minimum:
                return VK_BLEND_OP_MIN;
            case BlendOperation::Maximum:
                return VK_BLEND_OP_MAX;
            }
            return VK_BLEND_OP_ADD;
        }

        VkCompareOp vulkanCompare(CompareOperation operation)
        {
            // The enumerations share their order.
            return static_cast<VkCompareOp>(operation);
        }

        VkStencilOp vulkanStencil(StencilOperation operation)
        {
            switch (operation)
            {
            case StencilOperation::Keep:
                return VK_STENCIL_OP_KEEP;
            case StencilOperation::Zero:
                return VK_STENCIL_OP_ZERO;
            case StencilOperation::Replace:
                return VK_STENCIL_OP_REPLACE;
            case StencilOperation::IncrementClamp:
                return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
            case StencilOperation::DecrementClamp:
                return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
            case StencilOperation::Invert:
                return VK_STENCIL_OP_INVERT;
            case StencilOperation::IncrementWrap:
                return VK_STENCIL_OP_INCREMENT_AND_WRAP;
            case StencilOperation::DecrementWrap:
                return VK_STENCIL_OP_DECREMENT_AND_WRAP;
            }
            return VK_STENCIL_OP_KEEP;
        }

        VkCullModeFlags vulkanCull(CullMode mode)
        {
            switch (mode)
            {
            case CullMode::None:
                return VK_CULL_MODE_NONE;
            case CullMode::Front:
                return VK_CULL_MODE_FRONT_BIT;
            case CullMode::Back:
                return VK_CULL_MODE_BACK_BIT;
            case CullMode::FrontAndBack:
                return VK_CULL_MODE_FRONT_AND_BACK;
            }
            return VK_CULL_MODE_NONE;
        }

        static_assert(VK_COMPARE_OP_NEVER == static_cast<int>(CompareOperation::Never) && VK_COMPARE_OP_ALWAYS == static_cast<int>(CompareOperation::Always) && VK_COMPARE_OP_GREATER_OR_EQUAL == static_cast<int>(CompareOperation::GreaterEqual));
    }

    VkPipeline VulkanRenderer::pipeline(const PipelineDescription& description)
    {
        if (const auto it = m_Pipelines.find(description); it != m_Pipelines.end())
        {
            return it->second;
        }
        const auto vertex = m_Shaders.find(description.VertexShader.Value);
        const auto fragment = m_Shaders.find(description.FragmentShader.Value);
        if (vertex == m_Shaders.end() || fragment == m_Shaders.end())
        {
            return VK_NULL_HANDLE;
        }
        const std::array<VkPipelineShaderStageCreateInfo, 2> stages{ {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex->second, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment->second, .pName = "main" },
        } };
        std::array<VkVertexInputBindingDescription, binding::MaxVertexAttributes> bindings{};
        std::array<VkVertexInputAttributeDescription, binding::MaxVertexAttributes> attributes{};
        for (std::uint32_t i = 0; i < description.BindingCount; i++)
        {
            bindings[i] = { i, description.Bindings[i].Stride, VK_VERTEX_INPUT_RATE_VERTEX };
        }
        for (std::uint32_t i = 0; i < description.AttributeCount; i++)
        {
            const VertexAttribute& attribute = description.Attributes[i];
            attributes[i] = { attribute.Location, attribute.Binding, vertexFormat(attribute.Format), attribute.Offset };
        }
        const VkPipelineVertexInputStateCreateInfo vertexInput{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount = description.BindingCount,
            .pVertexBindingDescriptions = bindings.data(),
            .vertexAttributeDescriptionCount = description.AttributeCount,
            .pVertexAttributeDescriptions = attributes.data(),
        };
        const VkPipelineInputAssemblyStateCreateInfo inputAssembly{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = vulkanTopology(description.PrimitiveTopology),
        };
        const VkPipelineViewportStateCreateInfo viewport{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount = 1,
            .scissorCount = 1,
        };
        const VkPipelineRasterizationStateCreateInfo rasterization{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            // The console clamps depth rather than clipping it at the near and far planes.
            .depthClampEnable = m_Capabilities.DepthClamp ? VK_TRUE : VK_FALSE,
            .polygonMode = VK_POLYGON_MODE_FILL,
            .lineWidth = 1.0f,
        };
        const VkPipelineMultisampleStateCreateInfo multisample{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        };
        const VkPipelineDepthStencilStateCreateInfo depthStencil{ .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        const BlendState& blend = description.Blend;
        const VkPipelineColorBlendAttachmentState attachment{
            .blendEnable = blend.Enable ? VK_TRUE : VK_FALSE,
            .srcColorBlendFactor = vulkanBlendFactor(blend.SourceColor),
            .dstColorBlendFactor = vulkanBlendFactor(blend.DestinationColor),
            .colorBlendOp = vulkanBlendOperation(blend.ColorOperation),
            .srcAlphaBlendFactor = vulkanBlendFactor(blend.SourceAlpha),
            .dstAlphaBlendFactor = vulkanBlendFactor(blend.DestinationAlpha),
            .alphaBlendOp = vulkanBlendOperation(blend.AlphaOperation),
            .colorWriteMask = blend.WriteMask,
        };
        const bool color = description.ColorFormat != Format::Unknown;
        const VkPipelineColorBlendStateCreateInfo colorBlend{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = color ? 1u : 0u,
            .pAttachments = &attachment,
        };
        constexpr std::array dynamicStates{
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR,
            VK_DYNAMIC_STATE_BLEND_CONSTANTS,
            VK_DYNAMIC_STATE_DEPTH_BIAS,
            VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
            VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
            VK_DYNAMIC_STATE_STENCIL_REFERENCE,
            VK_DYNAMIC_STATE_CULL_MODE,
            VK_DYNAMIC_STATE_FRONT_FACE,
            VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
            VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
            VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
            VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,
            VK_DYNAMIC_STATE_STENCIL_OP,
            VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE,
        };
        const VkPipelineDynamicStateCreateInfo dynamic{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
            .dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size()),
            .pDynamicStates = dynamicStates.data(),
        };
        const VkFormat colorFormat = vulkanFormat(description.ColorFormat);
        const VkFormat depthFormat = vulkanFormat(description.DepthFormat);
        const VkPipelineRenderingCreateInfo rendering{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
            .colorAttachmentCount = color ? 1u : 0u,
            .pColorAttachmentFormats = &colorFormat,
            .depthAttachmentFormat = depthFormat,
            .stencilAttachmentFormat = description.DepthFormat == Format::Depth24Stencil8 ? depthFormat : VK_FORMAT_UNDEFINED,
        };
        const VkGraphicsPipelineCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .pNext = &rendering,
            .stageCount = static_cast<std::uint32_t>(stages.size()),
            .pStages = stages.data(),
            .pVertexInputState = &vertexInput,
            .pInputAssemblyState = &inputAssembly,
            .pViewportState = &viewport,
            .pRasterizationState = &rasterization,
            .pMultisampleState = &multisample,
            .pDepthStencilState = &depthStencil,
            .pColorBlendState = &colorBlend,
            .pDynamicState = &dynamic,
            .layout = m_PipelineLayout,
        };
        VkPipeline pipeline = VK_NULL_HANDLE;
        if (const VkResult result = m_Vulkan->vkCreateGraphicsPipelines(m_Device, m_PipelineCache, 1, &info, nullptr, &pipeline); result != VK_SUCCESS)
        {
            // Kept as a failure, so that draws needing it are skipped without retrying.
            logLine("vulkan: vkCreateGraphicsPipelines failed with {}", static_cast<int>(result));
            pipeline = VK_NULL_HANDLE;
        }
        m_Pipelines.emplace(description, pipeline);
        return pipeline;
    }

    VkDescriptorSet VulkanRenderer::descriptorSet(const DescriptorKey& key)
    {
        FrameSlot& slot = *m_Frame;
        if (const auto it = slot.DescriptorSets.find(key); it != slot.DescriptorSets.end())
        {
            return it->second;
        }
        const VulkanLoader& vk = *m_Vulkan;
        VkDescriptorSet set = VK_NULL_HANDLE;
        while (!set)
        {
            if (slot.DescriptorPoolIndex == slot.DescriptorPools.size())
            {
                const std::array<VkDescriptorPoolSize, 2> sizes{ {
                    { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2 * 1024 },
                    { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, binding::TextureSlots * 1024 },
                } };
                const VkDescriptorPoolCreateInfo info{
                    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                    .maxSets = 1024,
                    .poolSizeCount = static_cast<std::uint32_t>(sizes.size()),
                    .pPoolSizes = sizes.data(),
                };
                VkDescriptorPool pool = VK_NULL_HANDLE;
                if (const VkResult result = vk.vkCreateDescriptorPool(m_Device, &info, nullptr, &pool); result != VK_SUCCESS)
                {
                    fail("vkCreateDescriptorPool", result);
                    return VK_NULL_HANDLE;
                }
                slot.DescriptorPools.push_back(pool);
            }
            const VkDescriptorSetAllocateInfo allocate{
                .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                .descriptorPool = slot.DescriptorPools[slot.DescriptorPoolIndex],
                .descriptorSetCount = 1,
                .pSetLayouts = &m_SetLayout,
            };
            if (vk.vkAllocateDescriptorSets(m_Device, &allocate, &set) != VK_SUCCESS)
            {
                // The pool is full: move to the next one.
                set = VK_NULL_HANDLE;
                slot.DescriptorPoolIndex++;
            }
        }

        const std::array<VkDescriptorBufferInfo, 2> buffers{ {
            { key.VertexUniforms, 0, key.VertexRange },
            { key.FragmentUniforms, 0, key.FragmentRange },
        } };
        std::array<VkDescriptorImageInfo, binding::TextureSlots> images{};
        for (std::uint32_t i = 0; i < binding::TextureSlots; i++)
        {
            images[i] = { key.Samplers[i], key.Views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        }
        const std::array<VkWriteDescriptorSet, 3> writes{ {
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = set,
                .dstBinding = binding::VertexUniforms,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                .pBufferInfo = &buffers[0],
            },
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = set,
                .dstBinding = binding::FragmentUniforms,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
                .pBufferInfo = &buffers[1],
            },
            {
                // Consecutive bindings of one type are written as one array.
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = set,
                .dstBinding = binding::FirstTexture,
                .descriptorCount = binding::TextureSlots,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = images.data(),
            },
        } };
        vk.vkUpdateDescriptorSets(m_Device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
        slot.DescriptorSets.emplace(key, set);
        return set;
    }

    void VulkanRenderer::onDraw(const PassInfo& pass, const DrawCall& call)
    {
        if (m_Lost || !m_Frame || !m_Rendering || call.State.Viewport.Width == 0 || call.State.Viewport.Height == 0)
        {
            return;
        }
        const VulkanLoader& vk = *m_Vulkan;

        // Textures, and targets earlier passes drew, which must leave their attachment
        // layout outside the pass's rendering before they are read.
        DescriptorKey key;
        std::array<Target*, binding::TextureSlots> readTargets{};
        bool barriers = false;
        for (std::uint32_t i = 0; i < binding::TextureSlots; i++)
        {
            const TextureBinding& slot = call.Textures[i];
            VkImageView view = VK_NULL_HANDLE;
            if (slot.Texture)
            {
                if (const auto it = m_Textures.find(slot.Texture.Value); it != m_Textures.end() && it->second.Description.Type == slot.Type)
                {
                    view = it->second.View;
                    it->second.SampledFrame = frameIndex();
                }
            }
            else if (slot.Target && slot.Target != pass.Color && slot.Target != pass.Depth && slot.Type == TextureType::Texture2D)
            {
                if (const auto it = m_Targets.find(slot.Target.Value); it != m_Targets.end())
                {
                    view = it->second.SampleView;
                    readTargets[i] = &it->second;
                    barriers |= it->second.Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
            }
            if (!view)
            {
                view = m_Textures.at(m_EmptyTextures[static_cast<std::size_t>(slot.Type)].Value).View;
            }
            key.Views[i] = view;
            key.Samplers[i] = sampler(slot.Sampler);
        }
        if (barriers)
        {
            suspendRendering();
            for (Target* target : readTargets)
            {
                if (target && target->Layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                {
                    transition(*target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                }
            }
            resumeRendering();
        }

        const VkPipeline drawPipeline = pipeline(call.Pipeline);
        if (!drawPipeline)
        {
            return;
        }

        // The draw's data, streamed into this frame's buffers.
        std::array<VkBuffer, binding::MaxVertexAttributes> vertexBuffers{};
        std::array<VkDeviceSize, binding::MaxVertexAttributes> vertexOffsets{};
        for (std::uint32_t i = 0; i < call.Pipeline.BindingCount; i++)
        {
            const std::span<const std::byte> vertices = call.Vertices[i];
            // A binding without data reads zeros.
            const VkDeviceSize size = vertices.empty() ? 16 : vertices.size();
            const StreamAllocation allocation = stream(size, 16);
            if (!allocation.Buffer)
            {
                return;
            }
            if (vertices.empty())
            {
                std::memset(allocation.Pointer, 0, 16);
            }
            else
            {
                std::memcpy(allocation.Pointer, vertices.data(), vertices.size());
            }
            vertexBuffers[i] = allocation.Buffer;
            vertexOffsets[i] = allocation.Offset;
        }
        StreamAllocation indices;
        if (!call.Indices.empty())
        {
            indices = stream(call.Indices.size(), 4);
            if (!indices.Buffer)
            {
                return;
            }
            std::memcpy(indices.Pointer, call.Indices.data(), call.Indices.size());
        }
        const auto streamUniforms = [&](const UniformData& data, StreamedUniforms& last) -> bool
        {
            const VkDeviceSize size = std::max<VkDeviceSize>(data.Bytes.size(), 16);
            if (data.Version != 0 && data.Version == last.Version && size == last.Size && last.Buffer)
            {
                return true;
            }
            const StreamAllocation allocation = stream(size, m_UniformAlignment);
            if (!allocation.Buffer)
            {
                return false;
            }
            std::memset(allocation.Pointer, 0, size);
            std::memcpy(allocation.Pointer, data.Bytes.data(), data.Bytes.size());
            last = { data.Version, allocation.Buffer, allocation.Offset, size };
            return true;
        };
        if (!streamUniforms(call.VertexUniforms, m_VertexUniforms) || !streamUniforms(call.FragmentUniforms, m_FragmentUniforms))
        {
            return;
        }
        key.VertexUniforms = m_VertexUniforms.Buffer;
        key.VertexRange = m_VertexUniforms.Size;
        key.FragmentUniforms = m_FragmentUniforms.Buffer;
        key.FragmentRange = m_FragmentUniforms.Size;
        const VkDescriptorSet set = descriptorSet(key);
        if (!set)
        {
            return;
        }

        const VkCommandBuffer commands = m_Frame->Commands;
        if (drawPipeline != m_BoundPipeline)
        {
            vk.vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, drawPipeline);
            m_BoundPipeline = drawPipeline;
        }
        const std::array<std::uint32_t, 2> uniformOffsets{ static_cast<std::uint32_t>(m_VertexUniforms.Offset), static_cast<std::uint32_t>(m_FragmentUniforms.Offset) };
        vk.vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_PipelineLayout, 0, 1, &set, static_cast<std::uint32_t>(uniformOffsets.size()), uniformOffsets.data());
        if (call.Pipeline.BindingCount)
        {
            vk.vkCmdBindVertexBuffers(commands, 0, call.Pipeline.BindingCount, vertexBuffers.data(), vertexOffsets.data());
        }

        const DrawState& state = call.State;
        const VkViewport viewport{
            .x = static_cast<float>(state.Viewport.X),
            .y = static_cast<float>(state.Viewport.Y),
            .width = static_cast<float>(state.Viewport.Width),
            .height = static_cast<float>(state.Viewport.Height),
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        vk.vkCmdSetViewport(commands, 0, 1, &viewport);
        // Scissors cannot start left of or above the target.
        const std::int64_t left = std::max<std::int64_t>(state.Scissor.X, 0);
        const std::int64_t top = std::max<std::int64_t>(state.Scissor.Y, 0);
        const std::int64_t right = std::max<std::int64_t>(std::int64_t(state.Scissor.X) + state.Scissor.Width, left);
        const std::int64_t bottom = std::max<std::int64_t>(std::int64_t(state.Scissor.Y) + state.Scissor.Height, top);
        const VkRect2D scissor{
            { static_cast<std::int32_t>(left), static_cast<std::int32_t>(top) },
            { static_cast<std::uint32_t>(right - left), static_cast<std::uint32_t>(bottom - top) },
        };
        vk.vkCmdSetScissor(commands, 0, 1, &scissor);
        vk.vkCmdSetCullMode(commands, vulkanCull(state.Cull));
        vk.vkCmdSetFrontFace(commands, state.Front == FrontFace::Clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE);
        vk.vkCmdSetDepthTestEnable(commands, state.DepthTest ? VK_TRUE : VK_FALSE);
        vk.vkCmdSetDepthWriteEnable(commands, state.DepthWrite ? VK_TRUE : VK_FALSE);
        vk.vkCmdSetDepthCompareOp(commands, vulkanCompare(state.DepthCompare));
        vk.vkCmdSetDepthBiasEnable(commands, state.DepthBias ? VK_TRUE : VK_FALSE);
        vk.vkCmdSetDepthBias(commands, state.DepthBiasConstant, 0.0f, state.DepthBiasSlope);
        const StencilState& stencil = state.Stencil;
        vk.vkCmdSetStencilTestEnable(commands, stencil.Enable ? VK_TRUE : VK_FALSE);
        vk.vkCmdSetStencilOp(commands, VK_STENCIL_FACE_FRONT_AND_BACK, vulkanStencil(stencil.Fail), vulkanStencil(stencil.Pass), vulkanStencil(stencil.DepthFail), vulkanCompare(stencil.Compare));
        vk.vkCmdSetStencilCompareMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, stencil.CompareMask);
        vk.vkCmdSetStencilWriteMask(commands, VK_STENCIL_FACE_FRONT_AND_BACK, stencil.WriteMask);
        vk.vkCmdSetStencilReference(commands, VK_STENCIL_FACE_FRONT_AND_BACK, stencil.Reference);
        vk.vkCmdSetBlendConstants(commands, state.BlendConstant.data());

        if (indices.Buffer)
        {
            vk.vkCmdBindIndexBuffer(commands, indices.Buffer, indices.Offset, call.WideIndices ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
            vk.vkCmdDrawIndexed(commands, call.Count, 1, 0, 0, 0);
        }
        else
        {
            vk.vkCmdDraw(commands, call.Count, 1, 0, 0);
        }
    }
}
