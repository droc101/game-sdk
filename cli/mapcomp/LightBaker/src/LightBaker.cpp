//
// Created by NBT22 on 3/20/26.
//

#include "LightBaker.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <glslang/Public/ShaderLang.h>
#include <libassets/util/Error.h>
#include <libassets/util/Logger.h>
#include <libassets/util/ShaderCompiler.h>
#include <luna/luna.h>
#include <luna/lunaBuffer.h>
#include <luna/lunaCommandBuffer.h>
#include <luna/lunaDevice.h>
#include <luna/lunaImage.h>
#include <luna/lunaTypes.h>
#include <utility>
#include <vector>
#include <volk.h>
#include <vulkan/vulkan_core.h>
#include "Light.h"
#include "NsightManager.h"
#include "RenderdocManager.h"
#include "ShaderLight.hpp"
#include "VulkanContext.hpp"

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/rotate_vector.hpp>

namespace
{
constexpr uint32_t MAX_DISPATCH_DIMENSION = 1u << 8u;

namespace Concepts
{
    template<typename T> concept LunaDescriptorSetLayoutBindingPair = std::__is_pair<T> &&
                                                                      std::same_as<typename T::first_type,
                                                                                   VkDescriptorType> &&
                                                                      std::same_as<typename T::second_type::value_type,
                                                                                   const char *>;
    template<typename T> concept VkDescriptorSetLayoutBindingPair = std::__is_pair<T> &&
                                                                    std::same_as<typename T::first_type,
                                                                                 VkDescriptorType> &&
                                                                    (std::same_as<typename T::second_type,
                                                                                  VkShaderStageFlagBits> ||
                                                                     std::same_as<typename T::second_type,
                                                                                  VkShaderStageFlags> ||
                                                                     std::same_as<typename T::second_type, int>);
} // namespace Concepts

template<typename... T> class SpecializationMapEntries: public std::array<VkSpecializationMapEntry, sizeof...(T)>
{
    public:
        constexpr SpecializationMapEntries()
        {
            size_t index = 0;

            auto addEntry = [&index, this]<typename Type> {
                this->at(index) = VkSpecializationMapEntry{
                    .constantID = static_cast<uint32_t>(index),
                    .offset = index == 0 ? 0
                                         : static_cast<uint32_t>(this->at(index - 1).offset + this->at(index - 1).size),
                    .size = sizeof(Type),
                };
                index++;
            };
            (addEntry.template operator()<T>(), ...);
        }
};

template<typename... T> class DescriptorSetLayoutBindings
{
    public:
        explicit constexpr DescriptorSetLayoutBindings(const T &...) = delete;
};
template<Concepts::VkDescriptorSetLayoutBindingPair... T> class DescriptorSetLayoutBindings<T...>
    : public std::array<VkDescriptorSetLayoutBinding, sizeof...(T)>
{
    public:
        explicit constexpr DescriptorSetLayoutBindings(const T &...bindings)
        {
            size_t index = 0;

            auto addEntry = [&index, this]<typename Type>(const Type &binding) {
                this->at(index) = VkDescriptorSetLayoutBinding{
                    .binding = static_cast<uint32_t>(index),
                    .descriptorType = binding.first,
                    .descriptorCount = 1,
                    .stageFlags = static_cast<VkShaderStageFlags>(binding.second),
                };
                index++;
            };
            (addEntry(bindings), ...);
        }
};
} // namespace

LightBaker::LightBaker(VulkanContext &context,
                       Scene scene,
                       const glm::uvec2 lightmapSize,
                       const uint32_t bounceCount,
                       const uint32_t sampleCount):
    context(context),
    scene(std::move(scene)),
    lightmapSize(lightmapSize),
    bounceCount(bounceCount),
    sampleCount(sampleCount),
    tlas(context),
    lightmaps(context, lightmapSize)
{
    if (!this->scene.IsValid())
    {
        valid = false;
        return;
    }

    if (enableRenderdocCapture)
    {
        enableRenderdocCapture = RenderdocManager::InitRenderdoc();
    }
    if (enableNsightCapture)
    {
        enableNsightCapture = NsightManager::InitNsight();
    }

    std::vector<ShaderLight> shaderLights;
    shaderLights.reserve(this->scene.Lights().size());
    for (const Light &light: this->scene.Lights())
    {
        shaderLights.emplace_back(context, light);
    }

    const VkDeviceSize lightsBufferSize = shaderLights.size() * sizeof(ShaderLight);
    const LunaBufferCreationInfo lightsBufferCreationInfo = {
        .size = lightsBufferSize,
        .alignment = context.physicalDeviceProperties.properties.limits.minStorageBufferOffsetAlignment,
        .memoryType = LUNA_MEMORY_TYPE_DEVICE_LOCAL,
    };
    if (!CheckResult(lunaCreateBuffer(context.device, &lightsBufferCreationInfo, &lightsBuffer)))
    {
        valid = false;
        return;
    }

    const LunaBufferWriteInfo lightsBufferWriteInfo = {
        .size = lightsBufferSize,
        .data = shaderLights.data(),
        .sourceStageMask = VK_PIPELINE_STAGE_2_NONE,
        .sourceAccessMask = VK_ACCESS_2_NONE,
        .destinationStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
        .destinationAccessMask = VK_ACCESS_2_SHADER_READ_BIT,
    };
    if (!CheckResult(lunaWriteDataToBuffer(context.device,
                                           context.commandBuffer,
                                           lightsBuffer,
                                           &lightsBufferWriteInfo)))
    {
        valid = false;
        return;
    }

    if (!this->scene.Build(context))
    {
        valid = false;
        return;
    }

    if (!lightmaps.LoadScene(this->scene))
    {
        valid = false;
        return;
    }

    if (!CacheEmissiveLuxelIndices())
    {
        valid = false;
        return;
    }

    Logger::Verbose("{} Emissive luxels in lightmap",
                    *static_cast<const uint32_t *>(lunaGetBufferDataPointer(emissiveLuxelIndicesBuffer)));

    if (!this->scene.CreateBLAS(context, bottomLevelAccelerationStructures))
    {
        valid = false;
        return;
    }
    if (!CreateTLAS())
    {
        valid = false;
        return;
    }
    if (!CreateAndWriteDescriptorSet())
    {
        valid = false;
        return;
    }
    if (!CreateGlobalIlluminationPipeline())
    {
        valid = false;
        return;
    }

    valid = true;
}

