//
// Created by NBT22 on 12/1/26.
//

#include "Scene.hpp"
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <libassets/asset/ModelAsset.h>
#include <libassets/type/Actor.h>
#include <libassets/type/ActorDefinition.h>
#include <libassets/type/MapVertex.h>
#include <libassets/type/ModelLod.h>
#include <libassets/type/ModelVertex.h>
#include <libassets/type/renderDefs/ModelRenderDefinition.h>
#include <libassets/type/renderDefs/RenderDefinition.h>
#include <libassets/util/ActorDefinitionManager.h>
#include <libassets/util/Error.h>
#include <libassets/util/Logger.h>
#include <luna/lunaBuffer.h>
#include <luna/lunaCommandBuffer.h>
#include <luna/lunaDevice.h>
#include <luna/lunaTypes.h>
#include <memory>
#include <utility>
#include <vector>
#include <vulkan/vulkan_core.h>
#include "AccelerationStructure.hpp"
#include "BrushMeshBuilder.h"
#include "Light.h"
#include "VulkanContext.hpp"

Scene::Scene(ActorDefinitionManager definitionManager,
             std::vector<BrushMeshBuilder> meshBuilders,
             std::vector<Actor> actors,
             std::vector<Light> lights):
    definitionManager(std::move(definitionManager)),
    meshBuilders(std::move(meshBuilders)),
    actors(std::move(actors)),
    lights(std::move(lights))
{
    if (this->meshBuilders.empty())
    {
        Logger::Error("Level must have at least one brush!");
        valid = false;
        return;
    }
    if (this->lights.size() > 16384)
    {
        Logger::Error("Maximum number of lights allowed in a level is 16384!");
        valid = false;
        return;
    }
    valid = true;
}

bool Scene::Build(const VulkanContext &context)
{
    size_t indexOffset = 0;
    std::vector<MapVertex> vertices{};
    std::vector<uint32_t> indices{};
    for (const BrushMeshBuilder &builder: meshBuilders)
    {
        vertices.insert(vertices.end(), builder.GetVertices().begin(), builder.GetVertices().end());
        for (const uint32_t index: builder.GetIndices())
        {
            indices.emplace_back(index + indexOffset);
        }
        indexOffset += builder.GetVertices().size();
    }

    const size_t vertexBufferByteCount = vertices.size() * sizeof(MapVertex);
    const size_t indexBufferByteCount = indices.size() * sizeof(uint32_t);

    const LunaBufferCreationInfo vertexBufferCreationInfo = {
        .size = vertexBufferByteCount,
        .memoryType = LUNA_MEMORY_TYPE_DEVICE_LOCAL,
        .additionalUsageFlags = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
    };
    if (!VulkanContext::CheckResult(lunaCreateBuffer(context.device, &vertexBufferCreationInfo, &brushesVertexBuffer)))
    {
        return false;
    }
    const LunaBufferCreationInfo indexBufferCreationInfo = {
        .size = indexBufferByteCount,
        .memoryType = LUNA_MEMORY_TYPE_DEVICE_LOCAL,
        .additionalUsageFlags = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
    };
    if (!VulkanContext::CheckResult(lunaCreateBuffer(context.device, &indexBufferCreationInfo, &brushesIndexBuffer)))
    {
        return false;
    }

    const LunaBufferWriteInfo vertexBufferWriteInfo = {
        .size = vertexBufferByteCount,
        .data = vertices.data(),
        .sourceStageMask = VK_PIPELINE_STAGE_2_NONE,
        .sourceAccessMask = VK_ACCESS_2_NONE,
        .destinationStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                                VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
        .destinationAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                                 VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                                 VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT,
    };
    if (!VulkanContext::CheckResult(lunaWriteDataToBuffer(context.device,
                                                          context.commandBuffer,
                                                          brushesVertexBuffer,
                                                          &vertexBufferWriteInfo)))
    {
        return false;
    }
    const LunaBufferWriteInfo indexBufferWriteInfo = {
        .size = indexBufferByteCount,
        .data = indices.data(),
        .sourceStageMask = VK_PIPELINE_STAGE_2_NONE,
        .sourceAccessMask = VK_ACCESS_2_NONE,
        .destinationStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                                VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
        .destinationAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                                 VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                                 VK_ACCESS_2_INDEX_READ_BIT,
    };
    if (!VulkanContext::CheckResult(lunaWriteDataToBuffer(context.device,
                                                          context.commandBuffer,
                                                          brushesIndexBuffer,
                                                          &indexBufferWriteInfo)))
    {
        return false;
    }

    return VulkanContext::CheckResult(lunaDeviceWaitIdle(context.device));
}

