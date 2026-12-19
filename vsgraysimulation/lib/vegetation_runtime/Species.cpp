#include <vsgraysim/vegetation_runtime/Species.h>
#include <cmath>
#include <algorithm>
#include <stdexcept>
namespace vsgraysim::vegetation {
Species speciesByName(std::string_view name) {
    for(size_t i=0;i<speciesLibrary.size();i++)
        if(speciesLibrary[i].name==name)return static_cast<Species>(i);
    throw std::invalid_argument("unknown woody species");
}
float crownBlend(float distanceM,float heightM) {
    const float start=std::clamp(1.7f*heightM,8.f,25.f);
    float t=std::clamp((distanceM-start)/(start*.8f),0.f,1.f);
    return t*t*(3-2*t);
}
Species selectSpecies(float height,float width,float depth,float crownBase,uint32_t seed) {
    if(!(height>0&&width>0&&depth>0&&crownBase>=0&&crownBase<height))
        throw std::invalid_argument("invalid canopy dimensions");
    const float slender=height/std::sqrt(width*depth);
    if(slender>2.1f&&crownBase<height*.54f)return Species::Pine;
    if(slender>1.72f)return Species::Gum;
    if(slender<1.21f||((seed&3u)==0&&crownBase<height*.31f))return Species::Willow;
    return Species::Broadleaf;
}
}
