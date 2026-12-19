#include <vsgraysim/render/NativeFoliage.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace vsgraysim::render {
namespace {

using Vector=std::array<double,3>;

Vector rotate(const Vector& v,const Vector& axis,double sine,double cosine) {
    const double parallel=axis[0]*v[0]+axis[1]*v[1]+axis[2]*v[2];
    const Vector cross{axis[1]*v[2]-axis[2]*v[1],axis[2]*v[0]-axis[0]*v[2],axis[0]*v[1]-axis[1]*v[0]};
    return {v[0]*cosine+cross[0]*sine+axis[0]*parallel*(1.-cosine),
            v[1]*cosine+cross[1]*sine+axis[1]*parallel*(1.-cosine),
            v[2]*cosine+cross[2]*sine+axis[2]*parallel*(1.-cosine)};
}

}

NativeMatrix nativeFoliagePose(const NativeMatrix& base,const NativeFoliageWind& part,std::string_view object,
                              const NativeSceneWeather& weather,double seconds,double chartHeadingDegrees) {
    if(weather.windSpeedMps<=.01f||part.swayDegrees<=0.)return base;
    constexpr double tau=2.*std::numbers::pi,degrees=tau/360.;
    const double azimuth=degrees*std::remainder(double(weather.windAzimuthDegrees)-chartHeadingDegrees,360.);
    const Vector direction{std::sin(azimuth),0.,-std::cos(azimuth)};
    const Vector bendAxis{direction[2],0.,-direction[0]};
    Vector pivot;
    for(size_t row=0;row<3;++row)
        pivot[row]=base[12+row]+base[row]*part.pivot[0]+base[4+row]*part.pivot[1]+base[8+row]*part.pivot[2];

    // The spatial gust is shared by nearby crowns. Stable object IDs give
    // individual branches different flutter phases during replay.
    const double downwind=direction[0]*pivot[0]+direction[2]*pivot[2];
    const double strength=std::clamp(double(weather.windSpeedMps)/12.,0.,1.);
    const double amplitude=degrees*part.swayDegrees*strength;
    const double sway=amplitude*(.62+.28*std::sin(tau*(.33*seconds-.018*downwind))+
        .10*std::sin(tau*(.77*seconds+.037*pivot[0]+.021*pivot[2])));
    uint32_t seed=2166136261u;
    for(unsigned char letter:object)seed=(seed^letter)*16777619u;
    const double phase=double(seed>>8)*(1./16777216.);
    const double flutter=amplitude*.24*std::sin(tau*(part.flutterHz*seconds+phase));
    const double flutterSine=std::sin(flutter),flutterCosine=std::cos(flutter);
    const double swaySine=std::sin(sway),swayCosine=std::cos(sway);
    const auto bend=[&](const Vector& v) {
        return rotate(rotate(v,direction,flutterSine,flutterCosine),bendAxis,swaySine,swayCosine);
    };
    auto pose=base;
    for(size_t column=0;column<3;++column) {
        const auto axis=bend({base[4*column],base[4*column+1],base[4*column+2]});
        for(size_t row=0;row<3;++row)pose[4*column+row]=float(axis[row]);
    }
    const auto origin=bend({base[12]-pivot[0],base[13]-pivot[1],base[14]-pivot[2]});
    for(size_t row=0;row<3;++row)pose[12+row]=float(origin[row]+pivot[row]);
    return pose;
}

}
