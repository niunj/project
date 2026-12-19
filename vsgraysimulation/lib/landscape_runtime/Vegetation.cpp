#include "Fields.h"

namespace vsgraysim::nature {
namespace {
std::uint64_t mix(std::uint64_t v) {
    v=(v^(v>>30))*0xbf58476d1ce4e5b9ULL;
    v=(v^(v>>27))*0x94d049bb133111ebULL;
    return v^(v>>31);
}
double unit(std::uint64_t v){return double(mix(v)>>11)*0x1.0p-53;}
}
std::vector<PlantInstance> Snapshot::distribute(Region bounds,double step,float slope) const {
    detail::check(bounds);
    detail::require(std::isfinite(step)&&step>0&&slope>=0&&slope<=90,"invalid vegetation query");
    const auto cell=[&](double v){
        detail::require(std::abs(v/step)<1e12,"vegetation grid out of range");
        return std::int64_t(std::floor(v/step));
    };
    auto x0=cell(bounds.min.x),x1=cell(bounds.max.x),z0=cell(bounds.min.z),z1=cell(bounds.max.z);
    detail::require(double(x1-x0+1)*(z1-z0+1)<=2000000,"split the vegetation request into smaller tiles");
    std::vector<PlantInstance> out;
    for(auto z=z0;z<=z1;++z)for(auto x=x0;x<=x1;++x) {
        const auto key=mix(std::uint64_t(x)+0x712315ULL)^mix(std::uint64_t(z)+0xa9871ULL);
        const XZ p{step*(x+.08+.84*unit(key+1)),step*(z+.08+.84*unit(key+2))};
        if(!bounds.contains(p))continue;
        const auto s=sample(p,slope);
        if(!s.plant)continue;
        const auto seed=key^mix(s.plant)^plants(s.plant)->seed;
        if(unit(seed+3)>=s.coverage)continue;
        out.push_back({s.plant,p,float(s.plantHeight*(.8+.4*unit(seed+4))),float(6.28318530718*unit(seed+5))});
    }
    return out;
}
}
