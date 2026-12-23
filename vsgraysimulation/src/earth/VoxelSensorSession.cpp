#include <vsgraysim/earth/VoxelSensorSession.h>
#include "VoxelEquipmentEnvironment.h"
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/render/NativeEnvironment.h>
#include <vsgraysim/render/NativeCloud.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <stdexcept>
namespace vsgraysim::earth {
using namespace rockyenv::sensor;
namespace {
// Keep the chart datum in the acceleration structure. The aperture shader
// samples the moving spectrum and wakes, without rebuilding a BLAS each tick.
constexpr auto waterId="__sensor_ocean";
VoxelSceneSensorData apertureGeometry(VoxelSceneSnapshotPtr snapshot,bool incremental){
    auto data=makeVoxelSceneSensorData(snapshot,incremental);
    if(!snapshot->ocean)return data;
    if(snapshot->objects.count(waterId))throw std::invalid_argument("reserved sensor ocean id");
    const auto& sea=*snapshot->ocean;
    auto mesh=std::make_shared<SensorMesh>();
    const uint32_t n=std::clamp(sea.referenceSize,2u,257u);
    const uint32_t material=data.materials.size();
    RadarMaterial water;water.emissivity=water.eps_mwir=water.eps_lwir=.98f;
    water.rho_tv=.02f;water.rho_swir=.005f;water.dielectric_model=1;
    water.spec_strength=1;water.spec_roughness=.18f;data.materials.push_back(water);
    const auto coord=[&](unsigned i){return sea.halfExtent*(2.*i/(n-1)-1.);};
    for(uint32_t z=0;z<n;++z)for(uint32_t x=0;x<n;++x){
        const double px=coord(x),pz=coord(z);
        mesh->positions.push_back({float(px),float(sea.meanSurface(px,pz).x),float(pz)});
        mesh->thermal.push_back({float(sea.temperature),.98f});
        mesh->material.push_back(material);
        if(x+1<n&&z+1<n){
            const uint32_t a=z*n+x;
            for(auto i:{a,a+n,a+1,a+1,a+n,a+n+1})mesh->indices.push_back(i);
        }
    }
    data.instances.push_back({waterId,mesh,glm::dmat4(1.),true});
    return data;
}

void publishCloudMedium(const VoxelSceneSnapshot& snapshot,double t,const glm::dvec3& eye,EnvAnswer& env){
    render::NativeVoxelScene frame;
    const auto& a=snapshot.anchor;
    frame.anchor={a.lat_deg,a.lon_deg,a.alt_m,a.heading_deg};
    frame.timeSeconds=t;
    frame.weather=nativeSceneWeather(snapshot,t);
    auto input=render::nativeEnvironmentInput(frame);
    input.windTravelEastNorthM=snapshot.weather.windTravel(t);
    const auto lighting=render::evaluateNativeEnvironment(input);
    const auto& sun=lighting.sunDirection;
    env.sun_az_deg=std::atan2(sun[0],-sun[2])*180./3.141592653589793;
    env.sun_el_deg=lighting.sunElevationDegrees;
    auto& m=env.medium;
    if(const auto& field=lighting.clouds){
        const std::array axes{field->east,field->up,field->north};
        for(int r=0;r<3;++r)for(int c=0;c<3;++c){
            m.sceneToCloud[4*c+r]=axes[r][c];
            m.sceneToCloud[12+r]-=axes[r][c]*field->origin[c];
        }
        m.sceneToCloud[15]=1;
        m.clouds.reserve(64);
        for(const auto* object:sensorClouds(*field,eye)){
            const auto& o=*object;
            auto& dest=m.clouds.emplace_back();
            std::copy_n(o.centerAndDensity.begin(),4,dest.begin());
            std::copy_n(o.radiiAndReach.begin(),4,dest.begin()+4);
            dest[8]=field->wind[0];dest[9]=o.stratiform;dest[10]=field->wind[2];dest[11]=o.ageSeconds;
            std::copy_n(o.shape.begin(),4,dest.begin()+12);
        }
    }
}
}
struct VoxelSensorSession::Impl {
    VoxelSceneReader scene;std::string key;GpuSensorRuntime gpu;
    const bool incremental=std::getenv("VSGRAYSIM_REFERENCE_SENSOR_ACCELERATION")==nullptr;
    VoxelSensorSession::TopologyBuild latestBuild;
    std::function<bool(uint32_t)> topologyDemand;
    VoxelSceneSensorData active;double activeFrom=0,advancedThrough=0;
    struct Prepared {VoxelSceneSensorData data;std::unique_ptr<GpuSensorRuntime> gpu;};
    std::map<uint64_t,Prepared> pending;
    std::map<uint32_t,GpuSensorSpec> specifications;
    Impl(VoxelSceneReader owner,std::string participant):scene(std::move(owner)),key(std::move(participant)){}
    void prepare(VoxelSceneSnapshotPtr candidate) {
        if(candidate->ocean&&std::any_of(specifications.begin(),specifications.end(),
            [](const auto& spec){return bool(spec.second.radar);}))
            throw std::invalid_argument("ocean radar requires the coastal backend");
        if(candidate->contentRevision==active.snapshot->contentRevision)return;
        auto previous=pending.find(candidate->contentRevision);
        const auto history=scene.history();
        if(previous!=pending.end()&&std::find(history.begin(),history.end(),previous->second.data.snapshot)!=history.end())return;
        if(previous==pending.end()&&pending.size()>=8)throw std::runtime_error("drain voxel measurements before publishing more than eight topology versions");
        const GpuSensorRuntime* base=&gpu;
        for(const auto& [revision,entry]:pending)if(revision<candidate->contentRevision&&
            std::find(history.begin(),history.end(),entry.data.snapshot)!=history.end())base=entry.gpu.get();
        const auto begin=std::chrono::steady_clock::now();
        const auto elapsed=[&]{return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();};
        Prepared staged;staged.data=apertureGeometry(candidate,incremental);staged.gpu=std::make_unique<GpuSensorRuntime>();
        const double dataMs=elapsed();
        auto build=base->captureTexturedSceneBuilder(incremental,topologyDemand);
        build(*staged.gpu,staged.data.instances,staged.data.materials,&staged.data.textures);
        const auto built=staged.gpu->sceneBuildStatistics();
        pending[candidate->contentRevision]=std::move(staged);
        latestBuild={candidate->contentRevision,dataMs,elapsed(),built};
    }
    void measure(double time,double end,const VoxelSensorSession::Aperture& aperture,
                 const GpuSensorRuntime::Environment& environment,const GpuSensorRuntime::Sink& sink,const std::function<bool(uint32_t)>& enabled) {
        auto truth=[&](uint32_t id,double t,GpuAperture& output,std::vector<glm::dmat4>& transforms,std::vector<bool>& masks){
            output=aperture(id,t);
            // At a topology cut the old segment is left-closed at acquisition
            // end. No geometry born at the cut may leak into an earlier exposure.
            const double sample=std::isfinite(end)&&t>=end-1e-10?std::max(activeFrom,end-std::max(1e-8,std::abs(end)*std::numeric_limits<double>::epsilon()*8)):t;
            const auto state=scene.sample(sample);
            if(state->contentRevision!=active.snapshot->contentRevision)throw std::runtime_error("voxel measurement geometry is outside its validity interval");
            const auto& spec=specifications.at(id);
            if(const auto& sea=state->ocean;sea&&sea->contains(output.position.x,output.position.z)&&
               output.position.y<sea->surface(output.position.x,output.position.z,t).height)
                throw std::invalid_argument("submerged camera requires underwater spectral transport");
            validateVoxelEarthView(*state,(output.position),(output.forward),(output.up),spec.profile.fov_deg,
                double(spec.profile.width)/spec.profile.height,spec.radar?spec.radar->range_max_m:1e5);
            transforms.reserve(active.instances.size());masks.reserve(active.instances.size());
            const std::string* owner=nullptr;glm::dmat4 pose;
            for(const auto& instance:active.instances) {
                if(state->ocean&&instance.id==waterId) {
                    transforms.emplace_back(1.);masks.push_back(true);continue;
                }
                if(!owner||*owner!=instance.id) {
                    owner=&instance.id;
                    pose=(state->objects.at(instance.id).pose(state->tick,state->fixedStep));
                }
                transforms.push_back(pose);masks.push_back(instance.visible);
            }
        };
        auto thermalEnvironment = [&](uint32_t id, double t, const BandSpec& band) {
            const auto state = scene.sample(t);
            auto result = environment ? environment(id,t,band) :
                state->weather.enabled && band.type!=BandType::TV ?
                    sampleEquipmentAtmosphere(*state,aperture(id,t).position,t,40000,band) : clearSkyEnv(band,false);
            const auto utc=sceneUtc(state->utcOrigin,t);
            result.thermal_local_hour=std::fmod(utc.hours+state->anchor.lon_deg/15.+24.,24.);
            auto& m=result.medium;
            const auto& profile=specifications.at(id).profile;
            m.enabled=band.type!=BandType::TV&&(state->weather.enabled||bool(state->ocean));
            if(m.enabled)publishCloudMedium(*state,t,aperture(id,t).position,result);
            if(m.enabled)m.pixelAngle=float(profile.fov_deg*.0174532925199433/std::max(1u,unsigned(profile.width)));
            if(const auto& sea=state->ocean;sea&&m.enabled){
                m.ocean=true;m.seaWind=sea->windSpeed;
                for(const auto& h:sea->harmonics){
                    if(m.waves>=m.harmonics.size())break;
                    m.harmonics[m.waves++]={float(h.amplitude),float(h.k),float(h.dx),float(h.dz),float(h.omega),float(h.phase)};
                }
                for(const auto& w:sea->wakes){
                    if(m.wakes>=m.wakePackets.size())break;
                    m.wakePackets[m.wakes++]={float(w.x),float(w.z),float(w.birth),float(w.amplitude),
                        float(w.width),float(w.speed),float(w.lifetime),float(w.k)};
                }
            }
            result.thermal_scene_seconds = t;
            if (state->weather.enabled) {
                const auto weather = state->weather.sample(t);
                m.airK=weather.temperature;
                m.base=std::max(1.,weather.cloudBase);m.top=weather.cloudTop;
                m.density=weather.opticalDepth*125./std::max(1.,weather.cloudTop-weather.cloudBase);
                const auto wind=state->weather.windTravel(t);
                const double travel=std::hypot(wind[0],wind[1]);
                if(travel>0&&t>0){m.windX=wind[0]/travel;m.windZ=-wind[1]/travel;m.speed=travel/t;}
                result.cloud_coverage=weather.cover;
                result.thermal_air_delta_k=surfaceAir(state->weather,t,900.)-293.15;
                result.thermal_wetness=state->weather.surface(t).wetness;
            }
            return result;
        };
        gpu.advanceTo(time,truth,thermalEnvironment,sink,enabled,activeFrom);
    }
};
VoxelSensorSession::VoxelSensorSession(VoxelScene& scene,const std::vector<GpuSensorSpec>& sensors,rockyenv::sensor::SensorDevicePtr device,
                                       const std::string& participant,std::shared_ptr<rockyenv::sensor::SensorCloudSource> cloud)
    :VoxelSensorSession(readVoxelScene(scene),sensors,device,participant,std::move(cloud)) {}
VoxelSensorSession::VoxelSensorSession(VoxelSceneReader scene,const std::vector<GpuSensorSpec>& sensors,rockyenv::sensor::SensorDevicePtr device,
                                       const std::string& participant,std::shared_ptr<rockyenv::sensor::SensorCloudSource> cloud)
    :impl_(std::make_unique<Impl>(scene,participant)) {
    if(scene.snapshot()->ocean&&std::any_of(sensors.begin(),sensors.end(),[](const auto& s){return bool(s.radar);}))
        throw std::invalid_argument("ocean radar requires the coastal backend");
    auto& state=*impl_;state.active=apertureGeometry(scene.snapshot(),state.incremental);state.activeFrom=state.advancedThrough=scene.snapshot()->timeSeconds();
    for(const auto& sensor:sensors)state.specifications.emplace(sensor.id,sensor);
    if(cloud)state.gpu.setVoxelCloud(std::move(cloud));
    state.gpu.initialize(state.active.instances,state.active.materials,sensors,false,device,&state.active.textures);
    scene.addParticipant(participant,[this](auto candidate){impl_->prepare(std::move(candidate));});
}
VoxelSensorSession::~VoxelSensorSession(){if(impl_)impl_->scene.removeParticipant(impl_->key);}
uint64_t VoxelSensorSession::rejectedSceneWindows()const{return impl_->gpu.rejectedSceneWindows();}
uint64_t VoxelSensorSession::contentRevision()const{return impl_->active.snapshot->contentRevision;}
GpuSensorRuntime::Statistics VoxelSensorSession::statistics()const{return impl_->gpu.statistics();}
VoxelSensorSession::TopologyBuild VoxelSensorSession::latestTopologyBuild()const{return impl_->latestBuild;}
void VoxelSensorSession::retune(const GpuSensorSpec& spec) {
    impl_->gpu.retune(spec);
    for(auto& [_,prepared]:impl_->pending)prepared.gpu->retune(spec);
    impl_->specifications.at(spec.id)=spec;
}
void VoxelSensorSession::setTopologyBuildDemand(std::function<bool(uint32_t)> demand){impl_->topologyDemand=std::move(demand);}
void VoxelSensorSession::advanceTo(double time,const Aperture& aperture,const GpuSensorRuntime::Environment& environment,const GpuSensorRuntime::Sink& sink,const std::function<bool(uint32_t)>& enabled) {
    auto& state=*impl_;
    if(!aperture||!sink||!std::isfinite(time)||time<state.advancedThrough||time>state.scene.snapshot()->timeSeconds()+1e-10)throw std::invalid_argument("invalid voxel measurement target/providers");
    const auto history=state.scene.history();
    if(state.advancedThrough<history.front()->timeSeconds()-1e-10)throw std::out_of_range("voxel measurement backlog exceeds retained truth history");
    for(const auto& snapshot:history) {
        const double boundary=snapshot->timeSeconds();
        if(boundary<state.advancedThrough-1e-10||boundary>time+1e-10||snapshot->contentRevision==state.active.snapshot->contentRevision)continue;
        auto prepared=state.pending.find(snapshot->contentRevision);
        if(prepared==state.pending.end())throw std::logic_error("voxel sensor resources were not prepared before publication");
        state.measure(boundary,boundary,aperture,environment,sink,enabled);
        state.gpu.swap(*prepared->second.gpu);state.active=std::move(prepared->second.data);state.activeFrom=boundary;
        state.pending.erase(prepared);state.advancedThrough=boundary;
    }
    state.measure(time,std::numeric_limits<double>::infinity(),aperture,environment,sink,enabled);state.advancedThrough=time;
}
}
