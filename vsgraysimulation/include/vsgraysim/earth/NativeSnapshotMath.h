#pragma once
#include <glm/glm.hpp>

namespace vsgraysim::earth::detail {
// Read the snapshot's column-major affine pose at the publication boundary.
// World positions stay double precision until packed into a render page.
inline glm::dmat4 snapshotPose(const auto& m) {
    glm::dmat4 result(1.);
    for(int c=0;c<4;++c)for(int r=0;r<4;++r)result[c][r]=m[c][r];
    return result;
}
inline glm::dvec3 snapshotVector(const auto& p) {
    return {p.x,p.y,p.z};
}
inline glm::dvec3 transformPosition(const glm::dmat4& pose,const glm::dvec3& position) {
    return glm::dvec3(pose*glm::dvec4(position,1.));
}
}
