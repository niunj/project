#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>

#include <string_view>

namespace vsgraysim::render {

// World-independent templates: near fans, three root subsets, shrub and turf caps, outer sprays.
// The caller supplies the local height, coverage and exclusion charts.
using NativeVegetationPages=std::array<std::shared_ptr<const NativeGeometryPage>,7>;
const NativeVegetationPages& nativeVegetationPages();
std::shared_ptr<const NativeTexturePage> nativeTurfTexture();

struct NativeFoliageWind {
    std::array<double,3> pivot{};
    double swayDegrees=4.;
    double flutterHz=1.2;
};

// Animate a canopy section about its attachment point in the model.
// The authored body transform and the geometry pages remain reusable.
NativeMatrix nativeFoliagePose(const NativeMatrix& base,const NativeFoliageWind&,std::string_view object,
                              const NativeSceneWeather&,double seconds,double chartHeadingDegrees);

}
