//
// Created by NBT22 on 11/30/26.
//

#pragma once

#include <glm/vec3.hpp>

class Sphere final
{
    public:
        [[nodiscard]] Sphere() = default;
        [[nodiscard]] Sphere(glm::vec3 origin, float radius);
        [[nodiscard]] Sphere(glm::vec3 a, glm::vec3 b);
        [[nodiscard]] Sphere(glm::vec3 a, glm::vec3 b, glm::vec3 c);
        [[nodiscard]] Sphere(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d);

        [[nodiscard]] bool Contains(glm::vec3 point) const;

        [[nodiscard]] glm::vec3 Origin() const;
        [[nodiscard]] float Radius() const;

    private:
        glm::vec3 origin{};
        float radius{};
};
