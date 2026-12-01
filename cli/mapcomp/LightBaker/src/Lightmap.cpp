//
// Created by NBT22 on 11/16/26.
//

#include "Lightmap.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <glslang/Public/ShaderLang.h>
#include <libassets/type/MapVertex.h>
#include <libassets/util/LightmapHelpers.hpp>
#include <luna/lunaBuffer.h>
#include <luna/lunaCommandBuffer.h>
#include <luna/lunaDevice.h>
#include <luna/lunaImage.h>
#include <luna/lunaTypes.h>
#include <vector>
#include <volk.h>
#include <vulkan/vulkan_core.h>
#include "Scene.hpp"
#include "VulkanContext.hpp"

Lightmap::Lightmap(const VulkanContext &context, const glm::uvec2 size): context(context), size(size)
{
    const LunaBufferCreationInfo lightmapCreationInfo = {
        .size = size.x * size.y * sizeof(float16_t) * 4,
        .alignment = context.physicalDeviceProperties.properties.limits.minTexelBufferOffsetAlignment,
        .memoryType = LUNA_MEMORY_TYPE_HOST_CACHED,
        .additionalUsageFlags = VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
    };
    if (!CheckResult(lunaCreateBuffer(context.device, &lightmapCreationInfo, &buffer)))
    {
        buffer = LUNA_NULL_HANDLE;
        return;
    }
    if (!CheckResult(lunaFillBuffer(context.device, context.commandBuffer, buffer, 0)))
    {
        lunaDestroyBuffer(buffer);
        buffer = LUNA_NULL_HANDLE;
        return;
    }
    const VkBufferViewCreateInfo bufferViewCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO,
        .buffer = lunaGetVkBuffer(buffer),
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .offset = lunaGetBufferOffset(buffer),
        .range = lunaGetBufferSize(buffer),
    };
    if (!CheckResult(vkCreateBufferView(lunaGetVkDevice(context.device), &bufferViewCreateInfo, nullptr, &bufferView)))
    {
        lunaDestroyBuffer(buffer);
        buffer = LUNA_NULL_HANDLE;
        bufferView = LUNA_NULL_HANDLE;
        return;
    }
}

