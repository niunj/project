#include <vsgraysim/vegetation_runtime/GrassBlade.h>
#include <algorithm>
#include <cmath>

namespace vsgraysim::vegetation {
namespace {
float ramp(float x) {
    x=std::clamp(x,0.f,1.f);
    return x*x*(3-2*x);
}
}

GrassPatch grassPatch(float x,float z,float length,float light,float gx,float gz) {
    // Continuous fields span patch and terrain boundaries. The dry fraction
    // is a visual estimate; it does not change soil moisture in simulation.
    float ridge=std::sin(.87f*x+.52f*z+.87f*std::sin(1.06f*z-.24f*x));
    float pocket=std::sin(2.23f*z-1.37f*x+.58f*ridge)+.45f*std::sin(3.68f*x+1.95f*z);
    float lay=ramp((.49f*ridge+.57f*pocket-.20f)*1.48f);
    float dry=light*(.11f+.34f*ramp(.52f*ridge-.34f*pocket+.32f)+.13f*lay);
    float angle=.68f+.45f*std::sin(.77f*x-.42f*z)+.35f*ridge;
    return {length,dry,lay,angle,gx,gz};
}

GrassBlade grassBlade(const GrassPatch& patch,float bearing,uint32_t seed) {
    auto sample=[&]{
        seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
        return float(seed>>8)/16777216.f;
    };
    GrassBlade blade;
    float age=sample();
    blade.dryness=sample()<patch.dryFraction?(.76f+.24f*age):(.31f*age);
    float lay=std::clamp(patch.lodging*(.76f+.41f*sample())+.16f*blade.dryness,0.f,1.f);
    float drop=sample(),twist=(sample()-.5f)*1.72f;
    float angle=bearing+lay*std::remainder(patch.layAngle-bearing,6.2831853f);
    float length=patch.length*(.66f+.62f*sample());
    float width=.00075f+.00138f*sample();
    float base=.048f+.21f*drop+.18f*lay;
    float bend=.56f+1.66f*drop+.40f*blade.dryness;
    // Integrate a unit tangent, rather than shearing the top of a quad.
    // Lodged shoots arch close to the local slope, with lifted roots.
    float x=0,y=0,z=0;
    for(unsigned i=0;i<=GrassBlade::segments;i++) {
        float t=float(i)/GrassBlade::segments;
        if(i) {
            float s=t-.5f/GrassBlade::segments;
            float lean=std::lerp(base+bend*s*(.42f+.58f*s),.19f+1.53f*ramp(1.73f*s),lay);
            float yaw=angle+.62f*twist*s*s;
            float step=length/GrassBlade::segments;
            float dx=std::cos(yaw)*std::sin(lean),dz=std::sin(yaw)*std::sin(lean);
            float dy=std::cos(lean)+(patch.slopeX*dx+patch.slopeZ*dz)*(.38f+.62f*lay);
            step/=std::sqrt(dx*dx+dy*dy+dz*dz);
            x+=dx*step;y+=dy*step;z+=dz*step;
        }
        float half=width*(.92f+.73f*t)*(1.f-t*t);
        float turn=angle+twist*t;
        blade.sections[i]={{x,y,z},{-std::sin(turn)*half,0.f,std::cos(turn)*half}};
    }
    return blade;
}
}
