#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>

namespace vsgraysim::render {

struct NativeDirectionalShadow {
    static constexpr size_t cascadeCount=4;
    std::array<NativeMatrix,cascadeCount> clip;
    std::array<float,cascadeCount> endsM;
    std::array<std::array<int64_t,2>,cascadeCount> pageOrigin{};
    std::array<double,cascadeCount> pageSizeM{};
    std::array<double,3> right{},up{};
    // Light-space clip interval swept by the four camera rays per metre of
    // camera-forward depth. Used to restrict demand to visible receivers.
    struct ViewSlice { std::array<double,3> origin,rayLow,rayHigh; };
    std::array<ViewSlice,cascadeCount> viewSlices{};
    uint32_t pageGrid=1;
};

NativeDirectionalShadow fitNativeDirectionalShadow(const NativeVoxelView&,const NativeMatrix& inverseClip,
    const NativeVec3& directionToLight,uint32_t tileResolution,uint32_t pageGrid=1,bool nearCanopy=false);

NativeMatrix nativeDirectionalShadowPage(const NativeDirectionalShadow&,uint32_t cascade,uint32_t x,uint32_t y,
    double gutterInPages);

}
