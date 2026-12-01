//
// Created by NBT22 on 12/1/26.
//

#pragma once

#include <array>
#include <cstdint>
#include <libassets/util/ArrayBuilder.h>
#include <luna/lunaTypes.h>
#include "Lightmap.hpp"
#include "Scene.hpp"
#include "VulkanContext.hpp"

template<uint8_t COUNT> class Lightmaps final
{
    public:
        Lightmaps(const VulkanContext &context, const glm::uvec2 size):
            lightmaps(ArrayBuilder<Lightmap, COUNT>::Build(context, size))
        {}

        bool LoadScene(const Scene &scene)
        {
            return lightmaps.at(0).LoadScene(scene);
        }

        [[nodiscard]] const Lightmap &at(uint8_t index) const // NOLINT(*-identifier-naming)
        {
            return lightmaps.at(index);
        }

        [[nodiscard]] LunaImage PositionsImage() const
        {
            return lightmaps.at(0).PositionsImage();
        }
        [[nodiscard]] LunaImage NormalsImage() const
        {
            return lightmaps.at(0).NormalsImage();
        }
        [[nodiscard]] LunaImage AlbedosImage() const
        {
            return lightmaps.at(0).AlbedosImage();
        }

    private:
        std::array<Lightmap, COUNT> lightmaps;
};
