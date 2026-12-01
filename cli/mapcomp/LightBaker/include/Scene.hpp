//
// Created by NBT22 on 12/1/26.
//

#pragma once

#include <libassets/type/Actor.h>
#include <libassets/type/ModelLod.h>
#include <libassets/util/ActorDefinitionManager.h>
#include <luna/lunaTypes.h>
#include <vector>
#include <vulkan/vulkan_core.h>
#include "AccelerationStructure.hpp"
#include "BrushMeshBuilder.h"
#include "Light.h"
#include "VulkanContext.hpp"

class Scene final
{
    public:
        Scene(ActorDefinitionManager definitionManager,
              std::vector<BrushMeshBuilder> meshBuilders,
              std::vector<Actor> actors,
              std::vector<Light> lights);

        bool Build(const VulkanContext &context);

        bool CreateBLAS(const VulkanContext &context,
                        std::vector<AccelerationStructure> &bottomLevelAccelerationStructures);

        [[nodiscard]] bool IsValid() const;

        [[nodiscard]] const std::vector<Light> &Lights() const;
        [[nodiscard]] VkDeviceSize BrushesVertexCount() const;
        [[nodiscard]] LunaBuffer BrushesVertexBuffer() const;
        [[nodiscard]] VkDeviceSize BrushesIndexCount() const;
        [[nodiscard]] LunaBuffer BrushesIndexBuffer() const;

    private:
        [[nodiscard]] static LunaBuffer CreateLodVertexBufferForBLAS(const VulkanContext &context, const ModelLod &lod);

        bool valid = false;

        ActorDefinitionManager definitionManager;
        std::vector<BrushMeshBuilder> meshBuilders;
        std::vector<Actor> actors;
        std::vector<Light> lights;

        LunaBuffer brushesVertexBuffer{};
        LunaBuffer brushesIndexBuffer{};
        LunaBuffer modelsVertexBuffer{};
        LunaBuffer modelsIndexBuffer{};
};
