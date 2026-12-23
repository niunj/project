#include "SensorTaskTimer.h"
#include "NativeReceiver.h"
#include <simcore/NativeSensorCamera.h>
#include <simcore/PhysicsState.h>
#include <stdexcept>
#include <map>
#include <cstdlib>
#include <algorithm>
#include <chrono>

namespace rockyenv::sensor {
namespace {
void require(bool ok,const std::string& error) { if(!ok) throw std::runtime_error(error); }
uint32_t receiverSeed(uint32_t id,uint64_t frame) {
    const uint64_t seed=(frame+1)*0x9e3779b97f4a7c15ull ^ (uint64_t(id)*0xbf58476d1ce4e5b9ull);
    return uint32_t(seed >> 24);
}
void radarReadback(native::Context& context,native::Radar& radar,GpuMeasurementProduct& product){
    std::vector<native::Readback> reads;
    radar.queue(product,reads);
    context.readbackBatch(reads);
}
void queueCameraReadback(native::Camera& pipeline, const GpuSensorSpec& spec,
                         GpuMeasurementProduct& product, std::vector<native::Readback>& reads) {
    auto add = [&](ProductStage stage, std::vector<float>& output) {
        auto source=pipeline.stage(stage).read(nullptr,size_t(product.width)*product.height*4*sizeof(float));
        source.rgba=&output;
        reads.push_back(source);
    };
    add(spec.output, product.rgba);
    if (const auto& camera = spec.profile.visibleCamera) {
        if (camera->recordRaw && spec.output == ProductStage::Image)
            add(ProductStage::Raw, product.cameraRaw);
        if (camera->recordAperture && spec.output != ProductStage::Scene)
            add(ProductStage::Scene, product.cameraAperture);
    }
}

void setImageSeed(native::Camera& image, uint32_t id, uint64_t frame) {
    uint64_t seed = frame + 0x9e3779b97f4a7c15ull*(uint64_t(id)+1);
    seed = (seed^(seed>>30))*0xbf58476d1ce4e5b9ull;
    seed = (seed^(seed>>27))*0x94d049bb133111ebull;
    image.setFrameSeed(float((seed^(seed>>31))&0xffffffu));
}
void validateAperture(const GpuAperture& aperture){
    if(!simcore::finiteBodyVector(aperture.position) || !simcore::finiteBodyVector(aperture.forward) || !simcore::finiteBodyVector(aperture.up) ||
       glm::length(aperture.forward)<1e-12 || glm::length(glm::cross(aperture.forward,aperture.up))<1e-12)
        throw std::invalid_argument("invalid GPU aperture truth");
}
void view(native::Trace& gbuffer,native::Camera* pipeline,const GpuSensorSpec& spec,const GpuAperture& aperture) {
    validateAperture(aperture);
    const double aspect=double(spec.profile.width)/spec.profile.height;
    const double vertical=2*std::atan(std::tan(glm::radians(double(spec.profile.fov_deg))*.5)/aspect)*180/3.14159265358979323846;
    const double far=spec.radar ? spec.radar->range_max_m : 1e5;
    const auto camera=simcore::sensorCamera(aperture.position,aperture.forward,
        aperture.up,glm::radians(vertical),aspect,.001,far);
    const auto projection=camera.projection,matrix=camera.view;
    gbuffer.setSensorView(projection,matrix);
    if(pipeline) pipeline->setSensorView(projection,matrix,aperture.position,.001,far,vertical,aspect);
}
}
struct GpuSensorRuntime::Impl {
    native::Context context;
    TaskPolicy policy{};
    // One bounded host slot. A sink that moves its result keeps sole ownership.
    std::vector<float> returnedRgba;
    std::optional<TaskSample> lastTask;
    std::unique_ptr<native::SensorTaskTimer> timer;
    std::shared_ptr<native::Scene> scene;
    std::shared_ptr<SensorCloudSource> cloud;
    std::vector<RadarMaterial> materials;
    std::optional<SensorTextures> textures;
    std::vector<GpuSensorSpec> specifications;
    struct Instance {
        GpuSensorSpec spec;
        std::unique_ptr<native::Trace> gbuffer;
        std::unique_ptr<native::Camera> image;
        std::unique_ptr<native::Radar> radar;
        native::Commands clear,pulse,process,imageCommands;
        native::Commands exposureFirst, exposureNext, exposureReadout;
    };
    std::map<uint32_t,std::unique_ptr<Instance>> instances;
    bool initialized=false,faulted=false;
    GpuSensorRuntime::SceneBuildStatistics sceneBuild;
    bool batching=!(std::getenv("VSGRAYSIM_GPU_SERIAL_REFERENCE")&&std::string(std::getenv("VSGRAYSIM_GPU_SERIAL_REFERENCE"))=="1");

