#pragma once
#include <glm/glm.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::spatial {
struct NativeSensorCamera {
    glm::dmat4 projection,view;
};

// The physical aperture is expressed in the local metric chart. Positive Y
// points up in that chart and down in the Vulkan viewport. Depth is reversed.
inline NativeSensorCamera sensorCamera(glm::dvec3 eye,glm::dvec3 forward,glm::dvec3 up,
                                       double verticalRadians,double aspect,double nearM,double farM) {
    const auto side=glm::cross(forward,up);
    const auto finite=[](glm::dvec3 v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);};
    if(!finite(eye)||!finite(side)||glm::length(side)<1.e-12||
       !(verticalRadians>0&&verticalRadians<3.141592653589793&&std::isfinite(aspect)&&aspect>0&&
         nearM>0&&farM>nearM&&std::isfinite(farM)))
        throw std::invalid_argument("invalid sensor camera basis or frustum");
    const double f=1./std::tan(.5*verticalRadians);
    const double r=1./(farM-nearM);
    glm::dmat4 projection(0.);
    projection[0][0]=f/aspect;
    projection[1][1]=-f;
    projection[2][2]=nearM*r;
    projection[2][3]=-1.;
    projection[3][2]=farM*nearM*r;
    return {projection,glm::lookAtRH(eye,eye+forward,up)};
}
}