// TODO return an Error from this now that they can contain more details
bool LightBaker::Bake(std::vector<uint16_t> &pixelData, std::vector<uint16_t> &indirectLightingPixelData)
{
    if (!IsValid())
    {
        return false;
    }

    if (enableRenderdocCapture)
    {
        RenderdocManager::StartCapture("bake");
    }
    if (context.frameBoundaryEnabled)
    {
        NsightManager::StartCapture();
        if (!context.SubmitFrameBoundary())
        {
            return false;
        }
    }
    const uint64_t luxelCount = lightmapSize.x * lightmapSize.y;
    const uint32_t width = std::min(luxelCount, uint64_t{MAX_DISPATCH_DIMENSION});
    const uint32_t height = std::min(std::max(luxelCount / width, uint64_t{1}), uint64_t{MAX_DISPATCH_DIMENSION});
    const uint32_t iterations = std::max(luxelCount / width / height, uint64_t{1});
    const uint32_t perLuxelBounceIterations = sampleCount / SAMPLES_PER_THREAD;
    const float totalBounceDispatches = static_cast<float>(iterations * perLuxelBounceIterations * bounceCount);
    const float totalDispatches = static_cast<float>(2 * iterations) + totalBounceDispatches;


    if (!CreateDirectLightingPipeline(VK_FALSE))
    {
        return false;
    }

    uint32_t nextPercentLog = 10;
    for (uint32_t iteration = 0; iteration < iterations; iteration++)
    {
        const float percentDone = static_cast<float>(100 * iteration) / totalDispatches;
        if (percentDone > static_cast<float>(nextPercentLog))
        {
            Logger::Info("Baking lighting {}%...", nextPercentLog);
            nextPercentLog = (static_cast<uint32_t>(percentDone) / 10 + 1) * 10;
        }
        if (!SingleBakeIteration(width, height, width * height * iteration, 0, true))
        {
            return false;
        }
    }
    for (uint32_t bounce = 0; bounce < bounceCount; bounce++)
    {
        lunaDeviceWaitIdle(context.device);
        lightmaps.at(2).WriteToDescriptorSet(descriptorSet, bounce % 2 + 2);
        lightmaps.at(1).WriteToDescriptorSet(descriptorSet, (bounce + 1) % 2 + 2);

        for (uint32_t iteration = 0; iteration < iterations; iteration++)
        {
            lunaDeviceWaitIdle(context.device);
            for (uint32_t perLuxelIteration = 0; perLuxelIteration < perLuxelBounceIterations; perLuxelIteration++)
            {
                const float percentDone = static_cast<float>(100 * (iterations +
                                                                    bounce * iterations * perLuxelBounceIterations +
                                                                    iteration * perLuxelBounceIterations +
                                                                    perLuxelIteration)) /
                                          totalDispatches;
                if (percentDone > static_cast<float>(nextPercentLog))
                {
                    Logger::Info("Baking lighting {}%...", nextPercentLog);
                    nextPercentLog = (static_cast<uint32_t>(percentDone) / 10 + 1) * 10;
                }
                if (!SingleBakeIteration(width,
                                         height,
                                         width * height * iteration,
                                         perLuxelIteration * SAMPLES_PER_THREAD,
                                         false))
                {
                    return false;
                }
            }
        }
    }

    lightmaps.at(0).AddPadding(indirectLightingPixelData);

    if (!CreateDirectLightingPipeline(VK_TRUE))
    {
        return false;
    }
    for (uint32_t iteration = 0; iteration < iterations; iteration++)
    {
        const float percentDone = 100 *
                                  (static_cast<float>(iterations + iteration) + totalBounceDispatches) /
                                  totalDispatches;
        if (percentDone > static_cast<float>(nextPercentLog))
        {
            Logger::Info("Baking lighting {}%...", nextPercentLog);
            nextPercentLog = (static_cast<uint32_t>(percentDone) / 10 + 1) * 10;
        }
        if (!SingleBakeIteration(width, height, width * height * iteration, 0, true))
        {
            return false;
        }
    }

    if (context.frameBoundaryEnabled)
    {
        if (!context.SubmitFrameBoundary())
        {
            return false;
        }
        NsightManager::EndCapture();
    }
    if (enableRenderdocCapture)
    {
        RenderdocManager::EndCapture();
    }

    lightmaps.at(0).AddPadding(pixelData);

#ifdef INVALID_PRESENT_FOR_CAPTURING
    static constexpr VkPresentInfoKHR PRESENT_INFO = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
    };
    vkQueuePresentKHR(queue, &PRESENT_INFO);
