//
// Created by NBT22 on 11/16/26.
//

#pragma once

#include <cstdint>
#include <glm/vec2.hpp>
#include <limits>
#include <luna/lunaTypes.h>
#include <vector>
#include <vulkan/vulkan_core.h>
#include "Scene.hpp"
#include "VulkanContext.hpp"

class Lightmap final
{
    public:
        /// @warning The @c context reference must outlive the constructed @c Lightmap
        Lightmap(const VulkanContext &context, glm::uvec2 size);

        bool LoadScene(const Scene &scene);

        void WriteToDescriptorSet(const VkDescriptorSet &descriptorSet, uint32_t bindingIndex) const;

        void AddPadding(std::vector<uint16_t> &output) const;

        [[nodiscard]] glm::uvec2 Size() const;
        [[nodiscard]] LunaImage PositionsImage() const;
        [[nodiscard]] LunaImage NormalsImage() const;
        [[nodiscard]] LunaImage AlbedosImage() const;

    private:
        using float16_t = _Float16; // NOLINT(*-identifier-naming)

        [[nodiscard]] static constexpr bool CheckResult(const VkResult result)
        {
            return VulkanContext::CheckResult(result);
        }

        static constexpr bool IsZero(const float16_t value)
        {
            return value == 0 || (value < std::numeric_limits<float16_t>::epsilon() &&
                                  -std::numeric_limits<float16_t>::epsilon() < value);
        }
        static constexpr bool NonZero(const float16_t value)
        {
            // First check if it's one since this function almost always takes a value that is either zero or one
            return value == 1 ||
                   std::numeric_limits<float16_t>::epsilon() < value ||
                   value < -std::numeric_limits<float16_t>::epsilon();
        }

        const VulkanContext &context;
        glm::uvec2 size;
        LunaBuffer buffer{};
        VkBufferView bufferView{};

        LunaImage luxelPositionsImage{};
        LunaImage luxelNormalsImage{};
        LunaImage luxelAlbedosImage{};
};
