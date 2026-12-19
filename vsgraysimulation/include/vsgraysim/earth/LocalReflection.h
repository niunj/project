#pragma once
#include <functional>
#include <vsg/state/ImageInfo.h>
#include <vsgraysim/earth/VoxelScene.h>

namespace rockyenv {struct AtmosphereState; struct CloudGpuResources;}
namespace vsg {class Camera; class Device;}
namespace vsgraysim::render {struct LightingFrameContext;}

namespace vsgraysim::earth {
vsg::ImageInfoList makeLocalReflectionResults();

class LocalReflection {
public:
    LocalReflection(std::shared_ptr<rockyenv::CloudGpuResources>,render::LightingFrameContext);
    ~LocalReflection();
    void update(VoxelSceneSnapshotPtr,const vsg::Camera&,const rockyenv::AtmosphereState&,
                const std::function<bool()>& mayRefresh);
    void resetScene();
    void setResident(bool);
    bool refreshing() const;
    nlohmann::json stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