#endif

    return true;
}

bool LightBaker::IsValid() const
{
    return valid;
}

// TODO: This function is a bit of a mess of spaghetti
bool LightBaker::CacheEmissiveLuxelIndices()
{
    std::vector<uint32_t> spirv{};
    static constexpr const char *PATH_STRING = "assets/shaders/lightmap/cache_emissive_luxel_indices.comp";
    ShaderCompiler shaderCompiler(PATH_STRING, EShLangCompute, true, VulkanContext::SHADER_DEBUG_INFO);
    if (shaderCompiler.Compile(spirv).Failed())
    {
        Logger::Error("Error compiling shader {}!", PATH_STRING);
        Logger::Info("{}", shaderCompiler.GetErrorMessage());
        return false;
    }
    const LunaSpirvShaderModuleCreationInfo spirvShaderModuleCreationInfo = {
        .size = spirv.size() * sizeof(uint32_t),
        .spirv = spirv.data(),
    };
    const LunaShaderModuleCreationInfo shaderModuleCreationInfo = {
        .creationInfoType = LUNA_SHADER_MODULE_CREATION_INFO_TYPE_SPIRV,
        .creationInfoUnion = LunaShaderModuleCreationInfoTypeUnion{.spirv = spirvShaderModuleCreationInfo},
    };
    LunaShaderModule shaderModule{};
    if (!CheckResult(lunaCreateShaderModule(context.device, &shaderModuleCreationInfo, &shaderModule)))
    {
        return false;
    }
    static constexpr SpecializationMapEntries<uint32_t> SPECIALIZATION_MAP_ENTRIES{};
    const VkSpecializationInfo specializationInfo = {
        .mapEntryCount = SPECIALIZATION_MAP_ENTRIES.size(),
        .pMapEntries = SPECIALIZATION_MAP_ENTRIES.data(),
        .dataSize = sizeof(lightmapSize.x),
        .pData = &lightmapSize.x,
    };
    const LunaPipelineShaderStageCreationInfo shaderStageCreationInfo = {
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        .module = shaderModule,
        .specializationInfo = &specializationInfo,
    };
    static constexpr std::array DESCRIPTOR_SET_LAYOUT_BINDINGS = {
        LunaDescriptorSetLayoutBinding{
            .bindingName = "Luxel Normals",
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        },
        LunaDescriptorSetLayoutBinding{
            .bindingName = "Emissive Luxel Indices",
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        },
    };
    static constexpr LunaDescriptorSetLayoutCreationInfo DESCRIPTOR_SET_LAYOUT_CREATION_INFO = {
        .bindingCount = DESCRIPTOR_SET_LAYOUT_BINDINGS.size(),
        .bindings = DESCRIPTOR_SET_LAYOUT_BINDINGS.data(),
    };
    LunaDescriptorSetLayout computePipelineDescriptorSetLayout{};
    if (!CheckResult(lunaCreateDescriptorSetLayout(context.device,
                                                   &DESCRIPTOR_SET_LAYOUT_CREATION_INFO,
                                                   &computePipelineDescriptorSetLayout)))
    {
        return false;
    }
    const LunaPipelineLayoutCreationInfo pipelineLayoutCreationInfo = {
        .descriptorSetLayoutCount = 1,
        .descriptorSetLayouts = &computePipelineDescriptorSetLayout,
    };
    const LunaComputePipelineCreationInfo computePipelineCreationInfo = {
        .shaderStageCreationInfo = shaderStageCreationInfo,
        .layoutCreationInfo = pipelineLayoutCreationInfo,
    };
    LunaComputePipeline computePipeline{};
    if (!CheckResult(lunaCreateComputePipeline(context.device, &computePipelineCreationInfo, &computePipeline)))
    {
        return false;
    }

    const LunaBufferCreationInfo emissiveLuxelIndicesBufferCreationInfo = {
        .size = sizeof(uint32_t) + lightmapSize.x * lightmapSize.y * sizeof(int),
        .alignment = context.physicalDeviceProperties.properties.limits.minStorageBufferOffsetAlignment,
        .memoryType = LUNA_MEMORY_TYPE_DEVICE_LOCAL,
    };
    if (!CheckResult(lunaCreateBuffer(context.device,
                                      &emissiveLuxelIndicesBufferCreationInfo,
                                      &emissiveLuxelIndicesBuffer)))
    {
        return false;
    }

    static constexpr uint32_t ZERO = 0;
    static constexpr LunaBufferWriteInfo WRITE_INFO = {
        .size = sizeof(ZERO),
        .data = &ZERO,
        .sourceStageMask = VK_PIPELINE_STAGE_2_NONE,
        .sourceAccessMask = VK_ACCESS_2_NONE,
        .destinationStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .destinationAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
    };
    if (!CheckResult(lunaWriteDataToBuffer(context.device,
                                           context.commandBuffer,
                                           emissiveLuxelIndicesBuffer,
                                           &WRITE_INFO)))
    {
        return false;
    }

    static constexpr std::array DESCRIPTOR_POOL_SIZES = {
        VkDescriptorPoolSize{
            .type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .descriptorCount = 1,
        },
        VkDescriptorPoolSize{
            .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
        },
    };
    static constexpr LunaDescriptorPoolCreationInfo DESCRIPTOR_POOL_CREATION_INFO = {
        .maxSets = 1,
        .poolSizeCount = DESCRIPTOR_POOL_SIZES.size(),
        .poolSizes = DESCRIPTOR_POOL_SIZES.data(),
    };
    LunaDescriptorPool computeDescriptorPool{};
    if (!CheckResult(lunaCreateDescriptorPool(context.device, &DESCRIPTOR_POOL_CREATION_INFO, &computeDescriptorPool)))
    {
        return false;
    }
    const LunaDescriptorSetAllocationInfo allocationInfo = {
        .descriptorPool = computeDescriptorPool,
        .setLayoutCount = 1,
        .setLayouts = &computePipelineDescriptorSetLayout,
    };
    LunaDescriptorSet computeDescriptorSet{};
    LunaDescriptorSet *computeDescriptorSetPtr = &computeDescriptorSet;
    if (!CheckResult(lunaAllocateDescriptorSets(context.device, &allocationInfo, &computeDescriptorSetPtr)))
    {
        return false;
    }
    const LunaDescriptorImageInfo luxelNormalsImageInfo = {
        .image = lightmaps.NormalsImage(),
        .imageLayout = lunaGetImageLayout(lightmaps.NormalsImage()),
    };
    const LunaDescriptorBufferInfo emissiveLuxelIndicesBufferInfo = {
        .buffer = emissiveLuxelIndicesBuffer,
    };
    const std::array writes = {
        LunaWriteDescriptorSet{
            .descriptorSet = computeDescriptorSet,
            .bindingName = "Luxel Normals",
            .imageInfos = &luxelNormalsImageInfo,
        },
        LunaWriteDescriptorSet{
            .descriptorSet = computeDescriptorSet,
            .bindingName = "Emissive Luxel Indices",
            .bufferInfos = &emissiveLuxelIndicesBufferInfo,
        },
    };
    lunaWriteDescriptorSets(context.device, writes.size(), writes.data());

    if (!CheckResult(lunaBeginSingleUseCommandBuffer(context.device, context.commandBuffer)))
    {
        return false;
    }

    const LunaDescriptorSetBindInfo descriptorSetBindInfo = {
        .descriptorSetCount = 1,
        .descriptorSets = &computeDescriptorSet,
    };
    const uint64_t workGroupCount = lightmapSize.x * lightmapSize.y / 256u;
    const uint32_t width = std::min(workGroupCount, uint64_t{MAX_DISPATCH_DIMENSION});
    const uint32_t height = std::min(std::max(workGroupCount / width, uint64_t{1}), uint64_t{MAX_DISPATCH_DIMENSION});
    const uint32_t depth = std::max(workGroupCount / width / height, uint64_t{1});
    const LunaDispatchBaseInfo dispatchInfo = {
        .pipeline = computePipeline,
        .descriptorSetBindInfo = &descriptorSetBindInfo,
        .groupCountX = width,
        .groupCountY = height,
        .groupCountZ = depth,
    };
    if (!CheckResult(lunaDispatchBase(context.device, context.commandBuffer, &dispatchInfo)))
    {
        return false;
    }

    return CheckResult(lunaEndAndSubmitCommandBuffer(context.device, context.commandBuffer, &context.submitInfo));
}

