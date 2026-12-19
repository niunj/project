#pragma once
#include <vsgraysim/render/NativeVoxelScene.h>
#include <algorithm>
#include <cmath>

namespace vsgraysim::render {

// One key per submitted view, independent of the scene archive revision.
// The same paused snapshot can be inspected under several skies or sections.
struct NativeEnvironmentHistory {
    struct Atmosphere {
        bool sky;
        NativeVec3 sun,moon,moonlight,horizon,zenith;
        float aerosol,planetary,phase,fog;
        bool accepts(const Atmosphere& old) const {
            if(sky!=old.sky || !sameDirection(sun,old.sun))return false;
            if(!sky)return true;
            // Use angular change, not just brightness. Rotating the sun at
            // constant irradiance moves a shadow without changing its energy.
            return sameDirection(moon,old.moon) && close(phase,old.phase,.035f) &&
                close(planetary,old.planetary,.05f) && close(aerosol,old.aerosol,.12f) &&
                closeRGB(horizon,old.horizon,.16f) && closeRGB(zenith,old.zenith,.16f) &&
                closeRGB(moonlight,old.moonlight,1.e-7f,.25f) &&
                // Reject a sudden change of one-kilometre optical depth.
                close(fog,old.fog,.00012f,.15f);
        }
    } atmosphere;

    struct Weather {
        float rain,snow,cover,overcast,base,top,sunTransmission,moonTransmission;
        bool accepts(const Weather& old) const {
            // Small changes of rates and a translating cloud bank are expected.
            // Cloud identity and wind displacement are still tested per object.
            const bool clear=std::max(cover,old.cover)<.01f;
            return close(rain,old.rain,1.f,.2f) && close(snow,old.snow,.4f,.2f) &&
                close(cover,old.cover,.10f) && close(overcast,old.overcast,.10f) &&
                close(sunTransmission,old.sunTransmission,.12f) &&
                close(moonTransmission,old.moonTransmission,.12f) &&
                (clear || (close(base,old.base,80.f,.025f)&&close(top,old.top,100.f,.025f)));
        }
    } weather;

    struct Water {
        bool present=false,belowDatum=false;
        NativeVec3 absorption{},scattering{};
        float coverage=0,wind=0,height=0;
        std::weak_ptr<const NativeWaterAppearance> appearance;
        bool accepts(const Water& old) const {
            if(!present||!old.present)return present==old.present;
            // Compare ownership, not raw addresses which may be recycled.
            return !appearance.owner_before(old.appearance)&&!old.appearance.owner_before(appearance)&&
                belowDatum==old.belowDatum && close(coverage,old.coverage,.06f) &&
                close(height,old.height,.05f) && close(wind,old.wind,1.f,.10f) &&
                closeRGB(absorption,old.absorption,.001f,.1f) &&
                closeRGB(scattering,old.scattering,.001f,.1f);
        }
    } water;

    NativeVoxelLayer layer;
    std::optional<NativeVoxelSection> section;
    bool solids;
    float wet,snow;
    nature::Profile surfaceProfile;
    NativeEnvironmentHistory(const NativeVoxelScene& scene,const NativeVoxelView& view)
        :atmosphere{view.skyParametersValid,view.sunDirection,view.moonDirection,view.moonlight,
            view.skyHorizon,view.skyZenith,view.aerosolDensity,view.planetaryBlend,view.moonPhase,view.fogExtinction},
         weather{scene.weather.rainMmHour,scene.weather.snowMmHour,scene.weather.cloudCover,
            scene.weather.overcast,scene.weather.cloudBaseM,scene.weather.cloudTopM,
            view.skyCloudTransmission,view.lunarCloudTransmission},
         layer(view.layer),section(view.section),solids(view.traceSolidVoxels),
         wet(scene.weather.surfaceWetness),snow(scene.weather.snowCover),surfaceProfile(view.nature) {
        if(!scene.ocean)return;
        const auto& sea=*scene.ocean;
        // Mirror the curved datum used by nativeOceanSolve. Wave motion is
        // handled by depth reprojection, not a new global key every frame.
        const double h=std::remainder(scene.anchor[3],360.)*0.017453292519943295;
        const double x=view.eye[0],z=view.eye[2];
        const double east=std::cos(h)*x-std::sin(h)*z,south=std::sin(h)*x+std::cos(h)*z;
        const double datum=sea.meanHeightM+sea.meanSlope[0]*x+sea.meanSlope[1]*z-
            .5*(std::max(sea.inverseEastRadius,0.f)*east*east+std::max(sea.inverseNorthRadius,0.f)*south*south);
        water={true,view.eye[1]<datum,sea.absorption,sea.scattering,scene.localOceanCoverage,
            sea.windSpeedMps,sea.meanHeightM,view.waterAppearance};
    }
    bool acceptsSky(const NativeEnvironmentHistory& old) const {
        return layer==old.layer && atmosphere.accepts(old.atmosphere)&&weather.accepts(old.weather);
    }
    bool acceptsSurfaces(const NativeEnvironmentHistory& old) const {
        // Exposure is deliberately absent. These histories hold linear HDR.
        return surfaceProfile==old.surfaceProfile && solids==old.solids && section==old.section && water.accepts(old.water) &&
            close(wet,old.wet,.08f)&&close(snow,old.snow,.08f);
    }
private:
    static bool close(float a,float b,float absolute,float relative=0.f) {
        return std::abs(a-b)<=absolute+relative*std::max(std::abs(a),std::abs(b));
    }
    static bool closeRGB(const NativeVec3& a,const NativeVec3& b,float absolute,float relative=0.f) {
        for(unsigned i=0;i<3;++i)if(!close(a[i],b[i],absolute,relative))return false;
        return true;
    }
    static bool sameDirection(const NativeVec3& a,const NativeVec3& b) {
        if(a==b)return true;
        const float lengths=std::hypot(a[0],a[1],a[2])*std::hypot(b[0],b[1],b[2]);
        // Two degrees. A missing light direction cannot match a valid one.
        return lengths>0.f && a[0]*b[0]+a[1]*b[1]+a[2]*b[2]>=.999390827f*lengths;
    }
};
}
