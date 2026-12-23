#pragma once
#include <vsgraysim/task_runtime/InstanceTasks.h>
#include "CoastalQueryPages.h"
#include <vsgraysim/earth/VoxelEquipmentRuntime.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <simcore/NativeGeodesy.h>
#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/render/NativeEnvironment.h>

namespace vsgraysim::coastal {
// Explicit P4 surface preview. No radiometric calibration, underwater imaging or
// detector raw data. Only TV can use this path. Infrared always goes through the spectral receiver.
inline bool image(const earth::VoxelEquipmentSpec& spec,const earth::VoxelSceneSnapshot& state,
                  uint64_t ordinal,core::TimePoint deadline,tasks::InstanceTasks& executor){
    using namespace earth;
    const auto& p=spec.sensor.profile;
    const auto a=voxelEquipmentAperture(spec,state);
    const auto right=glm::normalize(glm::cross(a.forward,a.up)),up=glm::cross(right,a.forward);
    const auto fov=glm::radians(double(p.fov_deg)),scale=std::tan(fov*.5);
    const auto world=simcore::geo::nativegeo::makeEnuToWorldMatrix(state.anchor);
    const auto xyz=world*a.position;
    const auto llh=simcore::geo::nativegeo::ecefToGeodetic(xyz.x,xyz.y,xyz.z);
    const auto weather=state.weather.sample(state.timeSeconds());
    const auto seconds=state.timeSeconds();
    render::NativeVoxelScene frame;
    const auto& anchor=state.anchor;
    frame.anchor={anchor.lat_deg,anchor.lon_deg,anchor.alt_m,anchor.heading_deg};
    frame.timeSeconds=seconds;
    frame.weather=nativeSceneWeather(state,seconds);
    auto input=render::nativeEnvironmentInput(frame);
    input.drawClouds=false;
    const auto env=render::evaluateNativeEnvironment(input);
    auto luminance=[](const auto& rgb){return .2126*rgb[0]+.7152*rgb[1]+.0722*rgb[2];};
    const auto direct=[&](const glm::dvec3& n){
        auto cosine=[&](const auto& d){return std::max(0.,n.x*d[0]+n.y*d[1]+n.z*d[2]);};
        return (cosine(env.sunDirection)*luminance(env.sunlight)+
                cosine(env.moonDirection)*luminance(env.moonlight))/3.141592653589793;
    };
    const double ambient=luminance(env.skyLight);
    const double horizon=luminance(env.horizonColor),zenith=luminance(env.zenithColor);
    const double exposure=std::max(.001,double(p.detector.integration_ms));
    std::vector<float> pixels(size_t(p.width)*p.height);
    constexpr double far=2200.;
    // Reject a page only when all pixel rays in the scanline miss its bounds.
    executor.run(tasks::Stage::Equipment,p.height,[&](size_t y){
        std::vector<glm::dvec3> rays(p.width);
        for(unsigned x=0;x<p.width;x++)
            rays[x]=glm::normalize(a.forward+right*((2*x+1.-p.width)*scale/p.width)+up*((p.height-2.*y-1.)*scale/p.width));
        VoxelSceneSnapshot selected;
        const auto& geometry=candidates(state,a.position,rays,far,selected);
        for(unsigned x=0;x<p.width;x++){
            auto d=rays[x];
            auto hit=raycastVoxelScene(geometry,a.position,d,far);
            double range=hit?hit->distance:far;
            double water=range;
            const bool sea=state.ocean->intersectSurface(a.position,d,seconds,range,water);
            const double sky=std::lerp(horizon,zenith,std::max(0.,d.y));
            double value=sky;
            if(sea){
                range=water;
                const auto q=a.position+d*range;
                const auto n=state.ocean->surface(q.x,q.z,seconds).normal;
                const auto fresnel=.02+.98*std::pow(1.-std::clamp(-glm::dot(n,d),0.,1.),5.);
                const auto reflected=glm::reflect(d,n);
                value=.06*(ambient+direct(n))*(1.-fresnel)+
                      fresnel*std::lerp(horizon,zenith,std::max(0.,reflected.y));
            }else if(hit){
                const auto& obj=geometry.objects.at(hit->object);
                const auto& m=obj.material;
                double gray=.44;
                if(m.is_object()&&m.contains("color_rgba")){
                    const auto& c=m.at("color_rgba");
                    gray=.2126*c.at(0).get<double>()+.7152*c.at(1).get<double>()+.0722*c.at(2).get<double>();
                }
                value=gray*(ambient+direct(hit->normal));
            }
            const auto trans=std::exp(-3.912*range/std::max(10.,weather.visibility));
            value=sky+(value-sky)*trans;
            pixels[size_t(y)*p.width+x]=float(std::sqrt(std::clamp(value*exposure,0.,1.)));
        }
    });
    auto stamp=[&](auto& f){
        f.frame_id=ordinal;f.sim_time=core::toSeconds(deadline);f.timestamp_ns=uint64_t(deadline);
        f.sensor_id=spec.sensor.id;f.platform_id=spec.equipment.platform_id;f.surface_revision=state.contentRevision;
        f.latitude=llh.x;f.longitude=llh.y;f.altitude=llh.z;f.width=p.width;f.height=p.height;f.stage=4;
    };
    VisFrame f;stamp(f);f.intensity=std::move(pixels);f.fov=fov;f.exposure_time=exposure*.001;
    f.wavelength=.5*(p.band.lambda_min+p.band.lambda_max)*1.e9;
    return SimDataBroker::instance().publishVis(f);
}
}