bool LightBaker::CreateTLAS()
{
    if (!CheckResult(lunaBeginSingleUseCommandBuffer(context.device, context.commandBuffer)))
    {
        return false;
    }

    tlas = AccelerationStructure(context, bottomLevelAccelerationStructures);
    if (!tlas.IsValid())
    {
        return false;
    }

    return CheckResult(lunaEndAndSubmitCommandBuffer(context.device, context.commandBuffer, &context.submitInfo));
}

bool LightBaker::CreateDirectLightingPipeline(const VkBool32 writeDirect)
{
    const VkShaderModule raygenShaderModule = context.GenerateShaderModule("assets/shaders/lightmap/"
                                                                           "direct_lighting.rgen",
                                                                           EShLangRayGen);
    if (raygenShaderModule == VK_NULL_HANDLE)
    {
        return false;
    }
    const VkShaderModule missShaderModule = context.GenerateShaderModule("assets/shaders/lightmap/miss.rmiss",
                                                                         EShLangMiss);
    if (missShaderModule == VK_NULL_HANDLE)
    {
        return false;
    }

    if (directLightingPipeline != VK_NULL_HANDLE)
    {
        vkDestroyPipeline(lunaGetVkDevice(context.device), directLightingPipeline, nullptr);
    }

    const std::array raygenSpecializationData = {
        lightmapSize.x,
        lightmapSize.y,
        static_cast<uint32_t>(scene.Lights().size()),
        writeDirect,
    };
    static constexpr SpecializationMapEntries<uint32_t, uint32_t, uint32_t, VkBool32> RAYGEN_MAP_ENTRIES{};
    const VkSpecializationInfo raygenSpecializationInfo = {
        .mapEntryCount = RAYGEN_MAP_ENTRIES.size(),
        .pMapEntries = RAYGEN_MAP_ENTRIES.data(),
        .dataSize = sizeof(raygenSpecializationData),
        .pData = raygenSpecializationData.data(),
    };
    const std::array shaderStages = {
        VkPipelineShaderStageCreateInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            .module = raygenShaderModule,
            .pName = "main",
            .pSpecializationInfo = &raygenSpecializationInfo,
        },
        VkPipelineShaderStageCreateInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_MISS_BIT_KHR,
            .module = missShaderModule,
            .pName = "main",
        },
    };

    static constexpr std::array SHADER_GROUPS = {
        VkRayTracingShaderGroupCreateInfoKHR{
            .sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
            .generalShader = 0,
            .closestHitShader = VK_SHADER_UNUSED_KHR,
            .anyHitShader = VK_SHADER_UNUSED_KHR,
            .intersectionShader = VK_SHADER_UNUSED_KHR,
        },
        VkRayTracingShaderGroupCreateInfoKHR{
            .sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
            .generalShader = 1,
            .closestHitShader = VK_SHADER_UNUSED_KHR,
            .anyHitShader = VK_SHADER_UNUSED_KHR,
            .intersectionShader = VK_SHADER_UNUSED_KHR,
        },
    };

    static constexpr VkPushConstantRange PUSH_CONSTANT_RANGE = {
        .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        .size = sizeof(uint32_t) * 2,
    };
    const std::array descriptorSetLayouts = {descriptorSetLayout, context.texturesDescriptorSetLayout};
    const VkPipelineLayoutCreateInfo layoutCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = descriptorSetLayouts.size(),
        .pSetLayouts = descriptorSetLayouts.data(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &PUSH_CONSTANT_RANGE,
    };
    if (!CheckResult(vkCreatePipelineLayout(lunaGetVkDevice(context.device),
                                            &layoutCreateInfo,
                                            nullptr,
                                            &directLightingPipelineLayout)))
    {
        return false;
    }

    const VkRayTracingPipelineCreateInfoKHR pipelineCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR,
        .stageCount = shaderStages.size(),
        .pStages = shaderStages.data(),
        .groupCount = SHADER_GROUPS.size(),
        .pGroups = SHADER_GROUPS.data(),
        .maxPipelineRayRecursionDepth = 1,
        .layout = directLightingPipelineLayout,
    };
    if (!CheckResult(vkCreateRayTracingPipelinesKHR(lunaGetVkDevice(context.device),
                                                    VK_NULL_HANDLE,
                                                    VK_NULL_HANDLE,
                                                    1,
                                                    &pipelineCreateInfo,
                                                    nullptr,
                                                    &directLightingPipeline)))
    {
        return false;
    }

    vkDestroyShaderModule(lunaGetVkDevice(context.device), raygenShaderModule, nullptr);
    vkDestroyShaderModule(lunaGetVkDevice(context.device), missShaderModule, nullptr);

    return CreateShaderBindingTables();
}

