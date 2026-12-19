#include <vsgraysim/vegetation_runtime/Understory.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace vsgraysim::vegetation {
std::vector<ForestSample> forestSamples(uint32_t seed,Species species,float width,float depth) {
    if(!(width>0&&depth>0&&std::isfinite(width)&&std::isfinite(depth)))
        throw std::invalid_argument("invalid understory footprint");
    const bool bush=species==Species::Scrub,pine=species==Species::Pine;
    std::vector<ForestSample> samples;
    seed|=1u;
    auto random=[&]{
        seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
        return float(seed>>8)/16777216.f;
    };
    const int count=int(std::clamp(width*depth*(bush?7.f:33.f),12.f,1600.f));
    samples.reserve(count);
    for(int i=0;i<count;++i) {
        float a=random()*6.2831853f;
        float r=.065f+.50f*random();
        float x=width*r*std::cos(a),z=depth*r*std::sin(a);
        // Patchy litter favours the collar. Live ground cover occurs in openings.
        float patch=.13f*std::cos(9*x+4*z)+.09f*std::sin(3*x-7*z);
        float t=random(),azimuth=random()*6.2831853f;
        if(r>.32f+patch&&t<.55f)continue;
        if(t<.32f&&!bush)
            samples.push_back({x,z,azimuth,.158f+.136f*random(),.68f+.29f*random(),.009f+.008f*random(),DebrisKind::Mat});
        else if(t>.92f&&r>.2f)
            samples.push_back({x,z,azimuth,.044f+.073f*random(),.186f,.038f+.076f*random(),DebrisKind::Rosette});
        else if(t<.48f)
            samples.push_back({x,z,azimuth,.055f+.12f*random(),.034f,.008f,DebrisKind::Twig});
        else
            samples.push_back({x,z,azimuth,.022f+.049f*random(),pine?.09f:.26f+.24f*random(),.005f+.016f*random(),DebrisKind::Leaf});
    }
    return samples;
}
}