bool Scene::CreateBLAS(const VulkanContext &context,
                       std::vector<AccelerationStructure> &bottomLevelAccelerationStructures)
{
    // The position MUST be at the start of the struct for the acceleration structure to work properly
    static_assert(offsetof(MapVertex, position) == 0, "MapVertex::position must be at offset zero!");
    static_assert(offsetof(ModelVertex, position) == 0, "ModelVertex::position must be at offset zero!");
    // The position of the vertex must be three single precision floating point numbers,
    //  since we use VK_FORMAT_R32G32B32_SFLOAT as the vertex format.
    //  If the type used for position changes, update the vertex format accordingly.
    static_assert(std::same_as<decltype(MapVertex::position), glm::vec3>,
                  "MapVertex::position must be a three-component vector of single precision floats!");
    static_assert(std::same_as<decltype(ModelVertex::position), glm::vec3>,
                  "ModelVertex::position must be a three-component vector of single precision floats!");


    if (!VulkanContext::CheckResult(lunaBeginSingleUseCommandBuffer(context.device, context.commandBuffer)))
    {
        return false;
    }

    bottomLevelAccelerationStructures.clear();
    bottomLevelAccelerationStructures.reserve(meshBuilders.size());
    VkDeviceSize indexBufferOffset = 0;
    for (const BrushMeshBuilder &meshBuilder: meshBuilders)
    {
        static constexpr VkTransformMatrixKHR TRANSFORM_MATRIX_IDENTITY = {
            {
                {1, 0, 0, 0},
                {0, 1, 0, 0},
                {0, 0, 1, 0},
            },
        };

        const VkDeviceOrHostAddressConstKHR vertexDataAddress = {
            .deviceAddress = lunaGetBufferDeviceAddress(context.device, brushesVertexBuffer),
        };
        const VkDeviceOrHostAddressConstKHR indexDataAddress = {
            .deviceAddress = lunaGetBufferDeviceAddress(context.device, brushesIndexBuffer) + indexBufferOffset,
        };
        const VkAccelerationStructureGeometryTrianglesDataKHR trianglesData = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData = vertexDataAddress,
            .vertexStride = sizeof(MapVertex),
            .maxVertex = static_cast<uint32_t>(BrushesVertexCount() - 1),
            .indexType = VK_INDEX_TYPE_UINT32,
            .indexData = indexDataAddress,
        };
        const AccelerationStructure &blas = bottomLevelAccelerationStructures
                                                    .emplace_back(context,
                                                                  trianglesData,
                                                                  meshBuilder.GetIndices().size() / 3,
                                                                  TRANSFORM_MATRIX_IDENTITY,
                                                                  indexBufferOffset / sizeof(uint32_t),
                                                                  0x7F);
        if (!blas.IsValid())
        {
            return false;
        }

        indexBufferOffset += meshBuilder.GetIndices().size() * sizeof(uint32_t);
    }
    for (const Actor &actor: actors)
    {
        const ActorDefinition &actorDefinition = definitionManager.GetActorDefinition(actor.className);
        for (const std::shared_ptr<RenderDefinition> &renderDefinition: actorDefinition.renderDefinitions)
        {
            if (renderDefinition == nullptr ||
                renderDefinition->GetType() != RenderDefinition::RenderDefinitionType::RD_TYPE_MODEL)
            {
                continue;
            }
            ModelRenderDefinition *modelRenderDefinition = dynamic_cast<ModelRenderDefinition *>(renderDefinition
                                                                                                         .get());
            if (modelRenderDefinition == nullptr)
            {
                continue;
            }
            if (!modelRenderDefinition->GetAffectLightmap(actor))
            {
                break;
            }

            ModelAsset modelAsset{};
            const Error error = modelAsset.LoadFromAsset(context.pathManager
                                                                 .GetAssetPath(modelRenderDefinition->GetModel(actor)));
            if (error.Failed())
            {
                break;
            }
            const ModelLod &lod = modelAsset.GetLod(0);

            const LunaBuffer vertexBuffer = CreateLodVertexBufferForBLAS(context, lod);
            if (vertexBuffer == LUNA_NULL_HANDLE)
            {
                break;
            }

            for (const ModelLod::ModelComponent &component: lod.components)
            {
                // TODO: Respect the shadow casting property and transparency on the material, as well as mod color and vertex color

                const VkDeviceSize indexBufferSize = component.indices.size() *
                                                     sizeof(decltype(component.indices)::value_type);
                LunaBuffer indexBuffer{};
                const LunaBufferCreationInfo indexBufferCreationInfo = {
                    .size = indexBufferSize,
                    .memoryType = LUNA_MEMORY_TYPE_DEVICE_LOCAL,
                    .additionalUsageFlags = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                };
                if (!VulkanContext::CheckResult(lunaCreateBuffer(context.device,
                                                                 &indexBufferCreationInfo,
                                                                 &indexBuffer)))
                {
                    continue;
                }
                const LunaBufferWriteInfo writeInfo = {
                    .size = indexBufferSize,
                    .data = component.indices.data(),
                    .destinationStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    .destinationAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                };
                if (!VulkanContext::CheckResult(lunaWriteDataToBuffer(context.device,
                                                                      context.commandBuffer,
                                                                      indexBuffer,
                                                                      &writeInfo)))
                {
                    lunaDestroyBuffer(indexBuffer);
                    continue;
                }

                glm::mat4 transformMatrix = actor.GetTransformMatrix();

                const VkDeviceOrHostAddressConstKHR vertexDataAddress = {
                    .deviceAddress = lunaGetBufferDeviceAddress(context.device, vertexBuffer),
                };
                const VkDeviceOrHostAddressConstKHR indexDataAddress = {
                    .deviceAddress = lunaGetBufferDeviceAddress(context.device, indexBuffer),
                };
                const VkAccelerationStructureGeometryTrianglesDataKHR trianglesData = {
                    .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
                    .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                    .vertexData = vertexDataAddress,
                    .vertexStride = sizeof(ModelVertex),
                    .maxVertex = static_cast<uint32_t>(lod.vertices.size() - 1),
                    .indexType = VK_INDEX_TYPE_UINT32,
                    .indexData = indexDataAddress,
                };
                const VkTransformMatrixKHR vkTransformMatrix{
                    {
                        {
                            transformMatrix[0][0],
                            transformMatrix[1][0],
                            transformMatrix[2][0],
                            transformMatrix[3][0],
                        },
                        {
                            transformMatrix[0][1],
                            transformMatrix[1][1],
                            transformMatrix[2][1],
                            transformMatrix[3][1],
                        },
                        {
                            transformMatrix[0][2],
                            transformMatrix[1][2],
                            transformMatrix[2][2],
                            transformMatrix[3][2],
                        },
                    },
                };
                const AccelerationStructure &blas = bottomLevelAccelerationStructures
                                                            .emplace_back(context,
                                                                          trianglesData,
                                                                          component.indices.size() / 3,
                                                                          vkTransformMatrix,
                                                                          0,
                                                                          0x80);
                if (!blas.IsValid())
                {
                    return false;
                }
            }

            break;
        }
    }

    return VulkanContext::CheckResult(lunaEndAndSubmitCommandBuffer(context.device,
                                                                    context.commandBuffer,
                                                                    &context.submitInfo));
}