bool LightBaker::CreateGlobalIlluminationPipeline()
{
    const VkShaderModule raygenShaderModule = context.GenerateShaderModule("assets/shaders/lightmap/"
                                                                           "global_illumination.rgen",
                                                                           EShLangRayGen);
    if (raygenShaderModule == VK_NULL_HANDLE)
    {
        return false;
    }
    const VkShaderModule closestHitShaderModule = context.GenerateShaderModule("assets/shaders/lightmap/"
                                                                               "closesthit.rchit",
                                                                               EShLangClosestHit);
    if (closestHitShaderModule == VK_NULL_HANDLE)
    {
        return false;
    }


    const std::array raygenSpecializationData = {
        lightmapSize.x,
        lightmapSize.y,
        sampleCount,
        SAMPLES_PER_THREAD,
    };
    static constexpr SpecializationMapEntries<uint32_t, uint32_t, uint32_t, uint32_t> RAYGEN_MAP_ENTRIES{};
    const VkSpecializationInfo raygenSpecializationInfo = {
        .mapEntryCount = RAYGEN_MAP_ENTRIES.size(),
        .pMapEntries = RAYGEN_MAP_ENTRIES.data(),
        .dataSize = sizeof(raygenSpecializationData),
        .pData = raygenSpecializationData.data(),
    };
    static constexpr SpecializationMapEntries<uint32_t, uint32_t> CLOSEST_HIT_MAP_ENTRIES{};
    const VkSpecializationInfo closestHitSpecializationInfo = {
        .mapEntryCount = CLOSEST_HIT_MAP_ENTRIES.size(),
        .pMapEntries = CLOSEST_HIT_MAP_ENTRIES.data(),
        .dataSize = sizeof(lightmapSize),
        .pData = &lightmapSize,
    };
    const std::array shaderStages = {
        VkPipelineShaderStageCreateInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            .module = raygenShaderModule,
            .pName = "main",
            .pSpecializationInfo = &raygenSpecializationInfo,
        },
        VkPipelineShaderStageCreateInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
            .module = closestHitShaderModule,
            .pName = "main",
            .pSpecializationInfo = &closestHitSpecializationInfo,
        },
    };

    static constexpr std::array SHADER_GROUPS = {
        VkRayTracingShaderGroupCreateInfoKHR{
            .sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
            .generalShader = 0,
            .closestHitShader = VK_SHADER_UNUSED_KHR,
            .anyHitShader = VK_SHADER_UNUSED_KHR,
            .intersectionShader = VK_SHADER_UNUSED_KHR,
        },
        VkRayTracingShaderGroupCreateInfoKHR{
            .sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR,
            .generalShader = VK_SHADER_UNUSED_KHR,
            .closestHitShader = 1,
            .anyHitShader = VK_SHADER_UNUSED_KHR,
            .intersectionShader = VK_SHADER_UNUSED_KHR,
        },
    };

    static constexpr VkPushConstantRange PUSH_CONSTANT_RANGE = {
        .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        .size = sizeof(uint32_t) * 2,
    };
    const VkPipelineLayoutCreateInfo layoutCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &descriptorSetLayout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &PUSH_CONSTANT_RANGE,
    };
    if (!CheckResult(vkCreatePipelineLayout(lunaGetVkDevice(context.device),
                                            &layoutCreateInfo,
                                            nullptr,
                                            &globalIlluminationPipelineLayout)))
    {
        return false;
    }

    const VkRayTracingPipelineCreateInfoKHR pipelineCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR,
        .stageCount = shaderStages.size(),
        .pStages = shaderStages.data(),
        .groupCount = SHADER_GROUPS.size(),
        .pGroups = SHADER_GROUPS.data(),
        .maxPipelineRayRecursionDepth = 1,
        .layout = globalIlluminationPipelineLayout,
    };
    if (!CheckResult(vkCreateRayTracingPipelinesKHR(lunaGetVkDevice(context.device),
                                                    VK_NULL_HANDLE,
                                                    VK_NULL_HANDLE,
                                                    1,
                                                    &pipelineCreateInfo,
                                                    nullptr,
                                                    &globalIlluminationPipeline)))
    {
        return false;
    }

    vkDestroyShaderModule(lunaGetVkDevice(context.device), raygenShaderModule, nullptr);
    vkDestroyShaderModule(lunaGetVkDevice(context.device), closestHitShaderModule, nullptr);

    return true;
}

