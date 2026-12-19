#pragma once

#include <vsgraysim/earth/VoxelSpatialMath.h>

namespace vsgraysim::earth {

// Display parameters for a parallel-sided dielectric pane.
struct GlassSlab {
    float thicknessM=0.f;
    float attenuationDistanceM=0.f;
    glm::vec3 attenuationColor{1.f,1.f,1.f};
    bool operator==(const GlassSlab& rhs) const {
        return thicknessM==rhs.thicknessM&&attenuationDistanceM==rhs.attenuationDistanceM&&
               attenuationColor==rhs.attenuationColor;
    }
};

}