bool Lightmap::LoadScene(const Scene &scene)
{
    static constexpr size_t ATTACHMENT_COUNT = 3;

    const VkDevice vkDevice = lunaGetVkDevice(context.device);
    const VkCommandBuffer vkCommandBuffer = lunaGetVkCommandBuffer(context.commandBuffer);

    static constexpr VkAttachmentDescription LUXEL_INFORMATION_ATTACHMENT_DESCRIPTION = {
        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
        .finalLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    static constexpr VkAttachmentDescription LUXEL_ALBEDO_ATTACHMENT_DESCRIPTION = {
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
        .finalLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    static constexpr std::array<VkAttachmentDescription, ATTACHMENT_COUNT> ATTACHMENT_DESCRIPTIONS = {
        LUXEL_INFORMATION_ATTACHMENT_DESCRIPTION,
        LUXEL_INFORMATION_ATTACHMENT_DESCRIPTION,
        LUXEL_ALBEDO_ATTACHMENT_DESCRIPTION,
    };
    static constexpr std::array<VkAttachmentReference, ATTACHMENT_COUNT> ATTACHMENT_REFERENCES = {
        VkAttachmentReference{
            .attachment = 0,
            .layout = VK_IMAGE_LAYOUT_GENERAL,
        },
        VkAttachmentReference{
            .attachment = 1,
            .layout = VK_IMAGE_LAYOUT_GENERAL,
        },
        VkAttachmentReference{
            .attachment = 2,
            .layout = VK_IMAGE_LAYOUT_GENERAL,
        },
    };
    static constexpr VkSubpassDescription SUBPASS = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = ATTACHMENT_REFERENCES.size(),
        .pColorAttachments = ATTACHMENT_REFERENCES.data(),
    };
    static constexpr VkSubpassDependency DEPENDENCY = {
        .srcSubpass = VK_SUBPASS_EXTERNAL,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };
    static constexpr VkRenderPassCreateInfo RENDER_PASS_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = ATTACHMENT_DESCRIPTIONS.size(),
        .pAttachments = ATTACHMENT_DESCRIPTIONS.data(),
        .subpassCount = 1,
        .pSubpasses = &SUBPASS,
        .dependencyCount = 1,
        .pDependencies = &DEPENDENCY,
    };
    VkRenderPass renderPass{};
    if (!CheckResult(vkCreateRenderPass(vkDevice, &RENDER_PASS_CREATE_INFO, nullptr, &renderPass)))
    {
        return false;
    }

    const LunaImageWriteInfo writeInfo = {
        .destinationStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .destinationAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        .submitInfo = &context.submitInfo,
    };
    static constexpr LunaSamplerCreationInfo SAMPLER_CREATION_INFO{};
    const LunaImageCreationInfo luxelInformationImageCreateInfo = {
        .format = VK_FORMAT_R32G32B32A32_SFLOAT,
        .width = size.x,
        .height = size.y,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
        .queueFamilyIndexCount = 1,
        .queueFamilyIndices = &context.queueFamilyIndex,
        .layout = VK_IMAGE_LAYOUT_GENERAL,
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .writeInfo = writeInfo,
        .samplerCreationInfo = &SAMPLER_CREATION_INFO,
    };
    if (!CheckResult(lunaCreateImage(context.device,
                                     context.commandBuffer,
                                     &luxelInformationImageCreateInfo,
                                     &luxelPositionsImage)))
    {
        return false;
    }
    if (!CheckResult(lunaCreateImage(context.device,
                                     context.commandBuffer,
                                     &luxelInformationImageCreateInfo,
                                     &luxelNormalsImage)))
    {
        return false;
    }
    const LunaImageCreationInfo luxelAlbedosImageCreateInfo = {
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .width = size.x,
        .height = size.y,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT,
        .queueFamilyIndexCount = 1,
        .queueFamilyIndices = &context.queueFamilyIndex,
        .layout = VK_IMAGE_LAYOUT_GENERAL,
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .writeInfo = writeInfo,
        .samplerCreationInfo = &SAMPLER_CREATION_INFO,
    };
    if (!CheckResult(lunaCreateImage(context.device,
                                     context.commandBuffer,
                                     &luxelAlbedosImageCreateInfo,
                                     &luxelAlbedosImage)))
    {
        return false;
    }

    const std::array<VkImageView, ATTACHMENT_COUNT> attachmentImageViews = {
        lunaGetVkImageView(luxelPositionsImage),
        lunaGetVkImageView(luxelNormalsImage),
        lunaGetVkImageView(luxelAlbedosImage),
    };
    const VkFramebufferCreateInfo framebufferCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = renderPass,
        .attachmentCount = attachmentImageViews.size(),
        .pAttachments = attachmentImageViews.data(),
        .width = size.x,
        .height = size.y,
        .layers = 1,
    };
    VkFramebuffer framebuffer{};
    if (!CheckResult(vkCreateFramebuffer(vkDevice, &framebufferCreateInfo, nullptr, &framebuffer)))
    {
        return false;
    }

    const VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &context.texturesDescriptorSetLayout,
    };
    VkPipelineLayout graphicsPipelineLayout{};
    if (!CheckResult(vkCreatePipelineLayout(vkDevice, &pipelineLayoutCreateInfo, nullptr, &graphicsPipelineLayout)))
    {
        return false;
    }

    const VkShaderModule vertexShaderModule = context.GenerateShaderModule("assets/shaders/lightmap/"
                                                                           "precompute_luxel_information.vert",
                                                                           EShLangVertex);
    if (vertexShaderModule == VK_NULL_HANDLE)
    {
        return false;
    }
    const VkShaderModule fragmentShaderModule = context.GenerateShaderModule("assets/shaders/lightmap/"
                                                                             "precompute_luxel_information.frag",
                                                                             EShLangFragment);
    if (fragmentShaderModule == VK_NULL_HANDLE)
    {
        return false;
    }

    const std::array shaderStages = {
        VkPipelineShaderStageCreateInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vertexShaderModule,
            .pName = "main",
        },
        VkPipelineShaderStageCreateInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = fragmentShaderModule,
            .pName = "main",
        },
    };
    static constexpr VkVertexInputBindingDescription VERTEX_INPUT_BINDING_DESCRIPTION = {
        .stride = sizeof(MapVertex),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    static constexpr std::array VERTEX_INPUT_ATTRIBUTE_DESCRIPTIONS = {
        VkVertexInputAttributeDescription{
            .location = 0,
            .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(MapVertex, position),
        },
        VkVertexInputAttributeDescription{
            .location = 1,
            .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(MapVertex, uv),
        },
        VkVertexInputAttributeDescription{
            .location = 2,
            .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(MapVertex, lightmapUv),
        },
        VkVertexInputAttributeDescription{
            .location = 3,
            .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(MapVertex, normal),
        },
        VkVertexInputAttributeDescription{
            .location = 4,
            .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(MapVertex, textureIndex),
        },
        VkVertexInputAttributeDescription{
            .location = 5,
            .format = VK_FORMAT_R32_SFLOAT,
            .offset = offsetof(MapVertex, emissive),
        },
    };
    static constexpr VkPipelineVertexInputStateCreateInfo VERTEX_INPUT_STATE_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &VERTEX_INPUT_BINDING_DESCRIPTION,
        .vertexAttributeDescriptionCount = VERTEX_INPUT_ATTRIBUTE_DESCRIPTIONS.size(),
        .pVertexAttributeDescriptions = VERTEX_INPUT_ATTRIBUTE_DESCRIPTIONS.data(),
    };
    static constexpr VkPipelineInputAssemblyStateCreateInfo INPUT_ASSEMBLY_STATE_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    const VkViewport viewport = {
        .width = static_cast<float>(size.x),
        .height = static_cast<float>(size.y),
        .maxDepth = 1.0f,
    };
    const VkRect2D scissors = {
        .extent = VkExtent2D{.width = size.x, .height = size.y},
    };
    const VkPipelineViewportStateCreateInfo viewportStateCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .pViewports = &viewport,
        .scissorCount = 1,
        .pScissors = &scissors,
    };
    static constexpr VkPipelineRasterizationStateCreateInfo RASTERIZATION_STATE_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1,
    };
    static constexpr VkPipelineMultisampleStateCreateInfo MULTISAMPLE_STATE_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    static constexpr VkPipelineDepthStencilStateCreateInfo DEPTH_STENCIL_STATE_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
    };
    static constexpr VkPipelineColorBlendAttachmentState COLOR_BLEND_ATTACHMENT = {
        .blendEnable = VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
                          VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT |
                          VK_COLOR_COMPONENT_A_BIT,
    };
    static constexpr std::array<VkPipelineColorBlendAttachmentState, ATTACHMENT_COUNT> COLOR_BLEND_ATTACHMENTS = {
        COLOR_BLEND_ATTACHMENT,
        COLOR_BLEND_ATTACHMENT,
        COLOR_BLEND_ATTACHMENT,
    };
    static constexpr VkPipelineColorBlendStateCreateInfo COLOR_BLEND_STATE_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = COLOR_BLEND_ATTACHMENTS.size(),
        .pAttachments = COLOR_BLEND_ATTACHMENTS.data(),
    };
    const VkGraphicsPipelineCreateInfo graphicsPipelineCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = shaderStages.size(),
        .pStages = shaderStages.data(),
        .pVertexInputState = &VERTEX_INPUT_STATE_CREATE_INFO,
        .pInputAssemblyState = &INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .pViewportState = &viewportStateCreateInfo,
        .pRasterizationState = &RASTERIZATION_STATE_CREATE_INFO,
        .pMultisampleState = &MULTISAMPLE_STATE_CREATE_INFO,
        .pDepthStencilState = &DEPTH_STENCIL_STATE_CREATE_INFO,
        .pColorBlendState = &COLOR_BLEND_STATE_CREATE_INFO,
        .layout = graphicsPipelineLayout,
        .renderPass = renderPass,
    };
    VkPipeline graphicsPipeline{};
    if (!CheckResult(vkCreateGraphicsPipelines(vkDevice,
                                               VK_NULL_HANDLE,
                                               1,
                                               &graphicsPipelineCreateInfo,
                                               nullptr,
                                               &graphicsPipeline)))
    {
        return false;
    }

    if (!CheckResult(lunaBeginSingleUseCommandBuffer(context.device, context.commandBuffer)))
    {
        return false;
    }
    static constexpr std::array<VkClearValue, ATTACHMENT_COUNT> CLEAR_VALUES{};
    const VkRenderPassBeginInfo renderPassBeginInfo = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = renderPass,
        .framebuffer = framebuffer,
        .renderArea = VkRect2D{.extent = VkExtent2D{.width = size.x, .height = size.y}},
        .clearValueCount = CLEAR_VALUES.size(),
        .pClearValues = CLEAR_VALUES.data(),
    };
    vkCmdBeginRenderPass(vkCommandBuffer, &renderPassBeginInfo, VK_SUBPASS_CONTENTS_INLINE);

    vkCmdBindPipeline(vkCommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline);

    const VkBuffer vkVertexBuffer = lunaGetVkBuffer(scene.BrushesVertexBuffer());
    const VkDeviceSize vertexBufferOffset = lunaGetBufferOffset(scene.BrushesVertexBuffer());
    vkCmdBindVertexBuffers(vkCommandBuffer, 0, 1, &vkVertexBuffer, &vertexBufferOffset);
    vkCmdBindIndexBuffer(vkCommandBuffer,
                         lunaGetVkBuffer(scene.BrushesIndexBuffer()),
                         lunaGetBufferOffset(scene.BrushesIndexBuffer()),
                         VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(vkCommandBuffer,
                            VK_PIPELINE_BIND_POINT_GRAPHICS,
                            graphicsPipelineLayout,
                            0,
                            1,
                            &context.texturesDescriptorSet,
                            0,
                            nullptr);
    vkCmdDrawIndexed(vkCommandBuffer, scene.BrushesIndexCount(), 1, 0, 0, 0);

    vkCmdEndRenderPass(vkCommandBuffer);

    return CheckResult(lunaEndAndSubmitCommandBuffer(context.device, context.commandBuffer, &context.submitInfo));
}