bool LightBaker::CreateAndWriteDescriptorSet()
{
    static constexpr DescriptorSetLayoutBindings DESCRIPTOR_SET_LAYOUT_BINDINGS{
        std::pair{
            // accelerationStructure
            VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        },
        std::pair{
            // outputLightmap
            VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        },
        std::pair{
            // previousBounceLightmap
            VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        },
        std::pair{
            // currentBounceLightmap
            VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        },
        std::pair{
            // luxelPositions
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        },
        std::pair{
            // luxelNormals
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        },
        std::pair{
            // luxelAlbedos
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        },
        std::pair{
            // lightsData
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        },
        std::pair{
            // emissiveLuxelIndices
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        },
        std::pair{
            // vertexData
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        },
        std::pair{
            // indexData
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        },
    };

    static constexpr VkDescriptorSetLayoutCreateInfo DESCRIPTOR_SET_LAYOUT_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = DESCRIPTOR_SET_LAYOUT_BINDINGS.size(),
        .pBindings = DESCRIPTOR_SET_LAYOUT_BINDINGS.data(),
    };
    if (!CheckResult(vkCreateDescriptorSetLayout(lunaGetVkDevice(context.device),
                                                 &DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                 nullptr,
                                                 &descriptorSetLayout)))
    {
        return false;
    }

    static constexpr std::array DESCRIPTOR_POOL_SIZES = {
        VkDescriptorPoolSize{
            .type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
            .descriptorCount = 1,
        },
        VkDescriptorPoolSize{
            .type = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
            .descriptorCount = 3,
        },
        VkDescriptorPoolSize{
            .type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .descriptorCount = 3,
        },
        VkDescriptorPoolSize{
            .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 4,
        },
    };
    static constexpr VkDescriptorPoolCreateInfo DESCRIPTOR_POOL_CREATE_INFO = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = DESCRIPTOR_POOL_SIZES.size(),
        .pPoolSizes = DESCRIPTOR_POOL_SIZES.data(),
    };
    if (!CheckResult(vkCreateDescriptorPool(lunaGetVkDevice(context.device),
                                            &DESCRIPTOR_POOL_CREATE_INFO,
                                            nullptr,
                                            &descriptorPool)))
    {
        return false;
    }

    const VkDescriptorSetAllocateInfo descriptorSetAllocateInfo = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = descriptorPool,
        .descriptorSetCount = 1,
        .pSetLayouts = &descriptorSetLayout,
    };
    if (!CheckResult(vkAllocateDescriptorSets(lunaGetVkDevice(context.device),
                                              &descriptorSetAllocateInfo,
                                              &descriptorSet)))
    {
        return false;
    }

    const VkDescriptorImageInfo luxelPositionsImageInfo = {
        .sampler = lunaGetVkSampler(lightmaps.PositionsImage()),
        .imageView = lunaGetVkImageView(lightmaps.PositionsImage()),
        .imageLayout = lunaGetImageLayout(lightmaps.PositionsImage()),
    };
    const VkDescriptorImageInfo luxelNormalsImageInfo = {
        .sampler = lunaGetVkSampler(lightmaps.NormalsImage()),
        .imageView = lunaGetVkImageView(lightmaps.NormalsImage()),
        .imageLayout = lunaGetImageLayout(lightmaps.NormalsImage()),
    };
    const VkDescriptorImageInfo luxelAlbedosImageInfo = {
        .sampler = lunaGetVkSampler(lightmaps.AlbedosImage()),
        .imageView = lunaGetVkImageView(lightmaps.AlbedosImage()),
        .imageLayout = lunaGetImageLayout(lightmaps.AlbedosImage()),
    };
    const VkDescriptorBufferInfo lightsBufferInfo = {
        .buffer = lunaGetVkBuffer(lightsBuffer),
        .offset = lunaGetBufferOffset(lightsBuffer),
        .range = lunaGetBufferSize(lightsBuffer),
    };
    const VkDescriptorBufferInfo emissiveLuxelIndicesBufferInfo = {
        .buffer = lunaGetVkBuffer(emissiveLuxelIndicesBuffer),
        .offset = lunaGetBufferOffset(emissiveLuxelIndicesBuffer),
        .range = lunaGetBufferSize(emissiveLuxelIndicesBuffer),
    };
    const VkDescriptorBufferInfo vertexBufferInfo = {
        .buffer = lunaGetVkBuffer(scene.BrushesVertexBuffer()),
        .offset = lunaGetBufferOffset(scene.BrushesVertexBuffer()),
        .range = lunaGetBufferSize(scene.BrushesVertexBuffer()),
    };
    const VkDescriptorBufferInfo indexBufferInfo = {
        .buffer = lunaGetVkBuffer(scene.BrushesIndexBuffer()),
        .offset = lunaGetBufferOffset(scene.BrushesIndexBuffer()),
        .range = lunaGetBufferSize(scene.BrushesIndexBuffer()),
    };
    const std::array descriptorSetWrites = {
        VkWriteDescriptorSet{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptorSet,
            .dstBinding = 4,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &luxelPositionsImageInfo,
        },
        VkWriteDescriptorSet{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptorSet,
            .dstBinding = 5,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &luxelNormalsImageInfo,
        },
        VkWriteDescriptorSet{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptorSet,
            .dstBinding = 6,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &luxelAlbedosImageInfo,
        },
        VkWriteDescriptorSet{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptorSet,
            .dstBinding = 7,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &lightsBufferInfo,
        },
        VkWriteDescriptorSet{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptorSet,
            .dstBinding = 8,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &emissiveLuxelIndicesBufferInfo,
        },
        VkWriteDescriptorSet{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptorSet,
            .dstBinding = 9,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &vertexBufferInfo,
        },
        VkWriteDescriptorSet{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = descriptorSet,
            .dstBinding = 10,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &indexBufferInfo,
        },
    };
    vkUpdateDescriptorSets(lunaGetVkDevice(context.device),
                           descriptorSetWrites.size(),
                           descriptorSetWrites.data(),
                           0,
                           nullptr);

    tlas.WriteToDescriptorSet(descriptorSet, 0);
    lightmaps.at(0).WriteToDescriptorSet(descriptorSet, 1);
    lightmaps.at(1).WriteToDescriptorSet(descriptorSet, 2);
    lightmaps.at(2).WriteToDescriptorSet(descriptorSet, 3);

    return true;
}

