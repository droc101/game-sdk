//
// Created by NBT22 on 11/30/26.
//

#include <cstddef>
#include <glm/common.hpp>
#include <libassets/type/BoundingBox.h>
#include <libassets/util/BoundingSphere.h>
#include <libassets/util/Sphere.h>
#include <span>
#include <vector>

BoundingSphere::BoundingSphere(std::vector<glm::vec3> vertices)
{
    const BoundingBox boundingBox(vertices);
    for (glm::vec3 &vertex: vertices)
    {
        vertex -= boundingBox.origin;
    }
    const Sphere sphere = Welzl(vertices, {});
    boundingSphere = Sphere(sphere.Origin() + boundingBox.origin, sphere.Radius());
}

Sphere BoundingSphere::Welzl(const std::span<const glm::vec3> vertices, std::vector<glm::vec3> boundaryPoints)
{
    Sphere sphere{};
    switch (boundaryPoints.size())
    {
        case 0:
            break;
        case 1:
            sphere = {boundaryPoints.at(0), 0.0f};
            break;
        case 2:
            sphere = {boundaryPoints.at(0), boundaryPoints.at(1)};
            break;
        case 3:
            sphere = {boundaryPoints.at(0), boundaryPoints.at(1), boundaryPoints.at(2)};
            break;
        case 4:
        default:
            return {boundaryPoints.at(0), boundaryPoints.at(1), boundaryPoints.at(2), boundaryPoints.at(3)};
    }

    for (size_t i = 0; i < vertices.size(); i++)
    {
        if (!sphere.Contains(vertices[i]))
        {
            boundaryPoints.push_back(vertices[i]);
            sphere = Welzl(vertices.first(i), boundaryPoints);
            boundaryPoints.pop_back();
        }
    }
    return sphere;
}
