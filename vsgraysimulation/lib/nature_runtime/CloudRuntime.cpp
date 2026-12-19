#include <vsgraysim/nature/EnvironmentSystems.h>
#include <algorithm>
#include <cmath>
namespace vsgraysim::nature {
float CloudRuntime::shellWeight(float blend) {
    // Regional banks become undersampled before the atmosphere transitions
    // to orbital lighting. Fade the regional and global weather together.
    const float t=1.f-std::clamp(blend,0.f,1.f);
    return 1.f-t*t*t*t;
}
void CloudRuntime::organizeBank(Spectrum& c,Spectrum& r,const SkyConditions& s,
                                std::array<float,2> wind,std::array<double,2> travel,float phase,float weight) {
    const auto ramp=[](float x){x=std::clamp(x,0.f,1.f);return x*x*(3.f-2.f*x);};
    const float moisture=ramp((s.humidity-.25f)/.65f);
    const float strength=ramp((s.cloudCover-.24f)/.63f)*std::clamp(weight,0.f,1.f)*
        (1.f-ramp((s.overcast-.59f)/.38f))*(.49f+.51f*moisture);
    if(strength<=0.f||c[3]<=0.f||r[1]<=0.f)return;
    const double speed=std::hypot(wind[0],wind[1]);
    const double east=c[0]-travel[0],north=c[2]-travel[1];
    const double u=speed>0.?wind[0]/speed:1.,v=speed>0.?wind[1]/speed:0.;
    // Broad bent convergence zones, then narrower rolls at the wind scale.
    // Blend out the directional term in calm air where azimuth is unstable.
    const double along=(east*u+north*v)*.001,cross=(north*u-east*v)*.001;
    const double ridge=.39*cross+1.32*std::sin(.154*along+phase)+phase;
    const double front=.51*std::sin(ridge)+.29*std::cos(.235*along-.58*ridge)
                      +.20*std::sin(.91*cross+.21*along+phase);
    const double still=.54*std::sin(.00034*north+phase)+.46*std::cos(.00026*east-phase);
    const float flow=ramp(float(speed)*.25f);
    const float lift=ramp(.52f+.78f*float(std::lerp(still,front,flow)));
    const float rain=ramp(s.rain/12.f+s.snow/5.f);
    const float wet=std::lerp(lift,1.f,.31f*rain);
    const float base=c[1]-.82f*r[1];
    const float room=std::max(0.f,(s.topM-base)/2.8f-r[1]);
    const float rise=std::min(room,.62f*r[1])*strength*wet;
    r[1]+=rise;
    c[1]+=.82f*rise;
    // A wider moist skirt links adjoining cells, with room for shafts
    // between streets. Thin the leeward side without dropping object IDs.
    r[0]*=1.f+strength*(.04f+(.59f+.38f*flow)*wet);
    r[2]*=1.f+strength*(-.19f+.72f*wet);
    c[3]*=1.f+strength*(.83f*wet-.60f);
    r[3]=2.4f*std::max(r[0],r[2]);
}
void CloudRuntime::developBank(Spectrum& c,Spectrum& r,const Spectrum& seed,float top,float wind,float growth) {
    if(growth<=0||c[3]<=0||r[1]<=0)return;
    // Grow into the available space above the condensation level. Distinct
    // bank aspect ratios persist through advection, with no camera inputs.
    const float base=c[1]-.82f*r[1];
    const float room=std::max(0.f,(top-base)/2.80f-r[1]);
    const float column=std::clamp(.68f*seed[2]+.32f*seed[3],0.f,1.f);
    const float gain=std::clamp(growth,0.f,1.f);
    const float lift=std::min(.88f*r[1],room)*gain*(.19f+.81f*column);
    const float depth=(r[1]+lift)/r[1];
    const float stretch=1+gain*std::clamp(wind/16.f,0.f,1.f)*(.09f+.32f*seed[3]);
    const float width=1/std::sqrt(stretch);
    r[0]*=stretch;
    r[2]*=width;
    r[1]+=lift;
    c[1]=base+.82f*r[1];
    c[3]/=stretch*width*depth;
    r[3]=2.40f*std::max(r[0],r[2]);
}
Spectrum CloudRuntime::profile(const SkyConditions& s) {
    auto unit=[](float x){return std::clamp(x,0.f,1.f);};
    float depth=unit((s.topM-s.baseM-250)/2000);
    float load=unit(s.rain/18+s.snow/8);
    float moisture=unit(.55f*s.humidity+.45f*s.cloudCover);
    return {depth*(1-.74f*unit(s.overcast)),unit(s.windMps/22)*depth,moisture,load};
}
}
