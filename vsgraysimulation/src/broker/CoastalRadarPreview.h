#pragma once
#include "CoastalQueryPages.h"
#include "../earth/PulseWeather.h"
#include <vsgraysim/broker/SimDataBroker.h>
#include <vsgraysim/earth/VoxelEquipmentRuntime.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <simcore/NativeGeodesy.h>
#include <random>
#include <vsgraysim/task_runtime/InstanceTasks.h>
#include "CoastalImager.h"

namespace vsgraysim {
// Explicit, low-resolution surface preview for ocean projects. The GPU
// receiver and its unsupported-medium checks remain independent.
class CoastalRadarPreview {
    struct Channel {
        uint64_t nextPulse=0;
        RadarFrame frame;
    };
    std::map<uint32_t,Channel> channels_;
    static constexpr double c=299792458., pi=3.141592653589793;
    static void sample(RadarFrame& f,const earth::VoxelEquipmentSpec& spec,
                       const earth::VoxelSceneSnapshot& state,uint32_t pulse) {
        using namespace earth;
        const auto a=voxelEquipmentAperture(spec,state);
        const auto& r=*spec.sensor.radar;
        const auto world=simcore::geo::nativegeo::makeEnuToWorldMatrix(state.anchor);
        const auto xyz=world*a.position;
        const auto llh=simcore::geo::nativegeo::ecefToGeodetic(xyz.x,xyz.y,xyz.z);
        f.latitude=llh.x; f.longitude=llh.y; f.altitude=llh.z;
        const auto east=simcore::geo::nativegeo::geoEast(llh.x,llh.y);
        const auto north=glm::cross(simcore::geo::nativegeo::geoUp(llh.x,llh.y),east);
        const auto bearing=[&](const glm::dvec3& d){
            const glm::dvec3 axis(world*glm::dvec4(d,0.));
            return std::fmod(float(std::atan2(glm::dot(axis,east),glm::dot(axis,north))*180/pi+360.),360.f);
        };
        f.beam_az_deg=bearing(a.forward);
        const auto right=glm::normalize(glm::cross(a.forward,a.up));
        const auto up=glm::cross(right,a.forward);
        const double spread=std::tan(std::min(.6,r.beam_width_rad)*.7);
        const auto offset=size_t(pulse)*r.n_fast;
        if(r.receiver_noise_iq_rms>0) {
            std::mt19937 gen(uint32_t(f.frame_id*r.cpi_pulses+pulse)^f.sensor_id);
            std::normal_distribution<float> noise(0,float(r.receiver_noise_iq_rms/std::sqrt(2.)));
            for(uint32_t i=0;i<r.n_fast;++i) f.rd_map[offset+i]={noise(gen),noise(gen)};
        }
        if(state.ocean->densityAt(a.position,state.timeSeconds())>0)return;
        const auto velocity=spec.mountObject.empty()?glm::dvec3(0.):state.objects.at(spec.mountObject).velocity;
        const auto medium=pulseWeather(state,r,a,state.timeSeconds(),velocity);
        double clutterLimit=medium.endM;
        // Nine actual ray/scene intersections per pulse. Relative amplitude,
        // no calibrated RCS, multiple scattering, or subsurface propagation.
        std::array<glm::dvec3,9> rays;
        for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x)
            rays[3*(y+1)+x+1]=glm::normalize(a.forward+right*(x*spread)+up*(y*spread));
        VoxelSceneSnapshot selected;
        const auto& geometry=coastal::candidates(state,a.position,rays,r.range_max_m,selected);
        for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x) {
            const auto d=rays[3*(y+1)+x+1];
            auto hit=raycastVoxelScene(geometry,a.position,d,r.range_max_m);
            double range=hit?hit->distance:r.range_max_m;
            double water=range;
            const bool sea=state.ocean->intersectSurface(a.position,d,state.timeSeconds(),range,water);
            if(!sea&&!hit)continue;
            if(sea)range=water;
            if(x==0&&y==0)clutterLimit=std::min(clutterLimit,range);
            if(range<r.range_min_m||range>=r.range_max_m)continue;
            const auto point=a.position+d*range;
            const auto normal=sea?state.ocean->surface(point.x,point.z,state.timeSeconds()).normal:hit->normal;
            const auto bin=std::llround((range-r.range_min_m)*2*f.sample_rate_hz/c);
            if(bin<0||bin>=r.n_fast)continue;
            const auto voltage=weatherTransmission(medium,range)*std::sqrt(r.transmit_power_w)*std::max(0.,-glm::dot(d,normal))
                *std::exp(-.5*(x*x+y*y))/std::max(1.,range*range);
            spec.previewWaveform.add(f.rd_map.data()+offset+bin,r.n_fast-bin,
                std::polar(float(voltage),float(std::remainder(-4*pi*range/r.lambda,2*pi))));
            if(f.ground&&pulse==r.cpi_pulses/2&&!sea&&hit&&state.objects.at(hit->object).role=="terrain") {
                RadarFrame::GroundSample p{bearing(d),float(range),float(voltage*voltage)};
                if(p.valid())f.ground->push_back(p);
            }
        }
        if(medium.rmsAtOneM>0){
            const double dr=c/(2*f.sample_rate_hz);
            std::mt19937 gen(uint32_t(f.frame_id*2654435761u)^f.sensor_id^0x7261696eu);
            std::normal_distribution<float> normal(0.f,float(std::sqrt(.5)));
            const auto rotation=std::polar(1.f,medium.phase);
            for(unsigned i=0;i<r.n_fast;++i){
                const double range=r.range_min_m+i*dr;
                if(range>=clutterLimit)break;
                const std::complex<float> speckle{normal(gen),normal(gen)};
                if(range<std::max(.5*dr,double(medium.startM)))continue;
                const auto scale=medium.rmsAtOneM*weatherTransmission(medium,range)/float(std::max(1.,range));
                spec.previewWaveform.add(f.rd_map.data()+offset+i,r.n_fast-i,rotation*speckle*scale);
            }
        }
    }
