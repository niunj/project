#pragma once
#include <simcore/NativeGeodesy.h>
#include <simcore/Orientation.h>
#include <vsgraysim/spatial/Transform.h>

namespace vsgraysim::earth {
using VoxelBounds=::vsgraysim::spatial::Bounds3d;
namespace spatial=::vsgraysim::spatial;
// In this chart a three-component operand is a position. Directions are
// always homogeneous with w=0. Only affine voxel poses use this operation.
inline glm::dvec3 operator*(const glm::dmat4& m,const glm::dvec3& p) {
    return glm::dvec3(m*glm::dvec4(p,1.));
}

}
