#pragma once

#include <vsgraysim/render/NativeVoxelOverlay.h>

#include <array>
#include <vector>

namespace vsgraysim::viewport3d {

struct FlightHudInput {
    double headingDeg=0, pitchDeg=0, rollDeg=0, groundSpeedKnots=0, heightMetres=0;
    double headYawDeg=0, headPitchDeg=0, fovDeg=65;
    float glassHalfWidth=.285f, glassCentreY=.027f, glassHalfHeight=.181f, glassDepth=1.02f;
    bool fresh=true, ellipsoidHeight=false;
};

// Physical viewport pixels, independent of ImGui, the scene exposure and camera backend.
void appendFlightHud(const FlightHudInput&, unsigned width, unsigned height,
                     std::vector<render::NativeVoxelOverlayLine>&);

}
