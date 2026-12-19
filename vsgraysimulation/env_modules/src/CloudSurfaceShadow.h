#pragma once

#include <rocky_env/VoxelWeather.h>

namespace rockyenv {

// Prepares stable image bindings before terrain and ocean materials compile.
void prepareCloudSurfaceShadow(vsg::Device&,CloudGpuResources&);

class CloudSurfaceShadow {
public:
    CloudSurfaceShadow(vsg::Device*,const std::shared_ptr<CloudGpuResources>&);
    void update(const VoxelWeatherFrame&);
    vsg::ref_ptr<vsg::Switch> commands;

private:
    vsg::ref_ptr<vsg::vec4Array> state_;
    VoxelWeatherFrame previous_;
    vsg::dvec3 centre_;
    bool available_=false, valid_=false;
};

}
