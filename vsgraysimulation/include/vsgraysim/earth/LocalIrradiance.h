#pragma once
#include <functional>
#include <vsg/state/ImageInfo.h>
#include <rocky_env/VoxelWeather.h>
#include <vsgraysim/earth/VoxelScene.h>

namespace rockyenv {struct AtmosphereState;}
namespace vsgraysim::render {struct LightingFrameContext;}
namespace vsgraysim::earth {
// Runtime visual cache, scoped to one Vulkan viewport and scene chart.
vsg::ref_ptr<vsg::ImageInfo> makeLocalIrradianceResult();

class LocalIrradiance {
public:
    LocalIrradiance(std::shared_ptr<rockyenv::CloudGpuResources>,render::LightingFrameContext);
    ~LocalIrradiance();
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
