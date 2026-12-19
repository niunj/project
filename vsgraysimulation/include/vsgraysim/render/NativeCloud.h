#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>

namespace vsgraysim::render {

struct NativeCloudObject {
    std::array<float,4> centerAndDensity{}, radiiAndReach{}, shape{};
    float ageSeconds=0;
    float stratiform=0; // Blend from a detached cumulus into a continuous layer.
};

// Regional weather coordinates are east/up/north metres. Keeping the
// weather chart separate from the render chart prevents camera moves and
// terrain LOD changes from changing cloud identities.
struct NativeCloudView {
    NativeVec3 origin{}, east{1,0,0}, up{0,1,0}, north{0,0,-1}, wind{};
    std::vector<NativeCloudObject> objects;
    float regionalCover{},frontPhase{}; // procedural continuation beyond the object grid
};

}