bool Scene::IsValid() const
{
    return valid;
}

const std::vector<Light> &Scene::Lights() const
{
    return lights;
}

VkDeviceSize Scene::BrushesVertexCount() const
{
    return lunaGetBufferSize(brushesVertexBuffer) / sizeof(MapVertex);
}

LunaBuffer Scene::BrushesVertexBuffer() const
{
    return brushesVertexBuffer;
}

VkDeviceSize Scene::BrushesIndexCount() const
{
    return lunaGetBufferSize(brushesIndexBuffer) / sizeof(uint32_t);
}

LunaBuffer Scene::BrushesIndexBuffer() const
{
    return brushesIndexBuffer;
}

LunaBuffer Scene::CreateLodVertexBufferForBLAS(const VulkanContext &context, const ModelLod &lod)
{
    const VkDeviceSize bufferSize = lod.vertices.size() * sizeof(decltype(lod.vertices)::value_type);

    LunaBuffer buffer{};
    const LunaBufferCreationInfo creationInfo = {
        .size = bufferSize,
        .memoryType = LUNA_MEMORY_TYPE_DEVICE_LOCAL,
        .additionalUsageFlags = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
    };
    if (!VulkanContext::CheckResult(lunaCreateBuffer(context.device, &creationInfo, &buffer)))
    {
        return LUNA_NULL_HANDLE;
    }
    const LunaBufferWriteInfo writeInfo = {
        .size = bufferSize,
        .data = lod.vertices.data(),
        .destinationStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        .destinationAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                                 VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
    };
    if (!VulkanContext::CheckResult(lunaWriteDataToBuffer(context.device, context.commandBuffer, buffer, &writeInfo)))
    {
        lunaDestroyBuffer(buffer);
        return LUNA_NULL_HANDLE;
    }
    return buffer;
}