bool LightBaker::CreateShaderBindingTables()
{
    const LunaBufferCreationInfo shaderBindingTableCreationInfo = {
        .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        .alignment = context.physicalDeviceRayTracingPipelineProperties.shaderGroupBaseAlignment,
        .memoryType = LUNA_MEMORY_TYPE_DEVICE_LOCAL,
        .additionalUsageFlags = VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR |
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
    };
    if (!CheckResult(lunaCreateBuffer(context.device,
                                      &shaderBindingTableCreationInfo,
                                      &directLightingRaygenShaderBindingTable)))
    {
        return false;
    }
    if (!CheckResult(lunaCreateBuffer(context.device, &shaderBindingTableCreationInfo, &missShaderBindingTable)))
    {
        return false;
    }
    if (!CheckResult(lunaCreateBuffer(context.device,
                                      &shaderBindingTableCreationInfo,
                                      &globalIlluminationRaygenShaderBindingTable)))
    {
        return false;
    }
    if (!CheckResult(lunaCreateBuffer(context.device, &shaderBindingTableCreationInfo, &closestHitShaderBindingTable)))
    {
        return false;
    }
    if (!CheckResult(lunaCreateBuffer(context.device, &shaderBindingTableCreationInfo, &nullShaderBindingTable)))
    {
        return false;
    }

    std::vector<char> shaderHandles(2 * context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize);
    if (!CheckResult(vkGetRayTracingShaderGroupHandlesKHR(lunaGetVkDevice(context.device),
                                                          directLightingPipeline,
                                                          0,
                                                          2,
                                                          shaderHandles.size(),
                                                          shaderHandles.data())))
    {
        return false;
    }

    const LunaBufferWriteInfo raygenShaderBindingTableWriteInfo = {
        .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        .data = shaderHandles.data(),
        .sourceStageMask = VK_PIPELINE_STAGE_2_NONE,
        .sourceAccessMask = VK_ACCESS_2_NONE,
        .destinationStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
        .destinationAccessMask = VK_ACCESS_2_SHADER_BINDING_TABLE_READ_BIT_KHR,
    };
    if (!CheckResult(lunaWriteDataToBuffer(context.device,
                                           context.commandBuffer,
                                           directLightingRaygenShaderBindingTable,
                                           &raygenShaderBindingTableWriteInfo)))
    {
        return false;
    }

    const LunaBufferWriteInfo secondShaderBindingTableWriteInfo = {
        .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        .data = shaderHandles.data() + context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        .sourceStageMask = VK_PIPELINE_STAGE_2_NONE,
        .sourceAccessMask = VK_ACCESS_2_NONE,
        .destinationStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
        .destinationAccessMask = VK_ACCESS_2_SHADER_BINDING_TABLE_READ_BIT_KHR,
    };
    if (!CheckResult(lunaWriteDataToBuffer(context.device,
                                           context.commandBuffer,
                                           missShaderBindingTable,
                                           &secondShaderBindingTableWriteInfo)))
    {
        return false;
    }


    if (!CheckResult(vkGetRayTracingShaderGroupHandlesKHR(lunaGetVkDevice(context.device),
                                                          globalIlluminationPipeline,
                                                          0,
                                                          2,
                                                          shaderHandles.size(),
                                                          shaderHandles.data())))
    {
        return false;
    }

    if (!CheckResult(lunaWriteDataToBuffer(context.device,
                                           context.commandBuffer,
                                           globalIlluminationRaygenShaderBindingTable,
                                           &raygenShaderBindingTableWriteInfo)))
    {
        return false;
    }

    if (!CheckResult(lunaWriteDataToBuffer(context.device,
                                           context.commandBuffer,
                                           closestHitShaderBindingTable,
                                           &secondShaderBindingTableWriteInfo)))
    {
        return false;
    }

    std::vector<uint8_t> data(context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize);
    const LunaBufferWriteInfo nullShaderBindingTableWriteInfo = {
        .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        .data = data.data(),
        .sourceStageMask = VK_PIPELINE_STAGE_2_NONE,
        .sourceAccessMask = VK_ACCESS_2_NONE,
        .destinationStageMask = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
        .destinationAccessMask = VK_ACCESS_2_SHADER_BINDING_TABLE_READ_BIT_KHR,
    };
    return CheckResult(lunaWriteDataToBuffer(context.device,
                                             context.commandBuffer,
                                             nullShaderBindingTable,
                                             &nullShaderBindingTableWriteInfo));
}

