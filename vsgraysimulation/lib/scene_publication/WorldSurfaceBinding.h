#pragma once
#include <vsgraysim/earth/NativeEarthViewSession.h>

namespace vsgraysim::earth {
// Each camera keeps its own LOD history. CPU material data and the initial
// decode are shared by concurrent consumers of one world generation.
class WorldSurfaceBinding {
public:
    void waitForPrewarm() const;
    void apply(NativeEarthViewFrame&,const NativeEarthViewRequest&);
    void configureBackdrop(render::NativeEarthSettings& settings) const {
        if(camera_)camera_->configureBackdrop(settings);
    }
private:
    struct Load;
    std::shared_ptr<Load> load_;
    std::unique_ptr<terrain::TerrainImageryStream> camera_;
    std::string error_;
};
}
