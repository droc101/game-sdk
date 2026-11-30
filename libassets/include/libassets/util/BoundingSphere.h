//
// Created by NBT22 on 11/30/26.
//

#pragma once

#include <libassets/util/Sphere.h>
#include <span>
#include <vector>

class BoundingSphere
{
    public:

        [[nodiscard]] explicit BoundingSphere(std::vector<glm::vec3> vertices);

        explicit operator const Sphere &() const
        {
            return boundingSphere;
        }

    private:
        [[nodiscard]] static Sphere Welzl(std::span<const glm::vec3> vertices,
                                          std::vector<glm::vec3> boundaryPoints);

        Sphere boundingSphere;
};
