#include "rocky_env/EnvPhysicsService.h"
#include "rocky_env/EnvApi.h"
#include <vsgraysim/scene_adapter/SceneMathBridge.h>
#include "AtmospherePhysics.h"
#include <stdexcept>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace rockyenv {
namespace sensor {

void EnvPhysicsService::bind(IEnvStack* stack) {
    envStack_=stack;bandAtmo_=nullptr;physical_state_valid_=false;
    std::lock_guard<std::mutex> lock(ocean_cache_mutex_);
    oceanSampler_=nullptr;foam_cached_=false;++ocean_generation_;
    seaTempK_=0;beaufort_=-1;
}

void EnvPhysicsService::update(const EnvFrame& frame) {
    update(frame.time_sec,frame.hours_utc,frame.cloud_cover,frame.wind_speed,frame.precipitation);
    if(envStack_) return;
    SensorAtmosphere::update({simcore::toBody(frame.model),frame.year,frame.month,frame.day,
        frame.hours_utc,frame.time_sec,frame.visibility,frame.cloud_cover,frame.wind_speed,
        frame.precipitation,frame.cloud_base_m});
}

void EnvPhysicsService::update(double simTime, double hoursUtc,
                               double cloudCover, double windSpeed, double precip) {
    (void)windSpeed;   // B6 雷达海杂波消费 (海况), 红外/可见光链暂不使用
    simTime_ = simTime;
    hoursUtc_ = hoursUtc;
    precip_ = (precip >= 0.0) ? std::clamp(precip, 0.0, 1.0) : 0.0;
    bandAtmo_=nullptr;physical_state_valid_=false;

    // 缺省真值 (无栈 / 栈查询失败时的回退)
    cloudCover_ = cloudCover >= 0.0 ? std::clamp(cloudCover,0.0,1.0) : 0.0;
    cloudBaseM_ = 1200.0;
    sunLight_ = 1.0;
    isDay_ = 1.0;
    visibilityM_ = 10000.0;
    sunDirEnu_ = glm::vec3(0.3f, 0.8f, 0.2f);   // 与旧管线硬编码方向一致
    seaTempK_ = 0.0;
    {
        std::lock_guard<std::mutex> lock(ocean_cache_mutex_);
        oceanSampler_=nullptr;foam_cached_=false;++ocean_generation_;
    }
    beaufort_ = -1;

    if (!envStack_) return;

    // 批次2: 谱大气能力缓存 (sky 模块实现 bandSky; 无实现保持 nullptr 走基线路径)
    bandAtmo_ = envStack_->query<IAtmosphereQuery>();

    // 大气光照真值 (sky 模块每帧产出; 与天空渲染画面同源)
    if (auto* sky = envStack_->module("sky")) {
        if (auto* lp = dynamic_cast<ILightingProvider*>(sky)) {
            AtmosphereState st;
            if (lp->getAtmosphereState(st)) {
                sunLight_ = std::clamp(
                    std::max({st.sun_light.r, st.sun_light.g, st.sun_light.b}), 0.0f, 1.0f);
                isDay_ = std::clamp(double(st.is_day), 0.0, 1.0);
                sunElevationDeg_=st.sun_el_deg;physical_state_valid_=true;
                if (st.visibility > 0.0f) visibilityM_ = double(st.visibility);
                if (vsg::length(st.sun_dir_enu) > 0.5f) sunDirEnu_ = simcore::toBody(st.sun_dir_enu);
            }
        }
    }

    // 云真值 (与云渲染画面同源)
    if (auto* cloud = envStack_->module("cloud")) {
        if (auto* cq = dynamic_cast<ICloudQuery*>(cloud)) {
            float cov = 0.0f, base = 0.0f;
            if (cq->cloudBase(base)) cloudBaseM_ = double(base);
            cov = cq->totalCoverage();
            cloudCover_ = (cloudCover >= 0.0) ? std::clamp(cloudCover, 0.0, 1.0)
                                              : double(cov);
        } else if (cloudCover >= 0.0) {
            cloudCover_ = std::clamp(cloudCover, 0.0, 1.0);
        }
    } else if (cloudCover >= 0.0) {
        cloudCover_ = std::clamp(cloudCover, 0.0, 1.0);
    }

    // 批次3: 海洋真值 (与海面渲染同源; EnvAnswer 下发供 B6 海杂波/海面背景消费)
    if (auto* oc = envStack_->module("ocean")) {
        if (auto* os = dynamic_cast<IOceanSampler*>(oc)) {
            seaTempK_ = os->seaTempK();
            beaufort_ = os->seaState().beaufort;
            // Metadata is cheap. Spatial samples may require a complete CPU
            // IFFT: defer them until a consumer explicitly requests ocean data.
            std::lock_guard<std::mutex> lock(ocean_cache_mutex_);
            oceanSampler_=os;
        }
    }
}

double EnvPhysicsService::representativeFoam() const {
    std::lock_guard<std::mutex> lock(ocean_cache_mutex_);
    if(!oceanSampler_)return 0;
    if(!foam_cached_||foam_generation_!=ocean_generation_||foam_time_!=simTime_) {
        // Retain the original 16 locations and exact update timestamp. Only
        // publish the cache after all samples succeed; exceptions are retryable.
        double sum=0;
        for(int i=0;i<4;++i)for(int k=0;k<4;++k)
            sum+=oceanSampler_->foamCoverage(-300.0+200.0*i,-300.0+200.0*k,simTime_);
        foamFraction_=sum/16.;foam_time_=simTime_;foam_generation_=ocean_generation_;foam_cached_=true;
    }
    return foamFraction_;
}

EnvAnswer EnvPhysicsService::answer(const EnvRequest& req) const {return answerImpl(req,true);}
EnvAnswer EnvPhysicsService::answerAtmosphere(const EnvRequest& req) const {return answerImpl(req,false);}

EnvAnswer EnvPhysicsService::answerImpl(const EnvRequest& req,bool includeOcean) const {
    BandQuery query;
    if(bandAtmo_)query=[this](double lo,double hi,double elevation,double& sky,double& sigma,double& sun) {
        return bandAtmo_->bandSky(lo,hi,elevation,sky,sigma,sun);
    };
    auto e=evaluate(req,query);
    if(includeOcean) {
        e.sea_surface_temp_k=seaTempK_;
        e.foam_fraction=representativeFoam();
        e.beaufort=beaufort_;
    }

    return e;
}
} // namespace sensor
} // namespace rockyenv
