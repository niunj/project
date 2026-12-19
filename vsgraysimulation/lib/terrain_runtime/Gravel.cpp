#include <vsgraysim/terrain_runtime/Gravel.h>
#include <cmath>

namespace vsgraysim::terrain {
std::vector<Pebble> gravel(int column,int row) {
    uint32_t key=(uint32_t(column)*0x9e3779b9u ^ uint32_t(row)*0x85ebca6bu ^ 0x6d2b79f5u)|1u;
    const auto random=[&]{
        key^=key<<13;key^=key>>17;key^=key<<5;
        return float(key>>8)/16777216.f;
    };
    std::vector<Pebble> stones;
    stones.reserve(240);
    // Continuous density field across patch edges, with far more chips than cobbles.
    for(int j=0;j<21;++j)for(int i=0;i<21;++i) {
        float x=column*4.f+(i+.07f+.86f*random())*(4.f/21);
        float z=row*4.f+(j+.07f+.86f*random())*(4.f/21);
        float patch=std::sin(x*1.65f+z*.78f+std::cos(z*2.4f))+
                    .63f*std::sin(z*4.36f-x*1.13f)+.48f*std::cos(x*8.1f+z*3.7f);
        float density=.17f+.23f*patch;
        if(random()>density)continue;
        float size=random();
        float radius=.007f+.053f*size*size*size*size;
        stones.push_back({x,z,radius,.5f+.47f*random(),.22f+.39f*random(),random()*6.2831853f,.15f+.8f*random()});
        // Small fragments gather around a parent, with no duplicated
        // candidates across the half-open cell boundaries.
        if(radius>.035f)for(int n=0;n<4;++n) {
            float a=random()*6.2831853f, r=radius*(1.35f+1.94f*random());
            float u=x+r*std::cos(a),v=z+r*std::sin(a);
            if(u>=column*4.f&&u<(column+1)*4.f&&v>=row*4.f&&v<(row+1)*4.f)
                stones.push_back({u,v,.006f+.009f*random(),.65f,.41f,a,.24f+.57f*random()});
        }
    }
    return stones;
}
}
