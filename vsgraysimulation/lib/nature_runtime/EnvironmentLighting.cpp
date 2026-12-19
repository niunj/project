#include <vsgraysim/nature/EnvironmentSystems.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace vsgraysim::nature {
EnvironmentLighting EnvironmentLighting::project(const SkyConditions& s) {
    // Integrate a diffuse sky distribution onto a horizontal plane and two
    // vertical planes facing towards / away from the active luminary. The
    // directly visible disk is excluded. Retain only tilt and azimuth response,
    // so the horizontal reference irradiance still comes from the scene.
    const auto& dir=s.lunar?s.moon:s.sun;
    const float mu=std::clamp(dir[1],0.f,1.f);
    const float span=std::sqrt(std::max(0.f,1-mu*mu));
    const float clear=1-std::clamp(.65f*s.overcast+.35f*s.cloudCover,0.f,1.f);
    const float strength=clear*std::sqrt(mu)*(s.lunar?.45f:1.f);
    float horizontal=0,toward=0,away=0;
    // Equal solid angles, paired azimuths. CIE overcast and a forward
    // scattering lobe use a common normalized diffuse energy budget.
    constexpr int rows=8,columns=12;
    for(int i=0;i<rows;++i) {
        const float y=(i+.5f)/rows;
        const float radius=std::sqrt(1-y*y);
        for(int j=0;j<columns;++j) {
            const float x=radius*std::cos(std::numbers::pi_v<float>*(j+.5f)/columns);
            const float nu=x*span+y*mu;
            const float d=1.36f-1.2f*nu;
            const float halo=.64f/(d*std::sqrt(d));
            const float sky=std::lerp((3.f/7)*(1+2*y),1.25f-.38f*y,clear)
                +strength*(.30f*halo+.13f*nu*nu);
            toward+=sky*std::max(x,0.f);
            away+=sky*std::max(-x,0.f);
            horizontal+=sky*y;
        }
    }
    const float azimuth=std::clamp((toward-away)/horizontal,0.f,.48f)*strength/
        std::max(.001f,span);
    const float tilt=std::clamp((toward+away)/horizontal-1,-.22f,.25f);
    return {{dir[0]*azimuth,0,dir[2]*azimuth,1},
            {tilt+.04f*clear,tilt,tilt-.06f*clear,0}};
}
}
