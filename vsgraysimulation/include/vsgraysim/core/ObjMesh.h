#pragma once
// CPU asset contract for collision input and voxel baking. No graphics device required.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace vsgraysim {
struct ObjMeshMaterial
{
    std::string name;
    glm::vec4   diffuse = glm::vec4(0.7f, 0.7f, 0.7f, 1.0f);  // Kd
    std::string map_kd;   // map_Kd path token from .mtl (empty = no texture)
};

/// CPU geometry grouped by material in source order. This parser is shared
/// by the voxel baker and the compatibility viewport.
struct ObjMeshPart {
    ObjMeshMaterial material;
    std::vector<glm::vec3> positions, normals;
    std::vector<glm::vec2> uvs;
    std::vector<uint32_t> indices;
    std::optional<float> roughness;
    float metallic=0.f;
    float specularStrength=1.f;
};

std::vector<ObjMeshPart> loadObjMesh(const std::string& path);

} // namespace vsgraysim
