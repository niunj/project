#pragma once
#include <limits>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <vsgraysim/spatial/Orientation.h>

namespace vsgraysim::spatial {
struct Bounds3d {
    glm::dvec3 min{std::numeric_limits<double>::max()};
    glm::dvec3 max{std::numeric_limits<double>::lowest()};
    bool valid() const { return glm::all(glm::lessThanEqual(min,max)); }
    void add(const glm::dvec3& p) { min=glm::min(min,p); max=glm::max(max,p); }
};

inline glm::dmat4 translation(const glm::dvec3& p) {
    return glm::translate(glm::dmat4(1.),p);
}
inline glm::dmat4 translation(double x,double y,double z) { return translation({x,y,z}); }
inline glm::dmat4 rotation(const glm::dquat& q) { return glm::mat4_cast(q); }
inline glm::dmat4 rotation(double angle, const glm::dvec3& axis) {
    return glm::rotate(glm::dmat4(1.),angle,axis);
}
// Published voxel poses are rigid and have already passed the scene loader's
// orthogonality checks. Keep positions and orientations in double precision.
inline bool decompose(const glm::dmat4& m,glm::dvec3& position,glm::dquat& orientation,glm::dvec3& scale) {
    position=glm::dvec3(m[3]);
    glm::dmat3 basis(m);
    for(int i=0;i<3;++i) {
        scale[i]=glm::length(basis[i]);
        if(!(scale[i]>0.)||!std::isfinite(scale[i])) return false;
        basis[i]/=scale[i];
    }
    orientation=unitBodyQuat(glm::quat_cast(basis));
    return true;
}
}
