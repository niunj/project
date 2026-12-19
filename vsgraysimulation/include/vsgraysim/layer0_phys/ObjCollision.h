#pragma once
#include <vsgraysim/core/ObjMesh.h>
#include <vsgraysim/layer0_phys/PhysicsEngine.h>

namespace vsgraysim {

// Keep the parser's material and face order. No renderer, node traversal,
// mesh simplification or local-origin quantization on the collision path.
inline PhysicsEngine::CollisionMesh objCollisionMesh(const std::vector<ObjMeshPart>& parts,
                                                     const glm::dmat4& transform) {
    PhysicsEngine::CollisionMesh corners;
    size_t count=0;
    for(const auto& part:parts)count+=part.indices.size();
    corners.reserve(count);
    for(const auto& part:parts) {
        if(part.indices.size()%3)throw std::invalid_argument("incomplete OBJ collision triangle");
        for(auto i:part.indices)corners.emplace_back(transform*glm::dvec4(part.positions.at(i),1.));
    }
    return corners;
}
}
