#pragma once
#include <cstdint>

namespace vsg { class Object; class Device; }

namespace vsgraysim::render {

bool useSceneGpuPages();

struct SceneGpuUsage {
    uint64_t geometryUpload = 0, textureUpload = 0;
    uint64_t residentGeometry = 0, residentTextures = 0;
    uint64_t clusterUpload = 0, residentClusterBuffers = 0;
    uint64_t allocatorBytes = 0;
};

/// Counts distinct geometry ranges, cluster buffers and static sampled images in a scene
/// graph. Upload sizes are source bytes VSG still needs to copy on this device.
SceneGpuUsage sceneGpuUsage(const vsg::Object&,const vsg::Device&);

}