    Instance& instance(uint32_t id) {
        if(const auto existing=instances.find(id);existing!=instances.end())return *existing->second;
        const auto spec=std::find_if(specifications.begin(),specifications.end(),[&](const auto& value){return value.id==id;});
        if(spec==specifications.end())throw std::logic_error("unknown GPU equipment instance");
        return buildInstance(*spec);
    }
    Instance& buildInstance(const GpuSensorSpec& spec) {
        auto instance=std::make_unique<Instance>(); instance->spec=spec;
        instance->gbuffer=std::make_unique<native::Trace>(*scene,VkExtent2D{spec.profile.width,spec.profile.height});
        if(spec.radar) {
            require(context.radarSupported(),"radar shader requires shared float atomics");
            instance->radar=std::make_unique<native::Radar>(*instance->gbuffer,*spec.radar);
            instance->clear=instance->radar->clear;
            instance->pulse=instance->radar->pulse;
            instance->process=instance->radar->process;
        } else {
            instance->image=std::make_unique<native::Camera>(*instance->gbuffer,spec);
            auto camera=instance->image.get();
            instance->imageCommands=[camera,stage=spec.output](auto cb){camera->record(cb,stage);};
            if(spec.profile.visibleCamera&&spec.profile.visibleCamera->exposureSamples>1) {
                instance->exposureFirst=[camera](auto cb){camera->record(cb,ProductStage::Focal);};
                instance->exposureNext=[camera](auto cb){camera->record(cb,ProductStage::Focal,true);};
                if(spec.output==ProductStage::Raw||spec.output==ProductStage::Image)
                    instance->exposureReadout=[camera,stage=spec.output](auto cb){camera->record(cb,stage,false,true);};
            }
        }
        return *instances.emplace(spec.id,std::move(instance)).first->second;
    }
    template<class ApplyTruth>
    void captureExposure(Instance& instance, GpuMeasurementProduct& product,
                         const Environment& environment, ApplyTruth applyTruth) {
        const auto& spec = instance.spec;
        const auto& band = spec.profile.band;
        const auto count = spec.profile.visibleCamera->exposureSamples;
        setImageSeed(*instance.image, spec.id, product.frame_id);
        for (uint32_t i = 0; i < count; ++i) {
            const double t = product.start_time+(product.end_time-product.start_time)*(i+.5)/count;
            applyTruth(t);
            instance.image->setEnv(environment ? environment(spec.id,t,band) : clearSkyEnv(band,false));
            context.execute(i == 0 ? instance.exposureFirst : instance.exposureNext);
        }
        if (instance.exposureReadout) context.execute(instance.exposureReadout);
    }
    void build(const std::vector<SceneInstance>& geometry,const std::vector<RadarMaterial>& material,
               const SensorTextures* textureSpec=nullptr,const native::Scene* previous=nullptr,
               const std::function<bool(uint32_t)>& demand={}) {
        const auto begin=std::chrono::steady_clock::now();
        const auto elapsed=[](const auto at){return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-at).count();};
        sceneBuild={};sceneBuild.hardware=context.rayTracing();
        instances.clear(); scene.reset(); materials=material;
        textures=textureSpec?std::make_optional(*textureSpec):std::nullopt;
        scene=std::make_shared<native::Scene>(context,geometry,materials,textureSpec,previous);
        scene->cloud=cloud;
        sceneBuild.resources=scene->stats;
        sceneBuild.accelerationSubmitMs=sceneBuild.resources.accelerationSubmitMs;
        sceneBuild.resourcesMs=elapsed(begin)-sceneBuild.accelerationSubmitMs;
        const auto graphBegin=std::chrono::steady_clock::now();
        for(const auto& spec:specifications)
            if(!demand||demand(spec.id))buildInstance(spec);
        sceneBuild.graphsMs=elapsed(graphBegin);
    }
};
GpuSensorRuntime::GpuSensorRuntime():impl_(std::make_unique<Impl>()) {}
GpuSensorRuntime::~GpuSensorRuntime()=default;
void GpuSensorRuntime::swap(GpuSensorRuntime& other) noexcept {
    // A staged terrain replacement should not change owner-side scheduling.
    impl_.swap(other.impl_);
    std::swap(impl_->policy,other.impl_->policy);
    impl_->lastTask.reset();
    other.impl_->lastTask.reset();
}
// Between completed batches only. Keep the scene, acceleration structures,
// per-stream time and frame sequence. Rebuild only the edited receiver.
void GpuSensorRuntime::retune(const GpuSensorSpec& spec) {
    auto it=std::find_if(impl_->specifications.begin(),impl_->specifications.end(),
        [&](const auto& entry){return entry.id==spec.id;});
    if(it==impl_->specifications.end() || it->period_seconds!=spec.period_seconds ||
       it->profile.width!=spec.profile.width || it->profile.height!=spec.profile.height ||
       bool(it->radar)!=bool(spec.radar) || it->output!=spec.output ||
       (spec.radar && (spec.radar->prf!=it->radar->prf || spec.radar->cpi_pulses!=it->radar->cpi_pulses)))
        throw std::invalid_argument("receiver retune cannot change stream cadence or dimensions");
    if(!spec.radar && clock_.nextDeadline())
        clock_.setExposure(spec.id,simcore::fromSeconds(spec.profile.detector.integration_ms*.001));
    *it=spec;
    impl_->instances.erase(spec.id);
}
void GpuSensorRuntime::setVoxelCloud(std::shared_ptr<SensorCloudSource> cloud) {
    if(impl_->initialized)throw std::logic_error("bind cloud before initializing sensors");
    impl_->cloud=std::move(cloud);
}
void GpuSensorRuntime::initialize(const std::vector<SceneInstance>& scene,const std::vector<RadarMaterial>& materials,
        const std::vector<GpuSensorSpec>& sensors,bool validation,rockyenv::sensor::SensorDevicePtr shared,const SensorTextures* textures) try {
    if(impl_->initialized) throw std::logic_error("GPU sensor runtime already initialized");
    if(sensors.empty()) throw std::invalid_argument("GPU sensor runtime requires sensors");
    impl_->context.initialize(validation,shared); impl_->specifications=sensors;
    for(const auto& sensor:sensors) {
        if(!sensor.profile.width || !sensor.profile.height || uint64_t(sensor.profile.width)*sensor.profile.height>(1u<<24) ||
           !std::isfinite(sensor.profile.fov_deg) || sensor.profile.fov_deg<=0 || sensor.profile.fov_deg>=179)
            throw std::invalid_argument("invalid GPU sensor dimensions/FOV");
        if (const auto& camera = sensor.profile.visibleCamera) {
            if (sensor.radar || (sensor.profile.band.type != BandType::TV &&
                (!camera->monochrome || camera->recordRaw || camera->recordAperture)) || camera->exposureSamples < 1 ||
                camera->exposureSamples > 8 || sensor.profile.detector.bits < 4 || sensor.profile.detector.bits > 16 ||
                (camera->exposureSamples > 1 && (sensor.output == ProductStage::Scene || camera->recordAperture)))
                throw std::invalid_argument("invalid visible camera acquisition configuration");
        }
        simcore::SensorRuntime::Cadence cadence; cadence.sensor_id=sensor.id;
        if(sensor.radar) {
            cadence.timeline=simcore::PeriodicTimeline::fromHz(sensor.radar->prf).dividedBy(sensor.radar->cpi_pulses);
            cadence.samples=sensor.radar->cpi_pulses; cadence.contiguous_windows=true;
        } else {
            cadence.timeline=simcore::PeriodicTimeline::fromHz(1/sensor.period_seconds);
            cadence.exposure=simcore::fromSeconds(sensor.profile.detector.integration_ms*.001);
            cadence.first_index=std::max<uint64_t>(1,uint64_t(std::ceil(simcore::toSeconds(cadence.exposure)/cadence.timeline.periodSeconds())));
            while(cadence.timeline.at(cadence.first_index)<cadence.exposure) ++cadence.first_index;
        }
        clock_.add(cadence);
    }
    impl_->build(scene,materials,textures); impl_->initialized=true;
} catch(...) { impl_->faulted=true; throw; }
GpuSensorRuntime::SceneBuilder GpuSensorRuntime::captureSceneBuilder() const {
    if(!impl_->initialized || impl_->faulted) throw std::logic_error("invalid GPU terrain staging state");
    return [device=impl_->context.session(), specs=impl_->specifications,cloud=impl_->cloud,textures=impl_->textures]
           (GpuSensorRuntime& target,const auto& scene,const auto& materials) {
        {
            auto& staged=*target.impl_;
            staged.context.initialize(false,device);
            staged.specifications=specs;
            staged.cloud=cloud;
            staged.build(scene,materials,textures?&*textures:nullptr);
            staged.initialized=true;
        }
    };
}
GpuSensorRuntime::TexturedSceneBuilder GpuSensorRuntime::captureTexturedSceneBuilder(bool reuse,std::function<bool(uint32_t)> demand)const {
    if(!impl_->initialized||impl_->faulted)throw std::logic_error("invalid GPU voxel staging state");
    return [device=impl_->context.session(),specs=impl_->specifications,cloud=impl_->cloud,
            previous=reuse?std::shared_ptr<const native::Scene>(impl_->scene):nullptr,demand=std::move(demand)]
        (GpuSensorRuntime& target,const auto& scene,const auto& materials,const SensorTextures* textures){
            {auto& staged=*target.impl_;staged.context.initialize(false,device);staged.specifications=specs;staged.cloud=cloud;
                staged.build(scene,materials,textures,previous.get(),demand);staged.initialized=true;
            }
        };
}
void GpuSensorRuntime::replaceScene(const std::vector<SceneInstance>& scene,const std::vector<RadarMaterial>& materials,const SensorTextures* textures) {
    if(!impl_->initialized || impl_->faulted) throw std::logic_error("GPU runtime cannot rebuild in its current state");
    const auto previous=impl_->scene;
    try { impl_->build(scene,materials,textures,previous.get()); }

    catch(...) { impl_->faulted=true; throw; }
}
void GpuSensorRuntime::setTaskPolicy(TaskPolicy policy){
    if(policy.strips>64||policy.maxQueues>8)throw std::invalid_argument("invalid sensor task policy");
    impl_->policy=policy;
}
std::optional<GpuSensorRuntime::TaskSample> GpuSensorRuntime::lastTaskSample()const{return impl_->lastTask;}

