#pragma once

#include "VoxelRenderMaterial.h"
#include <limits>

#include <cmath>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace vsgraysim::earth { struct VoxelModelConfig; }
namespace vsgraysim::earth::detail {

// CPU input for voxelization. Importers fill this with transformed triangle
// corners, independently of renderer scene nodes and draw commands.
using VoxelSourceVertex=assets::Corner;
struct ImportedVoxelMesh {
    static constexpr size_t maxVertices=assets::maxCorners;
    std::vector<glm::dvec3> triangles_;
    std::vector<VoxelSourceVertex> attributes;
    struct Bounds {
        glm::dvec3 min{std::numeric_limits<double>::max()};
        glm::dvec3 max{std::numeric_limits<double>::lowest()};
        void add(const glm::dvec3& p){min=glm::min(min,p);max=glm::max(max,p);}
    } bounds;

    void add(const glm::dvec3& point, VoxelSourceVertex material) {
        if (triangles_.size() >= maxVertices) throw std::runtime_error("voxel importer exceeds two million triangles");
        if (!std::isfinite(glm::length(point))) throw std::invalid_argument("nonfinite voxel model vertex");
        bounds.add(point);
        triangles_.push_back(point);
        attributes.push_back(std::move(material));
    }
};

void streamModel(const std::string&,const glm::dmat4&,const assets::CornerSink&);
bool legacyMesh(const std::string& path);
void streamLegacyMesh(const std::string&,const glm::dmat4&,const assets::CornerSink&);
}