void Lightmap::WriteToDescriptorSet(const VkDescriptorSet &descriptorSet, const uint32_t bindingIndex) const
{
    const VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = descriptorSet,
        .dstBinding = bindingIndex,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
        .pTexelBufferView = &bufferView,
    };
    vkUpdateDescriptorSets(lunaGetVkDevice(context.device), 1, &write, 0, nullptr);
}

void Lightmap::AddPadding(std::vector<uint16_t> &output) const
{
    static_assert(2 <= LightmapHelpers::LIGHTMAP_PADDING,
                  "Padding does not work correctly with fewer than two luxels of padding.");

    lunaDeviceWaitIdle(context.device);

    float16_t *lightmapData = static_cast<float16_t *>(lunaGetBufferDataPointer(buffer));

    output.clear();
    output.resize(size.x * size.y * 4);
    std::copy_n(reinterpret_cast<const uint16_t *>(lightmapData), output.size(), output.data());
    float16_t *outputData = reinterpret_cast<float16_t *>(output.data());

    const uint32_t lightmapWidthChannelCount = size.x * 4;
    for (uint32_t i = 3; i < lightmapWidthChannelCount * (size.y - LightmapHelpers::LIGHTMAP_PADDING); i += 4)
    {
        float16_t *edgeLuxel; // NOLINT(*-init-variables)
        std::array<float16_t, 4> color; // NOLINT(*-pro-type-member-init)
        const float16_t currentLuxelAlpha = lightmapData[i];
        if (IsZero(currentLuxelAlpha) &&
            NonZero(lightmapData[i + LightmapHelpers::LIGHTMAP_PADDING * lightmapWidthChannelCount]))
        {
            // We've detected that there is a luxel with vertical padding that potentially ends at our current luxel

            bool hasFullPadding = true;
            for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING - 1; j > 0; j--)
            {
                if (NonZero(lightmapData[i + j * lightmapWidthChannelCount]))
                {
                    hasFullPadding = false;
                    break;
                }
            }

            if (hasFullPadding)
            {
                edgeLuxel = &outputData[i + LightmapHelpers::LIGHTMAP_PADDING * lightmapWidthChannelCount - 3];
                std::copy_n(&lightmapData[i + LightmapHelpers::LIGHTMAP_PADDING * lightmapWidthChannelCount - 3],
                            4,
                            color.data());
                for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING; j > 0; j--)
                {
                    std::copy_n(color.data(), 4, edgeLuxel - j * lightmapWidthChannelCount);
                }
            }
        } else if (NonZero(currentLuxelAlpha) && IsZero(lightmapData[i + lightmapWidthChannelCount]))
        {
            // We've detected that our current luxel is the bottom edge

            edgeLuxel = &outputData[i - 3];

            std::copy_n(&lightmapData[i - 3], 4, color.data());

            // We assume that there is sufficient padding, to save time on checking
            for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING; j > 0; j--)
            {
                std::copy_n(color.data(), 4, edgeLuxel + j * lightmapWidthChannelCount);
            }
        }

        if (IsZero(currentLuxelAlpha) && NonZero(lightmapData[i + LightmapHelpers::LIGHTMAP_PADDING * 4]))
        {
            // We've detected that there is a luxel with horizontal padding that potentially ends at our current luxel

            bool hasFullPadding = true;
            for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING - 1; j > 0; j--)
            {
                if (NonZero(lightmapData[i + j * 4]))
                {
                    hasFullPadding = false;
                    break;
                }
            }

            if (hasFullPadding)
            {
                bool topCorner = IsZero(lightmapData[i +
                                                     LightmapHelpers::LIGHTMAP_PADDING * 4 -
                                                     lightmapWidthChannelCount]);
                if (topCorner)
                {
                    for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING; j > 0; j--)
                    {
                        for (uint32_t k = 0; k <= LightmapHelpers::LIGHTMAP_PADDING; k++)
                        {
                            if (NonZero(lightmapData[i - j * lightmapWidthChannelCount + k * 4]))
                            {
                                topCorner = false;
                                break;
                            }
                        }
                    }
                }
                bool bottomCorner = IsZero(lightmapData[i +
                                                        LightmapHelpers::LIGHTMAP_PADDING * 4 +
                                                        lightmapWidthChannelCount]);
                if (bottomCorner)
                {
                    for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING; j > 0; j--)
                    {
                        for (uint32_t k = 0; k <= LightmapHelpers::LIGHTMAP_PADDING; k++)
                        {
                            if (NonZero(lightmapData[i + j * lightmapWidthChannelCount + k * 4]))
                            {
                                bottomCorner = false;
                                break;
                            }
                        }
                    }
                }

                edgeLuxel = &outputData[i + LightmapHelpers::LIGHTMAP_PADDING * 4 - 3];
                std::copy_n(&lightmapData[i + LightmapHelpers::LIGHTMAP_PADDING * 4 - 3], 4, color.data());
                for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING; j > 0; j--)
                {
                    std::copy_n(color.data(), 4, edgeLuxel - j * 4);
                    if (topCorner)
                    {
                        for (uint32_t k = LightmapHelpers::LIGHTMAP_PADDING; k > 0; k--)
                        {
                            std::copy_n(color.data(), 4, edgeLuxel - j * lightmapWidthChannelCount - k * 4);
                        }
                    }
                    if (bottomCorner)
                    {
                        for (uint32_t k = LightmapHelpers::LIGHTMAP_PADDING; k > 0; k--)
                        {
                            std::copy_n(color.data(), 4, edgeLuxel + j * lightmapWidthChannelCount - k * 4);
                        }
                    }
                }
            }
        } else if (NonZero(currentLuxelAlpha) && IsZero(lightmapData[i + 4]))
        {
            // We've detected that our current luxel is the right edge

            bool topCorner = IsZero(lightmapData[i +
                                                 LightmapHelpers::LIGHTMAP_PADDING * 4 -
                                                 lightmapWidthChannelCount]);
            if (topCorner)
            {
                for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING; j > 0; j--)
                {
                    for (uint32_t k = 0; k <= LightmapHelpers::LIGHTMAP_PADDING; k++)
                    {
                        if (NonZero(lightmapData[i - j * lightmapWidthChannelCount + k * 4]))
                        {
                            topCorner = false;
                            break;
                        }
                    }
                }
            }
            bool bottomCorner = IsZero(lightmapData[i +
                                                    LightmapHelpers::LIGHTMAP_PADDING * 4 +
                                                    lightmapWidthChannelCount]);
            if (bottomCorner)
            {
                for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING; j > 0; j--)
                {
                    for (uint32_t k = 0; k <= LightmapHelpers::LIGHTMAP_PADDING; k++)
                    {
                        if (NonZero(lightmapData[i + j * lightmapWidthChannelCount + k * 4]))
                        {
                            bottomCorner = false;
                            break;
                        }
                    }
                }
            }

            edgeLuxel = &outputData[i - 3];
            std::copy_n(&lightmapData[i - 3], 4, color.data());

            // We assume that there is sufficient padding, to save time on checking
            for (uint32_t j = LightmapHelpers::LIGHTMAP_PADDING; j > 0; j--)
            {
                std::copy_n(color.data(), 4, edgeLuxel + j * 4);
                if (topCorner)
                {
                    for (uint32_t k = LightmapHelpers::LIGHTMAP_PADDING; k > 0; k--)
                    {
                        std::copy_n(color.data(), 4, edgeLuxel - j * lightmapWidthChannelCount + k * 4);
                    }
                }
                if (bottomCorner)
                {
                    for (uint32_t k = LightmapHelpers::LIGHTMAP_PADDING; k > 0; k--)
                    {
                        std::copy_n(color.data(), 4, edgeLuxel + j * lightmapWidthChannelCount + k * 4);
                    }
                }
            }
        }
    }
}

glm::uvec2 Lightmap::Size() const
{
    return size;
}

LunaImage Lightmap::PositionsImage() const
{
    return luxelPositionsImage;
}

LunaImage Lightmap::NormalsImage() const
{
    return luxelNormalsImage;
}

LunaImage Lightmap::AlbedosImage() const
{
    return luxelAlbedosImage;
}
