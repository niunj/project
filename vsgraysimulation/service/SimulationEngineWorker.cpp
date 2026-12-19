#include <vsgraysim/engine/Project.h>
#include "SimulationEngineWorker.h"
#include "LocalCloudField.h"
#include "BrowserEarthSurface.h"
#include <VoxelDeploymentAdapter.h>
#include "ServiceProducts.h"
#include <vsgraysim/earth/VoxelEquipmentRuntime.h>
#include <vsgraysim/broker/BrokerNet.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <vsgraysim/engine/Runtime.h>
#include <vsgraysim/world/WorldRuntime.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <thread>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <algorithm>
#include <cstdlib>
#include <limits>
#include <set>
#include <QCryptographicHash>

namespace vsgraysim::service {
namespace {
using json=nlohmann::json;
using Clock=std::chrono::steady_clock;
double millis(Clock::time_point a,Clock::time_point b=Clock::now()){return std::chrono::duration<double,std::milli>(b-a).count();}
void atomicJson(const std::filesystem::path& file,const json& value) {
    auto pending=file;pending+=".pending";
    std::ofstream out(pending);out<<value;out.close();
    if(!out)throw std::runtime_error("cannot write worker status");
    std::filesystem::rename(pending,file);
}
template<class T> std::string digest(const std::vector<T>& values){return QCryptographicHash::hash(QByteArray::fromRawData(reinterpret_cast<const char*>(values.data()),qsizetype(values.size()*sizeof(T))),QCryptographicHash::Sha256).toHex().toStdString();}
json products(){
    auto out=json::array();auto& broker=SimDataBroker::instance();
    for(const auto& e:EquipmentRegistry::instance().listOnline()){
        const auto id=e.equipment_id;const auto st=broker.channelStats(id);json p={{"id",id},{"received",st.published_frames},{"frame_id",st.last_frame_id}};
        VisFrame v;IrFrame i;RadarFrame r;SarFrame s;
        if(const auto f=broker.sonarSnapshot(id))p.update({{"sim_time",f->sim_time},{"tick",f->tick},
            {"surface_revision",f->surface_revision},{"bottom",uint8_t(f->bottom)},{"water_depth_m",f->water_depth_m},
            {"clearance_m",f->clearance_m},{"two_way_ms",f->two_way_ms},
            {"water_column_enabled",f->water_column_enabled},{"echo_range_m",f->echo_range_m}});
        else if(broker.latestVis(id,&v))p.update({{"payload_sha256",digest(v.intensity)},{"sim_time",v.sim_time},{"surface_revision",v.surface_revision}});
        else if(broker.latestIr(id,&i))p.update({{"payload_sha256",digest(i.radiance)},{"sim_time",i.sim_time},{"surface_revision",i.surface_revision}});
        else if(broker.latestRadar(id,&r)){
            p.update({{"payload_sha256",digest(r.rd_map)},{"sim_time",r.sim_time},{"surface_revision",r.surface_revision}});
            if(r.ground)p.update({{"ground_samples",r.ground->size()},{"ground_sha256",digest(*r.ground)}});
        }
        else if(broker.latestSar(id,&s))p.update({{"payload_sha256",digest(s.echo_data)},{"sim_time",s.sim_time},{"surface_revision",s.surface_revision}});
        out.push_back(p);
    }return out;
}
}
int runSimulationEngineWorker(int argc,char** argv) {
    // No widget, swapchain or shared GUI device exists in this process.
    if(argc<5)return 64;
    const std::filesystem::path directory=argv[3];const std::string generation=argv[4];
    if(!directory.is_absolute()||!std::filesystem::is_directory(directory))return 64;
    auto logger=spdlog::stderr_color_mt("engine-worker");spdlog::set_default_logger(logger);
    json status={{"generation",generation},{"pid",::getpid()},{"state","loading"},{"stage","project"},{"initialized",false},{"running",false},{"voxel_source",true},{"ack",0}};
    const bool managed=std::getenv("VSGRAYSIM_MANAGED_RUN")!=nullptr;
    const auto started=Clock::now();
    auto publish=[&]{status["uptime_ms"]=millis(started);atomicJson(directory/"status.json",status);};
    try {
        publish();auto project=engine::projects().open(argv[2]);
        const auto equipmentFile = directory/"deployment-equipment.json";
        if(argc>5){
            const std::filesystem::path old = argv[5];
            std::ifstream in(old);
            project.document["checkpoint"]=json::parse(in);
            std::ifstream saved(old.parent_path()/"deployment-equipment.json");
            if (saved) {
                project.equipmentDocument=json::parse(saved);
                project.document["equipment"]=project.equipmentDocument;
                atomicJson(equipmentFile,project.equipmentDocument);
            }
        }
        auto equipment=project.equipmentConfig();
        status["stage"]="terrain_geometry_and_sensor_gpu";publish();
        auto& net=BrokerNet::instance();net.startSimRole();
        net.setSimMeta(std::filesystem::path(project.path).filename().string(),0,0,false);
        const bool radioValidation=project.document.contains("radio_validation");
        const auto clouds=project.document.value("clouds",json::object());
        json engineOptions={{"archive_directory",(directory/"geometry").string()},
            {"measurement_worker",std::filesystem::canonical("/proc/self/exe").string()},
            {"measurement_queue_capacity",4},{"incremental_geometry_publication",managed}};
        json deployment;
        if(argc==5&&std::filesystem::is_regular_file(directory/"layout.json")){
            std::ifstream layout(directory/"layout.json");
            const auto draft = json::parse(layout);
            if (draft.contains("model_bindings")) {
                engineOptions["initial_positions"] = draft.at("positions");
                engineOptions["initial_model_bindings"] = draft.at("model_bindings");
                deployment = draft.value("deployment",json(nullptr));
            } else engineOptions["initial_positions"] = draft;
        }
        std::function<void(earth::VoxelScene&, VoxelSceneProject&)> prepare;
        if (deployment.is_object()) prepare = [&](earth::VoxelScene& scene, VoxelSceneProject& loaded) {
            earth::deployment::Adapter adapter(deployment.at("catalog").get<std::string>());
            adapter.applyInWorker(scene,loaded.document,deployment.at("plan"),loaded.path);
            loaded.equipmentDocument=loaded.document.at("equipment");
            equipment=loaded.equipmentConfig();
            atomicJson(equipmentFile,loaded.equipmentDocument);
        };
        auto source=engine::createRun(std::move(project),engineOptions,prepare);
        const auto initialTick=source->snapshot()->tick;
        const auto cloudTick=[](const auto& snapshot) {
            const auto state=engine::environmentReader().sample(*snapshot);
            return CloudTick{state.tick,state.seconds,state.weather};
        };
        std::unique_ptr<LocalCloudField> cloud;
        std::filesystem::path cloudDirectory;
        if(clouds.value("volume",source->snapshot()->weather.enabled))
        {
            const char* storage=managed?std::getenv("VSGRAYSIM_CLOUD_PUBLICATION_DIR"):nullptr;
            cloudDirectory=storage?std::filesystem::path(storage):directory;
            cloud=std::make_unique<LocalCloudField>(cloudTick(source->snapshot()),clouds,cloudDirectory,generation);
            source->deferEarthContextToHost();
        }
        const auto recovery=directory/"recovery.json";
        double checkpointDrainMs=0.;
        auto checkpoint=[&]{
            const auto saved=source->saveRecovery(recovery.string());
            checkpointDrainMs=saved.drainMs;
            status["checkpoint_ms"]=saved.writeMs;
            status["recovery_checkpoint"]=recovery.string();
            status["recovery_tick"]=saved.tick;
        };
        checkpoint();status["load_ms"]=millis(started);status["initialized"]=true;status["state"]="paused";status["stage"]="ready";
        bool running=false,requested=false,quit=false;uint64_t stopAtTick=0;
        bool managedWorld=false;
        std::set<uint32_t> desiredProducts,previewedProducts;
        uint64_t previewedRevision=std::numeric_limits<uint64_t>::max();
        uint64_t previewedGpuPublications=0;
        std::set<uint32_t> navigationIds;
        auto navigation=json::array();
        for(const auto& device:equipment.navigation){
            navigation.push_back({{"id",device.id},{"name",device.name},{"platform_id",device.platformId}});
            navigationIds.insert(device.id);
        }
        auto demand=[&]{return net.hasTaskDemand() || (managed && (managedWorld || !desiredProducts.empty()));};
        uint64_t ack=0;std::string input;double tickMs=0;
        std::optional<BrowserEarthSurface> browserEarth;
        if (managed && std::getenv("VSGRAYSIM_WEB_EARTH_ROOT")) browserEarth.emplace(directory,generation);
        const bool hasGpuMeasurements=!equipment.visualOnly&&!equipment.equipment.empty();
        std::deque<double> timings,cycles;
        std::deque<double> radioSceneTimes,radioPublicationTimes;
        std::map<std::string,std::deque<double>> measurementTimings;
        std::optional<Clock::time_point> blockedSince;
        uint64_t backpressureEpisodes=0;
        double backpressureMs=0;
        auto endBackpressure=[&]{
            if(!blockedSince)return;
            backpressureMs+=millis(*blockedSince);
            blockedSince.reset();
        };
        auto update=[&]{
            if(hasGpuMeasurements){
                source->idleMeasurements();
                for(const auto& sample:source->takeMeasurementTimings())
                    for(const auto& [key,value]:sample.items()){
                        auto& values=measurementTimings[key];
                        values.push_back(value.get<double>());
                        if(values.size()>600)values.pop_front();
                    }
            }
            const auto publishedWorld=source->worldRuntime()->read();
            const auto& state=publishedWorld->frame->scene;
            net.setSimMeta(std::filesystem::path(argv[2]).filename().string(),state->timeSeconds(),tickMs>0?1000./tickMs:0,running);
            if (cloud) status["local_cloud"]=cloud->publish();
            if (browserEarth) browserEarth->submit(state);
            const auto meta=net.lastSimMeta();status["running"]=running;status["sim_time"]=state->timeSeconds();status["tick"]=state->tick;status["frames"]=state->tick-initialTick;
            status["fixed_step_seconds"]=state->fixedStep;status["content_revision"]=state->contentRevision;status["source"]=source->diagnostics();status["platforms"]=publishedWorld->frame->platforms;status["world_serial"]=publishedWorld->serial;status["earth"]=cloud?source->hostEarthContext():json::parse(meta.earth_json);status["scene_session_id"]=meta.scene_session_id;
            if (state->contentRevision && status.at("earth").contains("voxel_scene")) {
                auto& descriptor=status.at("earth").at("voxel_scene");
                if(cloud && descriptor.at("tick")==state->tick) {
                    auto published=status.at("local_cloud");
                    published["file"]=(cloudDirectory/("cloud-"+generation+"-"+published.at("revision").get<std::string>()+".bin")).string();
                    descriptor["local_cloud"]=std::move(published);
                    net.setEarthContext(status.at("earth").dump());
                }
                const auto& presentation=status.at("earth").at("voxel_scene").at("scene_presentation");
                if (presentation.contains("radio_validation"))
                    status["radio_validation"]=presentation.at("radio_validation");
            }
            status["equipment"]=json::array();
            for(const auto& e:EquipmentRegistry::instance().listOnline()) {
                const auto s=SimDataBroker::instance().channelStats(e.equipment_id);
                status["equipment"].push_back({{"id",e.equipment_id},{"name",e.name},{"frames",s.published_frames},{"subscribed",SimDataBroker::instance().isSubscribed(e.equipment_id)},{"powered",e.powered}});
            }
            if(managed){
                status["state_revision"]=state->revision;
                status["prescribed_controls"]=source->prescribedControls();
                for(auto& row:status["equipment"]){
                    const auto info=EquipmentRegistry::instance().findById(row.at("id").get<uint32_t>());
                    if(!info)continue;
                    row["platform_id"]=info->platform_id;
                    row["kind"]=sensorTypeName(info->type);
                    row["preview_supported"]=info->type==SensorType::VIS||info->type==SensorType::IR||info->type==SensorType::SONAR;
                }
                for(auto row:navigation){
                    const auto id=row.at("id").get<uint32_t>();
                    row.update({{"kind","navigation"},{"preview_supported",true},{"powered",true},{"frames",state->tick},
                        {"subscribed",desiredProducts.count(id)>0}});
                    status["equipment"].push_back(std::move(row));
                }
                const auto gpuPublications=status.at("source").value("gpu_pool",json::object()).value("published",uint64_t(0));
                if(previewedRevision!=state->revision||previewedProducts!=desiredProducts||previewedGpuPublications!=gpuPublications){
                    refreshPreviewProducts(directory,desiredProducts,status.at("platforms"),navigation,
                        state->tick,state->contentRevision,state->timeSeconds());
                    previewedRevision=state->revision;
                    previewedProducts=desiredProducts;
                    previewedGpuPublications=gpuPublications;
                }
            }
            status["worker_tick_ms"]=tickMs;
            status["subscription_leases"]=net.subscriptionStatus();
            if(!timings.empty()){auto sorted=std::vector<double>(timings.begin(),timings.end());std::sort(sorted.begin(),sorted.end());double sum=0;for(double value:sorted)sum+=value;status["worker_tick_mean_ms"]=sum/sorted.size();status["worker_tick_samples"]=sorted.size();status["worker_tick_p50_ms"]=sorted[(sorted.size()-1)/2];status["worker_tick_p95_ms"]=sorted[size_t((sorted.size()-1)*.95)];}
            if(!cycles.empty()){auto sorted=std::vector<double>(cycles.begin(),cycles.end());std::sort(sorted.begin(),sorted.end());double sum=0;for(double value:sorted)sum+=value;status["simulation_cycle_mean_ms"]=sum/sorted.size();status["simulation_cycle_samples"]=sorted.size();status["simulation_cycle_p50_ms"]=sorted[(sorted.size()-1)/2];status["simulation_cycle_p95_ms"]=sorted[size_t((sorted.size()-1)*.95)];}
            auto distribution=[](const std::deque<double>& values){json result={{"samples",values.size()}};if(values.empty())return result;auto sorted=std::vector<double>(values.begin(),values.end());std::sort(sorted.begin(),sorted.end());double sum=0;for(double value:sorted)sum+=value;result.update({{"mean_ms",sum/sorted.size()},{"p50_ms",sorted[(sorted.size()-1)/2]},{"p95_ms",sorted[size_t((sorted.size()-1)*.95)]}});return result;};
            status["measurement_batches"]=distribution(measurementTimings["sensor_ms"]);
            status["measurement_roundtrips"]=distribution(measurementTimings["roundtrip_ms"]);
            if(radioValidation) status["radio_validation_timings"]={
                {"scene_advance",distribution(radioSceneTimes)},{"publication",distribution(radioPublicationTimes)}};
            if(!running)status["channels"]=products();
            status["run_requested"]=requested;
            const auto& sourceStatus=status.at("source");
            const bool visualOnly=sourceStatus.value("visual_only",false);
            const auto gpu=sourceStatus.value("gpu_pool",json{{"pid",0},{"state","idle"},{"capacity",1}});
            if(hasGpuMeasurements)
                status["measurement_pipeline"]={{"capacity",gpu.at("capacity")},{"pending",gpu.at("pending")},
                    {"high_watermark",gpu.at("high_watermark")},{"completed_tick",gpu.at("completed_tick")},
                    {"backpressure_episodes",backpressureEpisodes},
                    {"backpressure_wait_ms",backpressureMs+(blockedSince?millis(*blockedSince):0.)},
                    {"queue_wait",distribution(measurementTimings["queue_ms"])},
                    {"submit_to_publish",distribution(measurementTimings["completion_ms"])},
                    {"broker_publish",distribution(measurementTimings["publish_ms"])}};
            json workers=json::array();
            workers.push_back({{"kind","world_time_and_physics"},{"pid",::getpid()},{"backend","CPU / existing collision precision"},{"state",running?"running":requested?"waiting_lease":"paused"}});
            const bool gpuTask=!visualOnly&&!equipment.equipment.empty();
            if(gpuTask)
                workers.push_back({{"kind","gpu_measurements"},{"pid",gpu.value("pid",0)},{"backend",gpu.value("backend",std::string("not allocated"))},{"state",gpu.value("state",std::string("idle"))}});
            status["process_pool"]={{"gpu_capacity",gpuTask?1:0},{"gpu_allocation","on data demand; shared scene across equipment jobs"},{"workers",std::move(workers)}};
            status["tasks"]=json::array();const auto worldState=running?"running":requested?"waiting_lease":"paused";
            status["tasks"].push_back({{"id","world.time"},{"type","time_advance"},{"state",worldState},{"pid",::getpid()},{"backend","CPU"},{"period_seconds",state->fixedStep},{"published",state->tick}});
            for(const auto& platform:equipment.platforms)status["tasks"].push_back({{"id","platform."+std::to_string(platform.id)},{"name",platform.name},{"type","platform_motion"},{"state",worldState},{"pid",::getpid()},{"backend","CPU / authoritative physics"},{"period_seconds",state->fixedStep},{"published",state->tick}});
            for(const auto& unit:equipment.navigation)
                status["tasks"].push_back({{"id","navigation."+std::to_string(unit.id)},{"name",unit.name},
                    {"type","navigation_truth"},{"state",worldState},{"pid",::getpid()},{"backend","CPU / scenario snapshot"},
                    {"period_seconds",state->fixedStep},{"published",state->tick}});
            for(const auto& unit:equipment.sounders){
                const auto id=unit.equipment.equipment_id;
                const auto info=EquipmentRegistry::instance().findById(id);
                const auto& broker=SimDataBroker::instance();
                status["tasks"].push_back({{"id","equipment."+std::to_string(id)},{"name",unit.equipment.name},
                    {"type","sonar_depth"},{"pid",::getpid()},{"backend","CPU / scene seabed"},
                    {"state",visualOnly?"preview":!info||!info->powered?"off":!broker.isSubscribed(id)?"waiting_lease":worldState},
                    {"period_seconds",unit.periodSeconds},{"published",broker.channelStats(id).published_frames}});
            }
            for(const auto& spec:equipment.equipment){
                const auto id="equipment."+std::to_string(spec.sensor.id);
                if(visualOnly){
                    status["tasks"].push_back({{"id",id},{"name",spec.equipment.name},{"type","equipment_visual"},
                        {"state",worldState},{"pid",::getpid()},{"backend","CPU / scenario clock"},
                        {"period_seconds",state->fixedStep},{"published",state->tick}});
                    continue;
                }
                const auto info=EquipmentRegistry::instance().findById(spec.sensor.id);
                const bool active=info&&info->powered&&SimDataBroker::instance().isSubscribed(spec.sensor.id);
                const auto counts=SimDataBroker::instance().channelStats(spec.sensor.id);
                const auto type=spec.equipment.type;
                status["tasks"].push_back({{"id",id},{"name",spec.equipment.name},
                    {"type",type==SensorType::IR?"infrared":type==SensorType::RADAR?"radar":type==SensorType::SAR?"sar":"optical"},
                    {"state",!info||!info->powered?"off":!active?"waiting_lease":!requested?"paused":gpu.value("pid",0)>0?"enabled":"queued"},
                    {"pid",gpu.value("pid",0)},{"backend","Vulkan GPU"},
                    {"period_seconds",spec.sensor.period_seconds},{"published",counts.published_frames}});
            }
            status["task_types"]={{{"type","time_advance"},{"supported",true}},{{"type","platform_motion"},{"supported",true}},{{"type","infrared"},{"supported",true}},{{"type","radar"},{"supported",true}},{{"type","optical"},{"supported",true}},{{"type","sar"},{"supported",true},{"product","P0 echo acquisition"}},{{"type","isar"},{"supported",false},{"reason","voxel runtime does not yet provide ISAR motion compensation and imaging"}}};
            status["task_types"].push_back({{"type","navigation_truth"},{"supported",true},
                {"product","WGS84 coordinate and scene-frame velocity in platform telemetry"}});
            status["task_types"].push_back({{"type","sonar_depth"},{"supported",true},
                {"product","vertical sounding of designated scene seabed"}});
            status["ack"]=ack;publish();
        };
        auto tick=[&]{
            const auto begin=Clock::now();
            if(!source->tick(running,[&](const auto& state){
                if(cloud)cloud->advance(cloudTick(state));
            }))throw std::runtime_error(source->diagnostics().dump());
            tickMs=millis(begin);
            timings.push_back(tickMs);
            if(timings.size()>600)timings.pop_front();
            if(radioValidation) {
                const auto stages=source->diagnostics();
                radioSceneTimes.push_back(stages.at("scene_ms").get<double>());
                radioPublicationTimes.push_back(stages.at("scene_publication_ms").get<double>());
                if(radioSceneTimes.size()>600) {radioSceneTimes.pop_front();radioPublicationTimes.pop_front();}
            }
        };
        const auto flags=::fcntl(STDIN_FILENO,F_GETFL,0);::fcntl(STDIN_FILENO,F_SETFL,flags|O_NONBLOCK);
        const auto wallStep=std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(source->fixedStep()));
        auto next=Clock::now(),published=Clock::now();update();
        while(!quit) {
            const auto cycleBegin=Clock::now();bool advanced=false;
            source->servicePresentationCommands();
            ControlCommand control;for(unsigned n=0;n<64&&SimDataBroker::instance().pollControl(&control);++n){}
            char bytes[4096];ssize_t count;
            while((count=::read(STDIN_FILENO,bytes,sizeof(bytes)))>0){input.append(bytes,size_t(count));if(input.size()>65536)throw std::runtime_error("worker command buffer exceeded");}
            if(count==0)break; // Parent closed its command pipe: never orphan a worker.
            size_t end;unsigned handled=0;
            while((end=input.find('\n'))!=std::string::npos && handled++<32) {
                auto line=input.substr(0,end);input.erase(0,end+1);
                const auto command=json::parse(line);
                if(command.at("generation")!=generation)continue;
                const auto op=command.at("command").get<std::string>();
                if(managed&&op=="subscriptions"){
                    desiredProducts = command.at("devices").get<std::set<uint32_t>>();
                    auto sensorDemand = desiredProducts;
                    for (const auto id : navigationIds) sensorDemand.erase(id);
                    net.setPreviewDataDemand(std::move(sensorDemand));
                    managedWorld=command.at("world").get<bool>();
                    continue;
                }
                const auto seq=command.at("seq").get<uint64_t>();if(seq<=ack)continue;
                status.erase("command_error");
                const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
                if(managed&&now>=command.at("valid_until_ms").get<int64_t>())
                    status["command_error"]="control lease expired";
                else if(managed&&op=="set_prescribed_course"){
                    try {
                        source->setPrescribedCourse(command.at("platform_id").get<uint32_t>(),
                            command.at("heading_deg").get<double>(),command.at("speed_mps").get<double>());
                    } catch(const std::invalid_argument& e) {status["command_error"]=e.what();}
                }
                else if(managed&&op=="radio_validation"){
                    try {
                        source->setRadioValidationMode(command.at("mode").get<std::string>());
                    } catch(const std::invalid_argument& e) {status["command_error"]=e.what();}
                }
                else if(op=="play"||op.rfind("play_to:",0)==0){stopAtTick=op=="play"?0:std::stoull(op.substr(8));if(op!="play"&&(!stopAtTick||stopAtTick<=source->snapshot()->tick||stopAtTick-source->snapshot()->tick>100000)){stopAtTick=0;status["command_error"]="target tick must be in the future and within 100000 steps";}else {requested=true;running=demand();status["state"]=running?"running":"waiting_for_leases";source->setPaused(!running);next=Clock::now();}}
                else if(op=="pause"){stopAtTick=0;requested=false;running=false;source->setPaused(true);endBackpressure();checkpoint();status["state"]="paused";}
                else if(op=="step"){
                    if(managed&&(requested||source->snapshot()->tick!=command.at("expected_tick").get<uint64_t>()))
                        status["command_error"]="single step requires the expected paused tick";
                    else {requested=false;running=false;if(demand()){
                        tick();checkpoint();
                        status["single_step_complete_ms"]=tickMs+checkpointDrainMs;
                        status["state"]="paused";
                    }else status["command_error"]="single step requires an active task lease";}
                }
                else if(op=="checkpoint")checkpoint();
                else if(op=="reset_metrics"){
                    timings.clear();cycles.clear();measurementTimings.clear();radioSceneTimes.clear();radioPublicationTimes.clear();
                    source->takeMeasurementTimings();
                    backpressureMs=0;backpressureEpisodes=0;blockedSince.reset();
                }
                else if(op=="stop"){requested=false;running=false;endBackpressure();checkpoint();source->stop();status["state"]="stopped";}
                else if(op=="shutdown"){requested=false;running=false;quit=true;source->stop();status["state"]="stopped";}
                else throw std::runtime_error("unknown worker command: "+op);
                ack=seq;
                if(managed){
                    const auto state=source->snapshot();
                    status["ack_stamp"]={{"tick",std::to_string(state->tick)},
                        {"state_revision",std::to_string(state->revision)},{"content_revision",std::to_string(state->contentRevision)},
                        {"sim_time_ns",std::to_string(std::llround(state->timeSeconds()*1e9))},{"sim_time_s",state->timeSeconds()}};
                }
                update();published=Clock::now();
            }
            const bool shouldRun=requested&&demand();if(shouldRun!=running){running=shouldRun;source->setPaused(!running);next=Clock::now();status["state"]=running?"running":requested?"waiting_for_leases":"paused";}
            const bool measurementSlot=!hasGpuMeasurements||source->pollMeasurements();
            const bool tickDue=running&&Clock::now()>=next;
            if(tickDue&&!measurementSlot){
                if(!blockedSince){blockedSince=Clock::now();++backpressureEpisodes;}
            }else endBackpressure();
            if(tickDue&&measurementSlot){
                tick();advanced=true;next+=wallStep;
                // Acquisitions are periodic bursts, not a constant-cost step.
                // Keep a bounded deadline debt so inexpensive steps can recover
                // from one expensive acquisition. Every numerical step remains
                // exactly fixed; never enlarge dt or discard a physics tick.
                const auto oldest=Clock::now()-4*wallStep;
                if(next<oldest){next=oldest;status["deadline_reanchors"]=status.value("deadline_reanchors",uint64_t(0))+1;}
                status["pacing_policy"]="bounded_catch_up_4";
                if(stopAtTick&&source->snapshot()->tick>=stopAtTick){stopAtTick=0;requested=false;running=false;source->setPaused(true);checkpoint();status["state"]="paused";update();published=Clock::now();}
            }
            if(millis(published)>=100){update();published=Clock::now();}
            if(advanced){cycles.push_back(millis(cycleBegin));if(cycles.size()>600)cycles.pop_front();}
            pollfd pipe{STDIN_FILENO,POLLIN,0};::poll(&pipe,1,running?1:10);
        }
        source->stop();source.reset();net.stop();return 0;
    } catch(const std::exception& error) {
        status["state"]="fault";status["running"]=false;status["error"]=error.what();try{publish();}catch(...){}
        spdlog::error("engine worker: {}",error.what());BrokerNet::instance().stop();return 2;
    }
}
}
