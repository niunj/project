#include <vsgraysim/vegetation_runtime/VegetationRuntime.h>
#include <stdexcept>

namespace vsgraysim::vegetation {
std::vector<Leaf> meadow(unsigned level) {
    if(level>3)throw std::invalid_argument("unknown vegetation level");
    const unsigned step=level<2?1:1u<<(level-1);
    std::vector<Leaf> roots;
    roots.reserve((64/step)*(64/step)*(level==0?10:3));
    for(unsigned z=0;z<64;z+=step)for(unsigned x=0;x<64;x+=step) {
        const uint8_t cohort=(x%2||z%2)?0:(x%4||z%4)?1:2;
        const auto append=[&](uint8_t member){
            roots.push_back({(x+.5f)/64,(z+.5f)/64,cohort,member,member!=0});
        };
        append(0);
        append(1);
        append(4);
        if(level>0)continue;
        // The mid-range skeleton survives unchanged when close leaves fade.
        append(2);
        append(3);
        uint32_t seed=x*73856093u ^ z*19349663u ^ x*z*83492791u;
        const unsigned last=7+((seed^(seed>>9))%5);
        for(unsigned member=5;member<=last;++member)append(member);
    }
    return roots;
}

std::vector<Leaf> shrubSprays() {
    constexpr unsigned side=48;
    std::vector<Leaf> shoots;
    shoots.reserve(side*side*3);
    for(unsigned z=0;z<side;++z)for(unsigned x=0;x<side;++x)
        for(uint8_t member=16;member<19;++member)
            shoots.push_back({(x+.5f)/side,(z+.5f)/side,2,member,true});
    return shoots;
}

PatchSelection select(float d2,bool turf,bool shrub) {
    // Match the end (not the start) of the shader's continuous fades.
    return {d2>=23*23?3u:d2>=14*14?2u:d2>=7*7?1u:0u,
            d2<57*57, turf&&d2<80*80, shrub&&d2<72*72, shrub&&d2<48*48};
}
}
