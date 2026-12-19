#include <vsgraysim/nature/EnvironmentSystems.h>
#include <vsgraysim/nature/SurfaceSystems.h>
#include <cmath>
#include <stdexcept>
using namespace vsgraysim::nature;
void check(bool value){if(!value)throw std::logic_error("nature contract failed");}
int main(){
    const auto& air=AtmosphereRuntime::earth();
    const auto zenith=air.upward(0,1),horizon=air.upward(0,0),space=air.upward(100000,1);
    check(std::abs(zenith[0]-8500)<5 && std::abs(zenith[1]-1200)<5);
    check(horizon[0]>30*zenith[0] && horizon[1]>70*zenith[1] && space[0]<.01f);
    for(const auto& c:air.diffuse)for(float channel:c)
        check(std::isfinite(channel)&&channel>=0&&channel<1);
    check(air.diffuse[23][2]>air.diffuse[23][0] && air.diffuse[23][2]>air.diffuse[0][2]);
    SkyConditions sky{};
    sky.sun={.8f,.6f,0,0};
    sky.moon={-.8f,.6f,0,0};
    sky.visibilityExtinction=.0005f;
    sky.heightScaleM=120;
    sky.baseM=600;
    sky.topM=2600;
    const auto clear=EnvironmentLighting::project(sky);
    check(clear.moment[0]>0 && clear.moment[1]==0);
    sky.lunar=true;
    check(EnvironmentLighting::project(sky).moment[0]<0);
    check(CloudRuntime::shellWeight(0)==0&&CloudRuntime::shellWeight(1)==1);
    check(CloudRuntime::shellWeight(.25f)>.25f&&CloudRuntime::shellWeight(.25f)<CloudRuntime::shellWeight(.5f));
    Spectrum center={0,1082,0,.08f},radii={800,100,700,1920};
    CloudRuntime::developBank(center,radii,{1,0,.8f,.7f},1600,14,1);
    check(std::abs(center[1]-.82f*radii[1]-1000)<.001f && center[1]+1.98f*radii[1]<=1600);
    check(radii[1]>100 && radii[0]>800 && radii[2]<700);
    check(std::abs(center[3]*radii[0]*radii[1]*radii[2]/(.08f*800*100*700)-1)<1.e-5f);
    auto front=sky;
    front.humidity=.9f;
    front.cloudCover=.83f;
    const auto bank=[&](const SkyConditions& weather,float drift) {
        Spectrum c={drift,1082,0,.08f},r={800,100,700,1920};
        CloudRuntime::organizeBank(c,r,weather,{9,0},{drift,0},.52f,1);
        check(std::abs(c[1]-.82f*r[1]-1000)<.001f&&c[1]+1.98f*r[1]<=weather.topM);
        check(c[3]>0&&std::abs(r[3]-2.4f*r[0])<.001f);
        return r;
    };
    check(bank(front,0)==bank(front,12500));
    check(bank(sky,0)[0]==800&&bank(front,0)[0]>800);
    auto dryFront=front;
    dryFront.humidity=.1f;
    check(bank(dryFront,0)[0]<bank(front,0)[0]);
    check(VolumetricMediumRuntime::volume(front)[0]>VolumetricMediumRuntime::volume(sky)[0]);
    const auto wetAir=VolumetricMediumRuntime::volume(front);
    const auto dryAir=VolumetricMediumRuntime::volume(dryFront);
    check(wetAir[0]>dryAir[0]&&wetAir[0]<=1.f&&wetAir[1]>dryAir[1]);
    for (int i=0;i<=20;++i) {
        front.cloudCover=i*.05f;
        front.humidity=1.f;
        const auto volume=VolumetricMediumRuntime::volume(front);
        check(volume[0]>=0.f&&volume[0]<=1.f&&volume[1]<=12400.f);
    }
    auto clearCloud=CloudRuntime::profile(sky);
    auto dryMist=VolumetricMediumRuntime::volume(sky);
    sky.overcast=sky.humidity=sky.cloudCover=1;
    sky.rain=12;
    sky.windMps=16;
    auto storm=CloudRuntime::profile(sky);
    check(storm[0]<clearCloud[0]&&storm[1]>0&&storm[2]>0&&storm[3]>0);
    check(EnvironmentLighting::project(sky).moment[0]==0);
    check(dryMist[0]>0&&VolumetricMediumRuntime::volume(sky)[3]>dryMist[3]);
    sky.eyeHeightM=4000;
    check(VolumetricMediumRuntime::volume(sky)[0]==0);
    sky.eyeHeightM=0;
    sky.precipitationExtinction=sky.visibilityExtinction;
    check(VolumetricMediumRuntime::volume(sky)[0]==0);
    Profile p;
    Conditions c;
    c.windMps=9;
    c.windAzimuthDegrees=90;
    auto sea=evaluate(p,c);
    check(sea.windXZ[0]==9 && std::abs(sea.windXZ[1])<1.e-5f);
    c.headingDegrees=90;
    c.snow=1;
    auto snow=evaluate(p,c);
    check(snow.windXZ[1]==-9 && std::abs(snow.grassWind[1])<sea.grassWind[0]);
    check(snow.surface.plants[0]<sea.surface.plants[0]);
    c.currentXZ={2,-1};
    c.seconds=86400.*900;
    p.water.body=WaterBody::River;
    p.water.suspendedMatterPerM=.42f;
    auto river=evaluate(p,c);
    check(river.surface.flow==evaluate(p,c).surface.flow);
    check(river.surface.water[0]==.42f&&river.surface.water[1]<sea.surface.water[1]);
    c.seconds+=.02;
    check(river.surface.flow[2]!=evaluate(p,c).surface.flow[2]);
    p.water.body=WaterBody::Lake;
    check(evaluate(p,c).surface.water[3]<river.surface.water[3]);
    p.terrain.heightBlend=NAN;
    try{evaluate(p,c);}catch(const std::invalid_argument&){return 0;}
    return 1;
}
