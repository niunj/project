#pragma once
#include <array>
#include <utility>

namespace vsgraysim::earth {
struct SceneWeatherState;
using InfraredColumn=std::array<float,100>;
// Height is relative to local ENU zero. The header carries the ellipsoid datum.
InfraredColumn infraredColumn(const SceneWeatherState&,double turbidity,double datumM,double firstNm,double lastNm,bool persistent);
std::pair<double,double> sampleColumn(const InfraredColumn&,double heightM,double rangeM);
}
