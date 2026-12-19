#pragma once

#include <rocky_env/EnvApi.h>
#include <rocky_env/VoxelWeather.h>
#include <vsg/maths/transform.h>
#include <algorithm>
#include <cmath>

namespace vsgraysim::viewport3d {

// Snapshot for one presented frame. Celestial directions use ECEF so a
// weather chart or terrain tile can change its local axes independently.
struct EnvironmentLightingFrame {
    rockyenv::AtmosphereState atmosphere;
    vsg::vec3 sunECEF, moonECEF;
    uint64_t frameIndex = 0;
    double seconds = 0, hoursUtc = 0;
    int year = 0, month = 0, day = 0;
    float lutTurbidity = 1.f;
    bool sunEnabled = true, moonEnabled = true, displayAtmosphere = true;

    rockyenv::AtmosphereState inLocalFrame(const vsg::dmat4& localToWorld) const {
        const auto worldToLocal = vsg::inverse(localToWorld);
        auto local = [&](const vsg::vec3& direction) {
            const auto d = worldToLocal*vsg::dvec4(direction.x,direction.y,direction.z,0.);
            return vsg::vec3(d.x,d.y,d.z);
        };
        auto light = atmosphere;
        light.sun_dir_enu = local(sunECEF);
        light.moon_dir_enu = local(moonECEF);
        light.sun_el_deg = float(vsg::degrees(std::asin(std::clamp(light.sun_dir_enu.y,-1.f,1.f))));
        light.moon_el_deg = float(vsg::degrees(std::asin(std::clamp(light.moon_dir_enu.y,-1.f,1.f))));
        if (!sunEnabled) light.sun_light = vsg::vec3{};
        if (!moonEnabled) {
            light.moon_light = vsg::vec3{};
            light.moon_phase = 0.f;
        }
        return light;
    }

    void apply(rockyenv::VoxelWeatherFrame& weather) const {
        weather.seconds = seconds;
        weather.sun = sunEnabled ? sunECEF : vsg::vec3{};
        weather.moon = moonECEF;
        weather.moonPhase = moonEnabled ? atmosphere.moon_phase : 0.f;
        weather.exposure = atmosphere.exposure;
        weather.turbidity = lutTurbidity;
        weather.displayAtmosphere = displayAtmosphere;
        weather.fogLight = atmosphere.horizon_color;
    }
};

} // namespace vsgraysim::viewport3d