public:
    explicit CoastalRadarPreview(const earth::VoxelEquipmentConfig& config,double step) {
        auto& registry=EquipmentRegistry::instance();
        for(const auto& e:config.equipment)
            if(registry.findById(e.sensor.id) || (e.sensor.radar?
               (e.equipment.type!=SensorType::RADAR||int(e.sensor.output)!=0||e.sensor.radar->prf*step>16):
               (e.equipment.type!=SensorType::VIS||int(e.sensor.output)!=4||
                e.sensor.profile.width>96||e.sensor.profile.height>64||e.sensor.period_seconds<.2)))
                throw std::invalid_argument("coastal preview requires unique P0 pulse radars or bounded P4 visible imagers");
        auto& broker=SimDataBroker::instance();
        broker.enableHostFrameCache(true);
        for(const auto& e:config.equipment) {
            channels_.try_emplace(e.sensor.id);
            broker.resetEquipmentChannel(e.sensor.id);
            registry.registerEquipment(e.equipment);
        }
    }
    ~CoastalRadarPreview() {
        for(const auto& [id,channel]:channels_) {
            EquipmentRegistry::instance().unregisterEquipment(id);
            SimDataBroker::instance().resetEquipmentChannel(id);
        }
        SimDataBroker::instance().enableHostFrameCache(false);
    }
    void reset(uint32_t id){channels_.at(id)={};}
    template<class Reader>
    uint64_t advance(const earth::VoxelEquipmentConfig& config,const Reader& scene,tasks::InstanceTasks& executor) {
        auto& broker=SimDataBroker::instance();
        auto& registry=EquipmentRegistry::instance();
        const auto state=scene.snapshot();
        if(!state->tick)return 0;
        uint64_t samples=0;
        const auto previous=double(state->tick-1)*state->fixedStep;
        struct Pulse {
            const earth::VoxelEquipmentSpec* spec;
            Channel* channel;
            uint64_t ordinal;
            core::TimePoint end;
            bool complete=false;
        };
        // Store instructions only. One immutable truth sample per distinct
        // pulse time, even when many channels are on the same clock.
        std::map<core::TimePoint,std::vector<Pulse>> batches;
        for(const auto& e:config.equipment) {
            const auto id=e.sensor.id;
            auto& channel=channels_.at(id);
            const auto info=registry.findById(id);
            if(!info||!info->powered||!broker.isSubscribed(id)||
               (!e.mountObject.empty()&&!state->objects.count(e.mountObject))) {
                registry.setActive(id,false);
                channel={};
                continue;
            }
            if(!e.sensor.radar){
                tasks::Cadence(1./e.sensor.period_seconds).visit(core::fromSeconds(previous),core::fromSeconds(state->timeSeconds()),
                    [&](auto n,auto,auto end){
                        const auto sample=scene.sample(std::min(state->timeSeconds(),core::toSeconds(end)));
                        ++samples;
                        registry.setActive(id,coastal::image(e,*sample,n,end,executor));
                    });
                continue;
            }
            const auto& r=*e.sensor.radar;
            tasks::Cadence(r.prf).visit(core::fromSeconds(previous),core::fromSeconds(state->timeSeconds()),
                [&](auto index,auto start,auto end){batches[start].push_back({&e,&channel,index-1,end});});
        }
        for(auto& [start,jobs]:batches) {
            // On a late subscription a pulse can start before the oldest
            // available pose. Discard the incomplete CPI instead of extrapolating.
            if constexpr (std::is_same_v<Reader,earth::VoxelSceneReader>) {
                if(core::toSeconds(start)<scene.history().front()->timeSeconds()-1e-10) {
                    for(auto& job:jobs)*job.channel={};
                    continue;
                }
            }
            const auto sampled=scene.sample(core::toSeconds(start));
            samples+=jobs.size();
            executor.run(tasks::Stage::Equipment,jobs.size(),[&](size_t i){
                auto& job=jobs[i];
                const auto& e=*job.spec;
                auto& channel=*job.channel;
                const auto& r=*e.sensor.radar;
                const auto id=e.sensor.id;
                const auto n=job.ordinal;
                const auto pulse=uint32_t(n%r.cpi_pulses);
                auto& f=channel.frame;
                if(pulse==0) {
                    f={}; f.stage=0; f.sensor_id=id; f.platform_id=e.equipment.platform_id;
                    f.frame_id=n/r.cpi_pulses+1; f.surface_revision=state->contentRevision;
                    f.carrier_hz=c/r.lambda; f.prf=r.prf; f.coherent_pulses=r.cpi_pulses;
                    f.sample_rate_hz=r.sample_rate_hz>0?r.sample_rate_hz:r.bandwidth_hz;
                    f.range_min=r.range_min_m; f.range_max=r.range_max_m;
                    f.range_resolution=c/(2*r.bandwidth_hz); f.velocity_resolution=r.lambda*r.prf/(2*r.cpi_pulses);
                    f.pulse_width=r.pulse_width_s; f.bandwidth=r.bandwidth_hz;
                    f.receiver=RadarFrame::Receiver{core::toSeconds(start),r.receiver_noise_iq_rms};
                    f.resize(r.n_fast,r.cpi_pulses);
                    if(r.terrain_footprint)f.ground.emplace();
                } else if(channel.nextPulse!=n||f.empty())return;
                if(sampled->contentRevision!=f.surface_revision){ channel={}; return; }
                sample(f,e,*sampled,pulse);
                channel.nextPulse=n+1;
                if(pulse+1==r.cpi_pulses) {
                    f.sim_time=core::toSeconds(job.end); f.timestamp_ns=uint64_t(job.end);
                    job.complete=true;
                }
            });
            for(auto& job:jobs)if(job.complete)
                registry.setActive(job.spec->sensor.id,broker.publishRadar(job.channel->frame));
        }
        return samples;
    }
};
}
