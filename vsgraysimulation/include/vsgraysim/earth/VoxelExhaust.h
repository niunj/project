#pragma once
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/earth/NativeSnapshotMath.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <vector>

namespace vsgraysim::earth {
inline constexpr size_t maximumOpticalMedia=16;
// Optical media only: no occupancy, rigid body, collision or guidance substitution.
// Negative flow slot carries smoke single-scattering albedo; zero denotes fire.
// Four extinction bands
// remain TV/SWIR/MWIR/LWIR. Legacy jet packets retain their original interpretation.
inline std::vector<std::array<float,16>> sampleVoxelExhaust(const VoxelSceneSnapshot& scene) {
    std::vector<std::array<float,16>> result;
    const auto vector=[](const auto& p){return glm::dvec3(p[0].template get<double>(),p[1].template get<double>(),p[2].template get<double>());};
    for(const auto& [id,body]:scene.objects) {
        if(!body.parentId.empty()||!body.volume||body.massKg()<=0)continue;
        const auto append=[&](const nlohmann::json& e) {
            const double time=scene.timeSeconds(),start=e.value("start_seconds",0.),end=e.value("end_seconds",1.e12);
            if(time<start||time>=end)return;
            const double age=time-start,fade=e.value("fade_seconds",0.);
            const double power=e.value("power",1.)*(fade>0?std::clamp((end-time)/fade,0.,1.):1.);
            if(power<=0)return;
            const auto pose=detail::snapshotPose(body.pose(scene.tick,scene.fixedStep));
            const bool absolute=e.value("space",std::string("object"))=="scene";
            auto origin=absolute?vector(e.at("nozzle_local_m")):detail::transformPosition(pose,vector(e.at("nozzle_local_m")));
            if(e.contains("drift_mps"))origin+=vector(e.at("drift_mps"))*age;
            if(e.value("extinguish_underwater",false)&&scene.ocean&&scene.ocean->contains(origin.x,origin.z)&&
                origin.y<scene.ocean->surface(origin.x,origin.z,time).height)return;
            const auto d=pose*glm::dvec4(vector(e.at("axis_local")),0.);
            const auto direction=glm::normalize(absolute||e.value("axis_space",std::string())=="scene"?
                vector(e.at("axis_local")):glm::dvec3(d.x,d.y,d.z));
            const auto kind=e.value("kind",std::string("jet"));
            const bool smoke=kind=="smoke",fire=kind=="fire";
            const double radius=e.at("radius_m").get<double>()+e.value("expansion_mps",0.)*age;
            const double tau=e.value("cooling_seconds",0.);
            const double growth=e.value("growth_seconds",0.);
            const double grown=growth>0?std::clamp(age/growth,0.,1.):1.;
            if(grown<=0)return;
            const double temperature=293.15+(e.at("temperature_k").get<double>()-293.15)*power*(tau>0?std::exp(-age/tau):1.);
            std::array<float,16> packed{float(origin.x),float(origin.y),float(origin.z),float(radius),
                float(direction.x),float(direction.y),float(direction.z),float(e.at("length_m").get<double>()*power*grown),
                float(temperature),293.15f,float(time),float(fire?0.:smoke?-std::max(.0001,e.value("single_scattering_albedo",.08)):e.at("speed_mps").get<double>())};
            for(int i=0;i<4;++i)packed[12+i]=float(e.at("extinction_per_m")[i].get<double>()*power);
            if(result.size()==maximumOpticalMedia)throw std::runtime_error("active optical medium budget exceeded");
            result.push_back(packed);
        };
        if(body.provenance.contains("optical_exhaust"))append(body.provenance.at("optical_exhaust"));
        if(body.provenance.contains("optical_emitters"))for(const auto& e:body.provenance.at("optical_emitters"))append(e);
    }
    return result;
}
inline void sortOpticalMedia(std::vector<std::array<float,16>>& media,const auto& eye) {
    const glm::dvec3 observer{eye[0],eye[1],eye[2]};
    std::stable_sort(media.begin(),media.end(),[&](const auto& a,const auto& b){
        const auto center=[](const auto& p){return glm::dvec3(p[0]+p[4]*p[7]*.5,p[1]+p[5]*p[7]*.5,p[2]+p[6]*p[7]*.5);};
        const auto da=center(a)-observer,db=center(b)-observer;
        return glm::dot(da,da)>glm::dot(db,db);
    });
}
}