void GpuSensorRuntime::advanceTo(double time,const Truth& truth,const Environment& environment,const Sink& sink,
        const std::function<bool(uint32_t)>& enabled,double sceneValidFrom) {
    if(!impl_->initialized || impl_->faulted || !truth || !sink) throw std::logic_error("GPU runtime is uninitialized/faulted or lacks truth/product sink");
    try {
        impl_->lastTask.reset();
        statistics_.lastProducts=0;statistics_.batching=impl_->batching;
        if(impl_->batching){
            struct Sample {GpuAperture aperture;std::vector<glm::dmat4> transforms;std::vector<bool> visible;};
            auto sample=[&](uint32_t id,double t){Sample s;truth(id,t,s.aperture,s.transforms,s.visible);validateAperture(s.aperture);return s;};
            auto sameScene=[](const Sample& a,const Sample& b){return a.transforms==b.transforms&&a.visible==b.visible;};
            auto sameView=[](const Sample& a,const Sample& b){return a.aperture.position==b.aperture.position&&a.aperture.forward==b.aperture.forward&&a.aperture.up==b.aperture.up;};
            auto apply=[&](Impl::Instance& instance,const Sample& s){impl_->scene->setTransforms(s.transforms,s.visible);view(*instance.gbuffer,instance.image.get(),instance.spec,s.aperture);};
            struct Pending {Impl::Instance* instance;GpuMeasurementProduct product;native::Commands graph;};
            std::vector<Pending> batch;batch.reserve(16);Sample batchTruth;
            auto flush=[&]{
                if(batch.empty())return;
                auto& context=impl_->context;
                if(batch.size()>1)++statistics_.multiEquipmentBatches;
                statistics_.maxBatchSize=std::max(statistics_.maxBatchSize,uint32_t(batch.size()));
                std::vector<native::Readback> reads;
                for(auto& job:batch){auto& p=job.product;auto& instance=*job.instance;
                    if(instance.image){
                        if(batch.size()==1)p.rgba.swap(impl_->returnedRgba);
                        queueCameraReadback(*instance.image,instance.spec,p,reads);
                    }
                    else instance.radar->queue(p,reads);
                }
                if(context.tasks&&!impl_->cloud){
                    namespace gpu=vsgraysim::gpu_tasks;
                    // Geometry is immutable across this batch. Refit once, then
                    // write disjoint pixel ranges and join before full-frame
                    // optics, histogram, radar reduction and one ordered copy.
                    const auto policy=batch.size()==1?impl_->policy:TaskPolicy{};
                    if(policy.profile&&!impl_->timer)
                        impl_->timer=std::make_unique<native::SensorTaskTimer>(*context.host);
                    auto timer=policy.profile?impl_->timer.get():nullptr;
                    TaskSample timing{};
                    auto rt=impl_->scene->acceleration->rayScene();
                    std::vector<gpu::Task> tasks;
                    tasks.push_back({{{1,true}},[rt,timer](auto cb){
                        if(timer)timer->mark(cb,0);
                        native::synchronize(cb);
                        if(rt)rt->recordRefit(cb);
                        if(timer)timer->mark(cb,1);
                    },{},1,1,0});
                    const auto lanes=policy.maxQueues?std::min(policy.maxQueues,context.tasks->lanes()):context.tasks->lanes();
                    uint64_t resource=1;
                    for(auto& job:batch){
                        auto instance=job.instance;
                        auto trace=instance->gbuffer.get();
                        const auto [w,h]=trace->size;
                        const uint64_t pixels=uint64_t(w)*h;
                        // Prefer the fused path for one hardware RT receiver.
                        // Splitting primary rays adds a join before serial optics.
                        const bool wholeImage=batch.size()==1&&instance->image&&rt;
                        const uint32_t automatic=wholeImage?1:std::min<uint64_t>((pixels+262143)/262144,
                            std::max<size_t>(1,lanes/batch.size()));
                        const uint32_t parts=policy.strips?policy.strips:automatic;
                        ++resource;
                        auto resolve=[instance,timer](VkCommandBuffer cb){
                            if(timer)timer->mark(cb,2);
                            if(instance->image)
                                instance->image->record(cb,instance->spec.output,false,false,{},true);
                            else {
                                auto& radar=*instance->radar;
                                radar.clear(cb);
                                radar.acquireOnly(cb);
                                if(!instance->spec.echo_only)radar.process(cb);
                            }
                            if(timer)timer->mark(cb,3);
                        };
                        auto strips=gpu::splitRows(h,parts);
                        statistics_.traceStrips+=strips.size();
                        timing.strips=strips.size();
                        if(strips.size()==1||lanes==1){
                            // The per-detector stages are a chain. Keep them
                            // in one command buffer unless a strip join is needed.
                            tasks.push_back({{{1,false},{resource,true}},[trace,resolve,strips](auto cb){
                                for(auto strip:strips)trace->rows(cb,strip);
                                native::synchronize(cb);
                                resolve(cb);
                            },{},pixels});
                        }else{
                            unsigned nextLane=0;
                            for(auto strip:strips){
                                tasks.push_back({{{1,false},{resource,true,strip.first,strip.first+strip.count}},
                                    [trace,strip](auto cb){trace->rows(cb,strip);},{},uint64_t(w)*strip.count,0,
                                    policy.maxQueues?int(nextLane++%lanes):-1});
                            }
                            tasks.push_back({{{resource,false}},resolve,{},pixels,0,batch.size()==1?0:-1});
                        }
                    }
                    using Clock=std::chrono::steady_clock;
                    auto copyStart=Clock::time_point{};
                    context.staging.copy(*context.host,*context.submit,reads,60000000000ull,[&](auto copy){
                        const auto begin=timer?Clock::now():Clock::time_point{};
                        auto result=context.tasks->enqueue(tasks,copy);
                        if(timer)timing.submitMs=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
                        if(!context.tasks->wait(60000000000ull)){
                            context.tasks->wait();
                            throw std::runtime_error("sensor task graph timed out");
                        }
                        statistics_.graphTasks+=result.tasks;
                        statistics_.queueSubmissions+=result.submissions;
                        statistics_.peakQueues=std::max(statistics_.peakQueues,result.activeQueues);
                        statistics_.sharedRefits+=rt!=nullptr;
                        ++statistics_.graphSubmissions;
                        if(timer){
                            timing.queues=result.activeQueues;
                            timing.submissions=result.submissions;
                            copyStart=Clock::now();
                        }
                    },timer);
                    if(timer){
                        timing.hostCopyMs=std::chrono::duration<double,std::milli>(Clock::now()-copyStart).count();
                        auto [refit,trace,resolve,transfer]=timer->read();
                        timing.refitMs=refit;
                        timing.traceJoinMs=trace;
                        timing.resolveMs=resolve;
                        timing.transferMs=transfer;
                        impl_->lastTask=timing;
                    }
                }else{
                    std::vector<native::Commands> graphs;
                    for(const auto& job:batch)graphs.push_back(job.graph);
                    context.executeBatch(graphs);
                    ++statistics_.graphSubmissions;
                    context.readbackBatch(reads);
                }
                ++statistics_.readbackBatches;
                for(auto& job:batch){
                    sink(std::move(job.product));
                    auto& rgba=job.product.rgba;
                    if(batch.size()==1&&job.instance->image&&rgba.capacity()<=32u*1024*1024)
                        impl_->returnedRgba.swap(rgba);
                    ++statistics_.measurements;
                    ++statistics_.lastProducts;
                }
                batch.clear();
            };
            auto enqueue=[&](Impl::Instance& instance,GpuMeasurementProduct product,const Sample& s,native::Commands graph){
                // No tolerance, time quantization or pose approximation. Reuse
                // only identical committed geometry; never overwrite an in-flight
                // sensor's UBO/seed/output with another exposure of that sensor.
                const bool duplicate=std::any_of(batch.begin(),batch.end(),[&](const auto& job){return job.instance==&instance;});
                if(!batch.empty()&&(impl_->cloud||!sameScene(batchTruth,s)||duplicate||batch.size()>=16))flush();
                if(batch.empty()){batchTruth=s;impl_->scene->setTransforms(s.transforms,s.visible);}
                view(*instance.gbuffer,instance.image.get(),instance.spec,s.aperture);
                batch.push_back({&instance,std::move(product),graph});
            };
            do {
                for(const auto& measurement:clock_.advanceTo(simcore::fromSeconds(time))){
                    if(measurement.start<simcore::fromSeconds(sceneValidFrom)){++rejected_scene_windows_;continue;}
                    if(enabled&&!enabled(measurement.sensor_id))continue;
                    auto& instance=impl_->instance(measurement.sensor_id);const auto& spec=instance.spec;
                    GpuMeasurementProduct product;product.sensor_id=spec.id;product.frame_id=measurement.frame_id;product.start_time=simcore::toSeconds(measurement.start);product.end_time=simcore::toSeconds(measurement.end);product.stage=spec.output;
                    const auto start=sample(spec.id,product.start_time),end=sample(spec.id,product.end_time);
                    if(instance.image){
                        product.width=spec.profile.width;product.height=spec.profile.height;
                        if (instance.exposureFirst) {
                            flush();
                            const auto before = impl_->context.executionSubmissions();
                            impl_->captureExposure(instance, product, environment,
                                [&](double t){apply(instance,sample(spec.id,t));});
                            statistics_.graphSubmissions += impl_->context.executionSubmissions()-before;
                            std::vector<native::Readback> reads;
                            queueCameraReadback(*instance.image,spec,product,reads);
                            impl_->context.readbackBatch(reads);++statistics_.readbackBatches;
                            sink(std::move(product));++statistics_.measurements;++statistics_.lastProducts;
                            continue;
                        }
                        const double midpoint=.5*(product.start_time+product.end_time);const auto center=sample(spec.id,midpoint);
                        // Flush before touching this sensor's mutable parameters.
                        if(std::any_of(batch.begin(),batch.end(),[&](const auto& job){return job.instance==&instance;}))flush();
                        instance.image->setEnv(environment?environment(spec.id,midpoint,spec.profile.band):clearSkyEnv(spec.profile.band,false));
                        setImageSeed(*instance.image,spec.id,measurement.frame_id);
                        enqueue(instance,std::move(product),center,instance.imageCommands);
                    }else{
                        auto& radar=*instance.radar;const auto& parameters=radar.params();std::vector<Sample> pulses;std::vector<glm::dvec3> antennas,beams;
                        bool stationary=!impl_->cloud&&sameScene(start,end)&&sameView(start,end);
                        for(uint32_t pulse=0;pulse<parameters.cpi_pulses;++pulse){auto s=sample(spec.id,product.start_time+double(pulse)/parameters.prf);stationary=stationary&&sameScene(start,s)&&sameView(start,s);antennas.push_back(s.aperture.position);beams.push_back(s.aperture.forward);pulses.push_back(std::move(s));}
                        if(std::any_of(batch.begin(),batch.end(),[&](const auto& job){return job.instance==&instance;}))flush();
                        radar.setPulses(antennas,true,beams,float(parameters.beam_width_rad),receiverSeed(spec.id,product.frame_id));
                        for(uint32_t i=0;i<pulses.size();++i)
                            radar.setPulseWeather(i,pulses[i].aperture.precipitation);
                        product.coherent=true;product.echo_only=spec.echo_only;product.width=parameters.n_fast;product.height=parameters.cpi_pulses;product.sample_rate_hz=parameters.sample_rate_hz;product.prf=parameters.prf;product.carrier_hz=299792458./parameters.lambda;product.range_min_m=parameters.range_min_m;
                        if(stationary){
                            ++statistics_.stationaryCpis;
                            radar.selectPulse(-1);
                            enqueue(instance,std::move(product),start,[p=&instance](VkCommandBuffer cb){
                                p->clear(cb);p->pulse(cb);
                                if(!p->spec.echo_only)p->process(cb);
                            });
                        }
                        else{
                            flush();++statistics_.dynamicCpis;const auto before=impl_->context.executionSubmissions();impl_->context.execute(instance.clear);
                            for(uint32_t pulse=0;pulse<parameters.cpi_pulses;++pulse){apply(instance,pulses[pulse]);radar.selectPulse(int(pulse));impl_->context.execute(instance.pulse);}
                            radar.selectPulse(-1);
                            if(!spec.echo_only)impl_->context.execute(instance.process);
                            statistics_.graphSubmissions+=impl_->context.executionSubmissions()-before;
                            radarReadback(impl_->context,radar,product);
                            ++statistics_.readbackBatches;sink(std::move(product));++statistics_.measurements;++statistics_.lastProducts;
                        }
                    }
                    if(impl_->cloud)flush();
                }
                flush();
            }while(clock_.backlogged());
            return;
        }
        do {
            for(const auto& measurement:clock_.advanceTo(simcore::fromSeconds(time))) {
                if(measurement.start < simcore::fromSeconds(sceneValidFrom)){++rejected_scene_windows_;continue;}
                if(enabled && !enabled(measurement.sensor_id)) continue;
                auto& instance=impl_->instance(measurement.sensor_id); const auto& spec=instance.spec;
                const auto beforeSubmissions=impl_->context.executionSubmissions();
                GpuMeasurementProduct product; product.sensor_id=spec.id; product.frame_id=measurement.frame_id;
                product.start_time=simcore::toSeconds(measurement.start); product.end_time=simcore::toSeconds(measurement.end); product.stage=spec.output;
                auto setTruth=[&](double sampleTime) {
                    GpuAperture aperture; std::vector<glm::dmat4> transforms; std::vector<bool> visibility;
                    truth(spec.id,sampleTime,aperture,transforms,visibility);
                    impl_->scene->setTransforms(transforms,visibility); view(*instance.gbuffer,instance.image.get(),spec,aperture);
                    return aperture;
                };
                // Verify both ends; never replace missing exposure/CPI truth with latest state.
                setTruth(product.start_time); setTruth(product.end_time);
                if(instance.image) {
                    product.width=spec.profile.width; product.height=spec.profile.height;
                    if (instance.exposureFirst) {
                        impl_->captureExposure(instance,product,environment,setTruth);
                    } else {
                        const double sampleTime=.5*(product.start_time+product.end_time);
                        setTruth(sampleTime);
                        instance.image->setEnv(environment ? environment(spec.id,sampleTime,spec.profile.band) : clearSkyEnv(spec.profile.band,false));
                        setImageSeed(*instance.image,spec.id,measurement.frame_id);
                        impl_->context.execute(instance.imageCommands);
                    }
                    std::vector<native::Readback> reads;
                    queueCameraReadback(*instance.image,spec,product,reads);
                    impl_->context.readbackBatch(reads);
                } else {
                    auto& radar=*instance.radar; const auto& parameters=radar.params();
                    std::vector<glm::dvec3> antennas,beams;
                    std::vector<PulseWeather> weather;
                    for(uint32_t pulse=0;pulse<parameters.cpi_pulses;++pulse) {
                        const auto aperture=setTruth(product.start_time+double(pulse)/parameters.prf);
                        antennas.push_back(aperture.position); beams.push_back(aperture.forward);
                        weather.push_back(aperture.precipitation);
                    }
                    radar.setPulses(antennas,true,beams,float(parameters.beam_width_rad),receiverSeed(spec.id,product.frame_id));
                    for(uint32_t i=0;i<weather.size();++i)radar.setPulseWeather(i,weather[i]);
                    impl_->context.execute(instance.clear);
                    for(uint32_t pulse=0;pulse<parameters.cpi_pulses;++pulse) {
                        setTruth(product.start_time+double(pulse)/parameters.prf);
                        radar.selectPulse(int(pulse)); impl_->context.execute(instance.pulse);
                    }
                    radar.selectPulse(-1);
                    if(!spec.echo_only)impl_->context.execute(instance.process);
                    product.coherent=true; product.echo_only=spec.echo_only;
                    product.width=parameters.n_fast; product.height=parameters.cpi_pulses;
                    product.sample_rate_hz=parameters.sample_rate_hz; product.prf=parameters.prf;
                    product.carrier_hz=299792458./parameters.lambda; product.range_min_m=parameters.range_min_m;
                    radarReadback(impl_->context,radar,product);
                }
                sink(std::move(product));
                statistics_.graphSubmissions+=impl_->context.executionSubmissions()-beforeSubmissions;
                ++statistics_.measurements;++statistics_.lastProducts;++statistics_.readbackBatches;
                if(instance.radar)++statistics_.dynamicCpis;
            }
        } while(clock_.backlogged());
    }
    catch(...) { impl_->faulted=true; throw; }
}
const std::string& GpuSensorRuntime::deviceName() const { return impl_->context.deviceName(); }
bool GpuSensorRuntime::hardwareRayTracing() const { return impl_->context.rayTracing(); }
GpuSensorRuntime::SceneBuildStatistics GpuSensorRuntime::sceneBuildStatistics() const {return impl_->sceneBuild;}
}
