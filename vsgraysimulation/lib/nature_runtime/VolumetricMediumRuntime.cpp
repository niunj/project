#include <vsgraysim/nature/EnvironmentSystems.h>
#include <algorithm>
#include <cmath>
namespace vsgraysim::nature {
Spectrum VolumetricMediumRuntime::volume(const SkyConditions& s) {
    const float k=std::max(0.f,s.visibilityExtinction-s.precipitationExtinction);
    const float scale=std::clamp(s.heightScaleM,10.f,1200.f);
    // Allocate more of the existing aerial extinction to the shadowed
    // volume in broken cloud. Keep the clear and fully overcast limits.
    const float cover=std::clamp(s.cloudCover,0.f,1.f);
    const float broken=4.f*cover*(1.f-cover)*(1.f-std::clamp(s.overcast,0.f,1.f));
    const float moist=std::clamp((s.humidity-.45f)/.5f,0.f,1.f);
    // Broken, moist decks need spatially shadowed extinction up to the
    // mixing layer. This fraction is subtracted from the analytic air path.
    const float shafts=broken*moist;
    float fraction=(.46f+.32f*broken+.17f*shafts)*std::clamp(k*38000.f,0.f,1.f)*
        std::clamp(3.f+shafts-std::abs(s.eyeHeightM)/scale,0.f,1.f);
    return {fraction,std::clamp(4.5f/std::max(k,.00001f),600.f,4800.f+4200.f*broken+3400.f*shafts),scale,.12f+.62f*moist};
}
}