bool LightBaker::SingleBakeIteration(const uint32_t width,
                                     const uint32_t height,
                                     const uint32_t baseLuxelIndex,
                                     const uint32_t baseSampleIndex,
                                     const bool directLighting) const
{
    if (!CheckResult(lunaBeginSingleUseCommandBuffer(context.device, context.commandBuffer)))
    {
        return false;
    }

    const VkCommandBuffer vkCommandBuffer = lunaGetVkCommandBuffer(context.commandBuffer);

    vkCmdBindDescriptorSets(vkCommandBuffer,
                            VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,
                            directLighting ? directLightingPipelineLayout : globalIlluminationPipelineLayout,
                            0,
                            1,
                            &descriptorSet,
                            0,
                            nullptr);
    if (directLighting)
    {
        vkCmdBindDescriptorSets(vkCommandBuffer,
                                VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,
                                directLightingPipelineLayout,
                                1,
                                1,
                                &context.texturesDescriptorSet,
                                0,
                                nullptr);
    }
    vkCmdPushConstants(vkCommandBuffer,
                       directLighting ? directLightingPipelineLayout : globalIlluminationPipelineLayout,
                       VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                       0,
                       sizeof(baseLuxelIndex),
                       &baseLuxelIndex);
    if (!directLighting)
    {
        vkCmdPushConstants(vkCommandBuffer,
                           globalIlluminationPipelineLayout,
                           VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                           sizeof(baseLuxelIndex),
                           sizeof(baseSampleIndex),
                           &baseSampleIndex);
    }
    const VkStridedDeviceAddressRegionKHR nullShaderBindingTableAddressRegion = {
        .deviceAddress = lunaGetBufferDeviceAddress(context.device, nullShaderBindingTable),
        .stride = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
    };
    if (directLighting)
    {
        vkCmdBindPipeline(vkCommandBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, directLightingPipeline);

        const VkStridedDeviceAddressRegionKHR raygenShaderBindingTableAddressRegion = {
            .deviceAddress = lunaGetBufferDeviceAddress(context.device, directLightingRaygenShaderBindingTable),
            .stride = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
            .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        };
        const VkStridedDeviceAddressRegionKHR missShaderBindingTableAddressRegion = {
            .deviceAddress = lunaGetBufferDeviceAddress(context.device, missShaderBindingTable),
            .stride = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
            .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        };
        vkCmdTraceRaysKHR(vkCommandBuffer,
                          &raygenShaderBindingTableAddressRegion,
                          &missShaderBindingTableAddressRegion,
                          &nullShaderBindingTableAddressRegion,
                          &nullShaderBindingTableAddressRegion,
                          width,
                          height,
                          1);
    } else
    {
        vkCmdBindPipeline(vkCommandBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, globalIlluminationPipeline);

        const VkStridedDeviceAddressRegionKHR raygenShaderBindingTableAddressRegion = {
            .deviceAddress = lunaGetBufferDeviceAddress(context.device, globalIlluminationRaygenShaderBindingTable),
            .stride = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
            .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        };
        const VkStridedDeviceAddressRegionKHR closestHitShaderBindingTableAddressRegion = {
            .deviceAddress = lunaGetBufferDeviceAddress(context.device, closestHitShaderBindingTable),
            .stride = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
            .size = context.physicalDeviceRayTracingPipelineProperties.shaderGroupHandleSize,
        };
        vkCmdTraceRaysKHR(vkCommandBuffer,
                          &raygenShaderBindingTableAddressRegion,
                          &nullShaderBindingTableAddressRegion,
                          &closestHitShaderBindingTableAddressRegion,
                          &nullShaderBindingTableAddressRegion,
                          width,
                          height,
                          1);
    }
    return CheckResult(lunaEndAndSubmitCommandBuffer(context.device, context.commandBuffer, &context.submitInfo));
}
