//
// Created by NBT22 on 11/30/26.
//

#include <array>
#include <cstdint>
#include <libassets/util/Sphere.h>
#include <limits>

Sphere::Sphere(const glm::vec3 origin, const float radius): origin(origin), radius(radius) {}

Sphere::Sphere(const glm::vec3 a, const glm::vec3 b): origin((a + b) * 0.5f), radius(glm::distance(a, b) * 0.5f) {}

Sphere::Sphere(const glm::vec3 a, const glm::vec3 b, const glm::vec3 c)
{
    const glm::vec3 ab = b - a;
    const glm::vec3 ac = c - a;
    const glm::vec3 normal = glm::cross(ab, ac);
    const float normalLengthSq = glm::dot(normal, normal);

    if (normalLengthSq <= std::numeric_limits<float>::epsilon() * glm::dot(ab, ab) * glm::dot(ac, ac))
    {
        const float abSq = glm::dot(ab, ab);
        const float acSq = glm::dot(ac, ac);
        const glm::vec3 bc = c - b;
        const float bcSq = glm::dot(bc, bc);
        if (acSq < abSq && bcSq < abSq)
        {
            *this = Sphere(a, b);
        } else if (bcSq < acSq)
        {
            *this = Sphere(a, c);
        } else
        {
            *this = Sphere(b, c);
        }
    } else
    {
        const glm::vec3 offset = (glm::dot(ac, ac) * glm::cross(normal, ab) +
                                  glm::dot(ab, ab) * glm::cross(ac, normal)) /
                                 (2.0f * normalLengthSq);
        origin = a + offset;
        radius = glm::length(offset);
    }
}

Sphere::Sphere(const glm::vec3 a, const glm::vec3 b, const glm::vec3 c, const glm::vec3 d)
{
    const glm::vec3 ab = b - a;
    const glm::vec3 ac = c - a;
    const glm::vec3 ad = d - a;
    const float determinant = glm::dot(ab, glm::cross(ac, ad));

    if (determinant * determinant <=
        std::numeric_limits<float>::epsilon() * glm::dot(ab, ab) * glm::dot(ac, ac) * glm::dot(ad, ad))
    {
        const std::array<glm::vec3, 4> points{a, b, c, d};
        Sphere best{{}, std::numeric_limits<float>::max()};
        Sphere largest{{}, std::numeric_limits<float>::lowest()};
        for (uint8_t excluded = 0; excluded < 4; excluded++)
        {
            const Sphere candidate = Sphere(points.at((excluded + 1) % 4),
                                            points.at((excluded + 2) % 4),
                                            points.at((excluded + 3) % 4));
            if (candidate.radius > largest.radius)
            {
                largest = candidate;
            }
            if (candidate.Contains(points.at(excluded)) && candidate.radius < best.radius)
            {
                best = candidate;
            }
        }
        *this = best.radius < largest.radius ? best : largest;
    } else
    {
        const glm::vec3 offset = (glm::dot(ab, ab) * glm::cross(ac, ad) +
                                  glm::dot(ac, ac) * glm::cross(ad, ab) +
                                  glm::dot(ad, ad) * glm::cross(ab, ac)) /
                                 (2.0f * determinant);
        origin = a + offset;
        radius = glm::length(offset);
    }
}

bool Sphere::Contains(const glm::vec3 point) const
{
    return glm::distance(point, origin) - radius < std::numeric_limits<float>::epsilon();
}

glm::vec3 Sphere::Origin() const
{
    return origin;
}

float Sphere::Radius() const
{
    return radius;
}
