#include <vsgraysim/engine/Project.h>
#include "SimulationEngineWorker.h"
#include "LocalCloudField.h"
#include "WorldWeather.h"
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
#if defined(__GLIBC__)
#include <malloc.h>
#endif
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
#include <QString>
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
            {"coastal_radar_preview",managed&&qEnvironmentVariableIntValue("VSGRAYSIM_COASTAL_PREVIEW")==1},
            {"instance_helpers",managed?qEnvironmentVariableIntValue("VSGRAYSIM_INSTANCE_HELPERS"):1},
            {"measurement_queue_capacity",4},{"incremental_geometry_publication",managed}};
        if(managed){
            bool configured=false;
            const int slotsRequested=qEnvironmentVariableIntValue("VSGRAYSIM_MEASUREMENT_WORKERS",&configured);
            // Zero delegates local placement to the Vulkan registry. Keep
            // remote controllers independent of the controller's hardware.
            // Keep one coastal page cache per local world. Its reserved CPU
            // helper works on independent image rows instead of decoding the
            // same world in a second worker. Preserve explicit/cluster groups.
            const bool local=qEnvironmentVariableIsEmpty("VSGRAYSIM_MEASUREMENT_HUB");
            const bool coast=engineOptions.at("coastal_radar_preview").get<bool>();
            engineOptions["measurement_slots"]=configured?std::clamp(slotsRequested,1,4):(!local?2:coast?1:0);
            engineOptions["measurement_generation"]=generation;
        }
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
            if(deployment.contains("world_environment")){
                auto command=deployment.at("world_environment");
                command["kind"]="environment";
                scene.edit(json::array({command}),scene.snapshot()->revision);
            }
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
        // Operator policy survives explicit checkpoint recovery. Transient
        // display leases always belong to the current generation.
        const auto policyFile=directory/"measurement-policy.json";
        json policies=json::object();
        uint64_t weatherRevision=0;
        json previousProgress=json::object();
        if(argc>5){
            std::ifstream stored(std::filesystem::path(argv[5]).parent_path()/"measurement-policy.json");
            if(stored){
                auto record=json::parse(stored);
                if(record.at("tick")!=initialTick)throw std::runtime_error("measurement checkpoint tick mismatch");
                if(record.contains("cloud")){
                    if(!cloud)throw std::runtime_error("cloud solver missing on recovery");
                    cloud->restore(std::filesystem::path(argv[5]).parent_path()/"cloud-state.bin",record.at("cloud"),cloudTick(source->snapshot()));
                }
                weatherRevision=record.value("weather_revision",uint64_t{});
                previousProgress=record.value("progress",json::object());
                status["resumed_equipment"]=previousProgress;
                policies=record.at("streams");
                if(record.contains("drives"))for(const auto& [key,data]:record.at("drives").items())
                    if(data.value("active",false))source->stationCommand("restore_drive",uint32_t(std::stoul(key)),data);
                for(const auto& [key,policy]:policies.items()){
                    const auto id=uint32_t(std::stoul(key));
                    for(const auto& consumer:policy.at("consumers"))
                        source->controlMeasurement(id,"require",consumer.get<std::string>());
                    source->controlMeasurement(id,policy.at("action").get<std::string>(),{});
                    if(policy.contains("receiver"))source->stationCommand("set_receiver",id,policy.at("receiver"));
                    // A one-shot is never replayed on restart. No held frame crosses generations.
                    if(policy.value("acquisition","continuous")!=std::string("continuous"))
                        source->controlMeasurement(id,"acquisition","standby");
                }
            }
        }
        const auto recovery=directory/"recovery.json";
        double checkpointDrainMs=0.;
        uint64_t checkpointSerial=0;
        const auto store=qEnvironmentVariable("VSGRAYSIM_INSTANCE_ROOT").toStdString();
        bool configuredInterval=false;
        const auto interval=qEnvironmentVariableIntValue("VSGRAYSIM_CHECKPOINT_STEPS",&configuredInterval);
        const auto checkpointSteps=uint64_t(configuredInterval?std::max(0,interval):1500);
        auto checkpoint=[&]{
            const auto start=Clock::now();
            const auto saved=source->saveRecovery(recovery.string());
            json record={{"weather_revision",weatherRevision},{"tick",saved.tick},{"streams",policies},{"drives",source->stationState().at("platforms")}};
            auto& progress=record["progress"]=previousProgress;
            for(const auto& device:equipment.equipment){
                const auto id=device.sensor.id;
                const auto stats=SimDataBroker::instance().channelStats(id);
                const auto key=std::to_string(id);
                if(!stats.published_frames)continue;
                const auto prior=previousProgress.value(key,json::object()).value("published",uint64_t{});
                progress[key]={{"published",prior+stats.published_frames},{"frame_id",stats.last_frame_id},
                    {"generation",generation},{"checkpoint_tick",saved.tick}};
            }
            if(cloud)record["cloud"]=cloud->checkpoint(directory/"cloud-state.bin");
            atomicJson(policyFile,record);
            // Only publish an immutable, complete set. A crash before the service
            // commits its manifest leaves the preceding set untouched.
            namespace fs=std::filesystem;
            auto pin=directory;
            if(managed&&!store.empty()){
                pin=fs::path(store)/(generation+"-"+std::to_string(++checkpointSerial));
                if(!fs::create_directories(pin))throw std::runtime_error("checkpoint path collision");
                for(const auto name:{"recovery.json","measurement-policy.json","deployment-equipment.json","cloud-state.bin"}){
                    if(!fs::exists(directory/name))continue;
                    std::error_code error;
                    fs::create_hard_link(directory/name,pin/name,error);
                    if(error)fs::copy_file(directory/name,pin/name);
                }
            }
            checkpointDrainMs=saved.drainMs;
            status["checkpoint_ms"]=millis(start);
            status["recovery_checkpoint"]=(pin/"recovery.json").string();
            status["recovery_tick"]=saved.tick;
        };
        checkpoint();
#if defined(__GLIBC__)
        // Release startup/checkpoint scratch before the first clients attach.
        if(managed)::malloc_trim(0);
#endif
        status["load_ms"]=millis(started);status["initialized"]=true;status["state"]="paused";status["stage"]="ready";
        bool running=false,requested=false,quit=false;uint64_t stopAtTick=0;
        bool managedWorld=false;
        std::set<uint32_t> desiredProducts,previewedProducts,unavailable;
        uint64_t previewedRevision=std::numeric_limits<uint64_t>::max();
        uint64_t previewedGpuPublications=0;
        std::deque<uint64_t> displayHistory;
        // The render process reads status.json asynchronously. Pin exactly the
        // products visible at publication, before exposing the matching pose.
        // QSaveFile replaces frame files atomically, so links stay immutable.
        auto retainDisplay=[&](const auto& state){
            namespace fs=std::filesystem;
            const auto tick=state->tick;
            const auto folder=directory/("display-"+std::to_string(tick));
            if(displayHistory.empty()||displayHistory.back()!=tick){
                displayHistory.push_back(tick);
                if(displayHistory.size()>48){
                    std::error_code ec;
                    fs::remove_all(directory/("display-"+std::to_string(displayHistory.front())),ec);
                    displayHistory.pop_front();
                }
            }
            fs::create_directories(folder);
            auto pinned=json::array();
            for(auto id:desiredProducts){
                if(unavailable.count(id))continue;
                const auto name="frame-"+std::to_string(id)+".json";
                std::error_code ec;
                fs::remove(folder/(name+".new"),ec);
                fs::create_hard_link(directory/name,folder/(name+".new"),ec);
                if(ec)continue;
                fs::rename(folder/(name+".new"),folder/name,ec);
                if(!ec)pinned.push_back(id);
            }
            atomicJson(folder/"world.json",{{"generation_id",generation},{"tick",std::to_string(tick)},
                {"content_revision",std::to_string(state->contentRevision)},{"sim_time_s",state->timeSeconds()},
                {"platforms",status.at("platforms")},{"pinned",std::move(pinned)}});
        };
        std::set<uint32_t> navigationIds;
        auto navigation=json::array();
        for(const auto& device:equipment.navigation){
            navigation.push_back({{"id",device.id},{"name",device.name},{"platform_id",device.platformId}});
            navigationIds.insert(device.id);
        }
        // An authenticated play command owns a background run independently of UI connections.
        const bool accountRun=managed && qEnvironmentVariableIntValue("VSGRAYSIM_ACCOUNT_RUN")==1;
        bool internalDemand=false;
        auto demand=[&]{return accountRun || internalDemand || net.hasTaskDemand() || (managed && (managedWorld || !desiredProducts.empty()));};
        uint64_t ack=0;std::string input;double tickMs=0;
        std::optional<BrowserEarthSurface> browserEarth;
        if (managed && std::getenv("VSGRAYSIM_WEB_EARTH_ROOT")) browserEarth.emplace(directory,generation);
        const bool coastalPreview=source->diagnostics().value("coastal_radar_preview",false);
        status["coastal_radar_preview"]=coastalPreview;
        const bool hasMeasurementPool=source->diagnostics().contains("gpu_pool");
        std::deque<double> timings,cycles,wallIntervals;
        std::optional<Clock::time_point> lastAdvance;
        auto rateStart=Clock::now();
        std::map<std::string,uint64_t> rateBase;
        std::map<std::string,double> rates;
        std::deque<double> radioSceneTimes,radioPublicationTimes;
        std::map<std::string,std::deque<double>> measurementTimings,stageTimes;
        std::map<std::string,uint64_t> stageCount,stageLanes;
        std::map<unsigned,std::deque<double>> laneTimes,computeTimes,receiverTimes;
        std::map<unsigned,std::deque<bool>> sharedTimes;
        std::map<unsigned,uint64_t> laneStarts,receiverStarts;
        auto appendSample=[](auto& series,auto value){
            series.push_back(value);
            if(series.size()>600)series.pop_front();
        };
        const std::vector<std::pair<std::string,std::string>> stages={{"motion","轨迹预测"},{"environment","风浪响应"},
            {"physics","物理求解"},{"publication","状态发布"},{"equipment","海岸回波采样"}};
        std::optional<Clock::time_point> blockedSince;
        uint64_t backpressureEpisodes=0;
        double backpressureMs=0;
        auto endBackpressure=[&]{
            if(!blockedSince)return;
            backpressureMs+=millis(*blockedSince);
            blockedSince.reset();
        };
        auto update=[&]{
            if(hasMeasurementPool){
                source->idleMeasurements();
                for(const auto& sample:source->takeMeasurementTimings()){
                    const auto slot=sample.at("slot").get<unsigned>();
                    const auto incarnation=sample.at("worker_start").get<uint64_t>();
                    if(laneStarts[slot]!=incarnation){
                        laneStarts[slot]=incarnation;
                        laneTimes[slot].clear();
                        computeTimes[slot].clear();
                    }
                    appendSample(laneTimes[slot],sample.at("roundtrip_ms").get<double>());
                    const double compute=sample.at("sensor_ms").get<double>();
                    appendSample(computeTimes[slot],compute);
                    for(const auto& product:sample.at("products")){
                        const auto id=product.get<unsigned>();
                        if(receiverStarts[id]!=incarnation){
                            receiverStarts[id]=incarnation;
                            receiverTimes[id].clear();
                            sharedTimes[id].clear();
                        }
                        appendSample(receiverTimes[id],compute);
                        appendSample(sharedTimes[id],sample.at("products").size()>1);
                    }
                    for(const auto& [key,value]:sample.items()){
                        if(key=="slot"||key=="products"||key=="worker_start")continue;
                        auto& values=measurementTimings[key];
                        values.push_back(value.get<double>());
                        if(values.size()>600)values.pop_front();
                    }
                }
            }
            const auto publishedWorld=source->worldRuntime()->read();
            const auto& state=publishedWorld->frame->scene;
            net.setSimMeta(std::filesystem::path(argv[2]).filename().string(),state->timeSeconds(),tickMs>0?1000./tickMs:0,running);
            if (cloud) status["local_cloud"]=cloud->publish(accountRun&&running);
            auto& alignment=status["time_alignment"];
            alignment={{"world_tick",state->tick},{"seconds",state->timeSeconds()},{"fixed_step_s",state->fixedStep},
                {"checkpoint_tick",status.at("recovery_tick")}};
            if(cloud){
                const auto step=std::stoull(status.at("local_cloud").at("field_tick").get<std::string>());
                if(step>state->tick)throw std::runtime_error("cloud publication ahead of world");
                alignment["cloud_tick"]=step;
                alignment["cloud_age_steps"]=state->tick-step;
            }
            if (browserEarth) browserEarth->submit(state);
            status["world_weather"]=weather::describe(state->weather,state->timeSeconds(),weatherRevision);
            status["world_weather"]["utc_origin"]=state->utcOrigin;
            const auto utc=earth::sceneUtc(state->utcOrigin,state->timeSeconds());
            status["world_weather"]["utc_seconds"]=std::clamp(int(utc.hours*3600.+1e-6),0,86399);
            status["world_weather"]["utc_date"]={utc.year,utc.month,utc.day};
            // Local thermodynamic cells retain their simulation phase. Place the
            // published cloud layer at the sampled cloud base, also while paused.
            if(cloud&&state->weather.enabled)
                status["local_cloud"]["origin_east_up_north_m"][1]=status.at("world_weather").at("cloud_base_m");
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
                std::set<uint32_t> blocked;
                internalDemand=false;
                if(hasMeasurementPool)for(const auto& lane:status.at("source").at("gpu_pool").at("workers")){
                    for(const auto& [key,stream]:lane.at("streams").items()){
                        const auto id=uint32_t(std::stoul(key));
                        const auto acquisition=stream.value("acquisition",std::string("continuous"));
                        const bool held=acquisition=="held"&&stream.at("policy")!="stopped";
                        const bool ready=held||(stream.at("demand")==true&&!stream.value("awaiting_sample",false)
                            &&lane.at("state")!="fault"&&lane.at("state")!="recovering");
                        if(!ready)blocked.insert(id);
                        if(stream.at("policy")=="continuous"||
                           (stream.at("policy")=="auto"&&!stream.at("consumers").empty()))internalDemand=true;
                        for(auto& e:status["equipment"])if(e.at("id")==id){
                            e["sample_available"]=ready;
                            e["task_policy"]=stream.at("policy");
                            if(ready&&stream.contains("range_track"))e["range_track"]=stream.at("range_track");
                            e["acquisition"]=acquisition;
                            e["mode_tick"]=std::to_string(stream.at("mode_tick").get<uint64_t>());
                            e["mode_revision"]=stream.at("mode_revision");
                            if(stream.contains("first_frame"))e["first_mode_frame"]=stream.at("first_frame");
                        }
                    }
                }
                status["state_revision"]=state->revision;
                status["prescribed_controls"]=source->prescribedControls();
                const auto stations=source->stationState();
                for(auto& [key,control]:status["prescribed_controls"].items())
                    if(stations.at("platforms").contains(key))control["station"]=stations.at("platforms").at(key);
                for(auto& row:status["equipment"]){
                    const auto info=EquipmentRegistry::instance().findById(row.at("id").get<uint32_t>());
                    if(!info)continue;
                    row["platform_id"]=info->platform_id;
                    row["kind"]=sensorTypeName(info->type);
                    if(info->type==SensorType::SONAR&&stations.contains("sounders")){
                        const auto mode=stations.at("sounders").at(std::to_string(info->equipment_id));
                        row["acquisition"]=mode;
                        row["sample_available"]=mode!="standby"&&mode!="single"&&row.at("frames")!=0;
                        if(!row.at("sample_available").get<bool>())blocked.insert(info->equipment_id);
                    }
                    if(coastalPreview&&info->type==SensorType::RADAR)for(const auto& spec:equipment.equipment)
                        if(spec.sensor.id==info->equipment_id)row["waveform"]=spec.previewWaveform.name();
                    const auto key=std::to_string(info->equipment_id);
                    if(stations.at("equipment").contains(key)){
                        const auto& station=stations.at("equipment").at(key);
                        row["station"]=station;
                        if(row.contains("range_track"))row["station"]["range_track"]=row.at("range_track");
                        if(station.contains("actual")&&station.at("actual").contains("waveform"))
                            row["waveform"]=station.at("actual").at("waveform");
                    }
                    row["preview_supported"]=info->type==SensorType::VIS||info->type==SensorType::IR||info->type==SensorType::SONAR||info->type==SensorType::RADAR;
                }
                if(blocked!=unavailable){unavailable=std::move(blocked);previewedRevision=UINT64_MAX;}
                for(auto row:navigation){
                    const auto id=row.at("id").get<uint32_t>();
                    row.update({{"kind","navigation"},{"preview_supported",true},{"powered",true},{"frames",state->tick},
                        {"subscribed",desiredProducts.count(id)>0}});
                    status["equipment"].push_back(std::move(row));
                }
                const auto gpuPublications=status.at("source").value("gpu_pool",json::object()).value("published",uint64_t(0));
                if(previewedRevision!=state->revision||previewedProducts!=desiredProducts||previewedGpuPublications!=gpuPublications){
                    refreshPreviewProducts(directory,desiredProducts,status.at("platforms"),navigation,status.at("equipment"),
                        state->tick,state->contentRevision,state->timeSeconds());
                    retainDisplay(state);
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
            auto lanes=gpu.value("workers",json::array());
            for(auto& lane:lanes){
                const int pid=lane.at("pid").get<int>();
                if(pid<=0||lane.value("remote",false))continue;
                std::ifstream stat("/proc/"+std::to_string(pid)+"/statm");
                uint64_t pages=0,resident=0;
                if(stat>>pages>>resident)lane["rss_mib"]=resident*uint64_t(::sysconf(_SC_PAGESIZE))/(1024*1024);
            }
            auto& clocks=alignment["equipment"]=json::array();
            for(const auto& lane:lanes){
                const auto through=lane.at("completed_tick").get<uint64_t>();
                if(through>state->tick)throw std::runtime_error("measurement ahead of world");
                clocks.push_back({{"slot",lane.at("slot")},{"through_tick",through},{"state",lane.at("state")},
                    {"age_steps",state->tick-through},{"replayed_steps",lane.at("replayed_steps")},{"skipped_steps",lane.at("skipped_steps")}});
            }
            std::map<uint32_t,json> assignments;
            for(const auto& lane:lanes)
                for(const auto& id:lane.at("equipment_ids"))assignments.emplace(id.get<uint32_t>(),lane);
            if(hasMeasurementPool)
                status["measurement_pipeline"]={{"capacity",gpu.at("capacity")},{"pending",gpu.at("pending")},
                    {"staged_ticks",gpu.value("staged_ticks",0u)},{"rpc_batches",gpu.value("rpc_batches",uint64_t(0))},
                    {"truth_ticks",gpu.value("jobs",uint64_t(0))},{"worker_count",lanes.size()},
                    {"active_workers",std::count_if(lanes.begin(),lanes.end(),[](const auto& lane){return lane.at("pid")!=0;})},
                    {"high_watermark",gpu.at("high_watermark")},{"completed_tick",gpu.at("completed_tick")},
                    {"backpressure_episodes",backpressureEpisodes},
                    {"backpressure_wait_ms",backpressureMs+(blockedSince?millis(*blockedSince):0.)},
                    {"queue_wait",distribution(measurementTimings["queue_ms"])},
                    {"submit_to_publish",distribution(measurementTimings["completion_ms"])},
                    {"broker_publish",distribution(measurementTimings["publish_ms"])}};
            json workers=json::array();
            workers.push_back({{"kind","world_time_and_physics"},{"pid",::getpid()},{"backend","CPU / existing collision precision"},{"state",running?"running":requested?"waiting_lease":"paused"}});
            for(const auto& lane:lanes) {
                workers.push_back({{"node",lane.at("node")},{"remote",lane.at("remote")},{"kind",lane.at("kind")},
                    {"slot",lane.at("slot")},{"pid",lane.at("pid")},{"state",lane.at("state")},
                    {"backend",lane.at("backend")},{"equipment_ids",lane.at("equipment_ids")},
                    {"completed_tick",lane.at("completed_tick")},{"published",lane.at("published")},
                    {"failures",lane.at("failures")},{"skipped_steps",lane.at("skipped_steps")},{"replayed_steps",lane.at("replayed_steps")},
                    {"pending",lane.at("pending")},{"rpc_batches",lane.at("rpc_batches")},
                    {"sample_items",lane.at("sample_items")},{"roundtrip_ms",lane.at("roundtrip_ms")},
                    {"initialization_ms",lane.at("initialization_ms")},{"rss_mib",lane.value("rss_mib",0u)},
                    {"reserved_ram_mib",lane.at("reserved_ram_mib")},{"reserved_gpu_mib",lane.at("reserved_gpu_mib")}});
            }
            status["process_pool"]={{"gpu_capacity",std::count_if(lanes.begin(),lanes.end(),[](const auto& l){return l.at("kind")=="gpu_measurements";})},
                {"measurement_capacity",lanes.size()},{"gpu_allocation","lease-driven, bounded ordered measurement partitions"},
                {"workers",std::move(workers)}};
            status["tasks"]=json::array();const auto worldState=running?"running":requested?"waiting_lease":"paused";
            status["tasks"].push_back({{"id","world.time"},{"type","time_advance"},{"state",worldState},{"pid",::getpid()},{"backend","CPU"},{"period_seconds",state->fixedStep},{"published",state->tick}});
            if(cloud) {
                const auto& field=status.at("local_cloud");
                const auto fieldTick=std::stoull(field.at("field_tick").get<std::string>());
                status["tasks"].push_back({{"id","world.cloud"},{"name","云场发布"},{"type","cloud_field"},
                    {"state",worldState},{"pid",::getpid()},{"backend","GPU / CPU"},
                    {"field_tick",fieldTick},{"mode","第 "+std::to_string(fieldTick)+" 步"},
                    {"published",std::stoull(field.at("revision").get<std::string>())}});
            }
            for(const auto& [key,title]:stages) {
                if(key=="equipment"&&(!coastalPreview||hasMeasurementPool))continue;
                json row={{"id","stage."+key},{"name",title},{"type","cpu_stage"},{"state",worldState},
                    {"pid",::getpid()},{"backend","CPU"},{"published",stageCount[key]},
                    {"peak_lanes",stageLanes[key]}};
                row["depends_on"]=json::array({key=="motion"?"world.time":key=="environment"?"stage.motion":
                    key=="physics"?"stage.environment":key=="publication"?"stage.physics":"stage.publication"});
                row["completed_tick"]=state->tick;
                if(!stageTimes[key].empty())row["p95_ms"]=distribution(stageTimes[key]).at("p95_ms");
                status["tasks"].push_back(std::move(row));
            }
            for(const auto& lane:lanes) {
                const auto slot=lane.at("slot").get<unsigned>();
                status["tasks"].push_back({{"id","worker."+std::to_string(slot)},{"type","measurement_worker"},
                    {"name","装备计算进程 "+std::to_string(slot+1)},{"pid",lane.at("pid")},{"state",lane.at("state")},
                    {"backend",lane.at("backend")},{"mode","完成第 "+lane.at("completed_tick").dump()+" 步 · 排队 "+lane.at("pending").dump()},
                    {"published",lane.at("published")},{"equipment_ids",lane.at("equipment_ids")},
                    {"sample_items",lane.at("sample_items")},{"completed_tick",lane.at("completed_tick")}});
                auto& row=status["tasks"].back();
                if(lane.at("pid")>0&&lane.at("starts")==laneStarts[slot]&&!computeTimes[slot].empty()){
                    row["compute_p95_ms"]=distribution(computeTimes[slot]).at("p95_ms");
                    row["p95_ms"]=distribution(laneTimes[slot]).at("p95_ms");
                }
                if(lane.contains("rss_mib"))row["mode"]=row.at("mode").get<std::string>()+" · "+lane.at("rss_mib").dump()+" MiB";
                for(const auto key:{"failures","retry_attempts","last_error","failed_tick","skipped_steps","replayed_steps","starts","remote","node","snapshot_bytes","result_bytes"})
                    row[key]=lane.at(key);
                row["initialization_ms"]=lane.at("initialization_ms");
                if(lane.value("remote",false)){
                    if(!lane.at("node").get<std::string>().empty())
                        row["mode"]=lane.at("node").get<std::string>()+" · "+row.at("mode").get<std::string>();
                } else row["rss_mib"]=lane.value("rss_mib",0u);
            }
            for(const auto& platform:equipment.platforms){
                const auto found=state->objects.find(platform.object);
                if(found==state->objects.end())continue;
                const auto& object=found->second;
                const auto response=object.motionResponse;
                const auto mode=response==earth::VoxelMotionResponse::Waves?"轨迹 + 海浪":
                    response==earth::VoxelMotionResponse::Gusts?"轨迹 + 阵风":object.poseTrack?"轨迹":object.body.motion.c_str();
                status["tasks"].push_back({{"id","platform."+std::to_string(platform.id)},{"name",platform.name},
                    {"type","platform_motion"},{"depends_on",{"stage.motion","stage.environment"}},{"completed_tick",state->tick},{"model",platform.modelId},{"mode",mode},{"state",worldState},
                    {"pid",::getpid()},{"backend","CPU / authoritative physics"},{"period_seconds",state->fixedStep},{"published",state->tick}});
            }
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
                const auto lane=assignments.find(spec.sensor.id);
                const int pid=lane!=assignments.end()?lane->second.at("pid").get<int>():int(::getpid());
                status["tasks"].push_back({{"id",id},{"name",spec.equipment.name},
                    {"type",type==SensorType::IR?"infrared":type==SensorType::RADAR?"radar":type==SensorType::SAR?"sar":"optical"},
                    {"state",!info||!info->powered?"off":!active?"waiting_lease":!requested?"paused":pid>0?"enabled":"queued"},
                    {"pid",pid},{"backend",lane!=assignments.end()?lane->second.at("backend"):json(coastalPreview?"CPU / coastal surface preview":"Vulkan GPU")},
                    {"period_seconds",spec.sensor.period_seconds},{"published",counts.published_frames}});
                auto& task=status["tasks"].back();
                if(lane!=assignments.end()) {
                    const auto& worker=lane->second;
                    const auto& stream=worker.at("streams").at(std::to_string(spec.sensor.id));
                    task.update(stream);
                    task["equipment_id"]=spec.sensor.id;
                    if(auto stats=worker.find("scheduler");stats!=worker.end())
                        for(auto key:{"device_uuid","active_queues_peak","graph_tasks","trace_strips","shared_refits","queue_submissions"})
                            if(stats->contains(key))task[key]=stats->at(key);
                    if(auto it=receiverTimes.find(spec.sensor.id);it!=receiverTimes.end()&&pid>0&&worker.at("starts")==receiverStarts[spec.sensor.id]){
                        task["compute_p95_ms"]=distribution(it->second).at("p95_ms");
                        task["compute_samples"]=it->second.size();
                        const auto& shared=sharedTimes.at(spec.sensor.id);
                        task["shared_batches"]=std::count(shared.begin(),shared.end(),true);
                    }
                    task["failures"]=worker.at("failures");
                    task["last_error"]=worker.at("last_error");
                    task["depends_on"]={"stage.publication","platform."+std::to_string(spec.equipment.platform_id)};
                    if(stream.at("policy")=="stopped")task["state"]="stopped";
                    else if(info&&info->powered&&(stream.at("acquisition")=="standby"||stream.at("acquisition")=="held"))
                        task["state"]=stream.at("acquisition");
                    else if(info&&info->powered&&stream.at("demand")==true){
                        if(worker.at("state")=="fault"||worker.at("state")=="recovering")task["state"]=worker.at("state");
                        else task["state"]=!requested?"paused":pid<=0?"queued":stream.at("awaiting_sample")==true?"warming":"enabled";
                    }
                    task["node"]=worker.at("node");
                    task["remote"]=worker.at("remote");
                    task["worker_slot"]=lane->second.at("slot");
                    task["completed_tick"]=lane->second.at("completed_tick");
                }
                task["platform_id"]=spec.equipment.platform_id;
                task["model"]=spec.equipment.model_id;
                if(spec.sensor.radar) {
                    const auto& radar=*spec.sensor.radar;
                    task.update({{"mode",spec.previewWaveform.name()},{"bandwidth_hz",radar.bandwidth_hz},
                        {"prf_hz",radar.prf},{"pulse_width_s",radar.pulse_width_s},{"samples",radar.n_fast}});
                } else {
                    const auto& p=spec.sensor.profile;
                    task.update({{"mode",spec.equipment.model_id},{"exposure_ms",p.detector.integration_ms},
                        {"netd_mk",p.detector.netd_mk},{"width",p.width},{"height",p.height},
                        {"wavelength_um",{p.band.lambda_min*1e6,p.band.lambda_max*1e6}}});
                }
            }
            const auto sampled=Clock::now();
            const double elapsed=millis(rateStart,sampled)*.001;
            const bool refreshRates=rateBase.empty() || elapsed>=1.;
            for(auto& task:status["tasks"]){
                const auto key=task.at("id").get<std::string>();
                const auto total=task.at("published").get<uint64_t>();
                if(refreshRates){
                    const auto prior=rateBase.find(key);
                    if(prior!=rateBase.end() && total>=prior->second && elapsed>0)
                        rates[key]=double(total-prior->second)/elapsed;
                    else rates.erase(key);
                    rateBase[key]=total;
                }
                if(rates.contains(key)) task["published_per_s"]=rates.at(key);
            }
            if(refreshRates){rateStart=sampled;status["telemetry_window_s"]=elapsed;}
            if(!wallIntervals.empty()){
                auto sorted=std::vector<double>(wallIntervals.begin(),wallIntervals.end());
                std::sort(sorted.begin(),sorted.end());
                status["wall_interval_p95_ms"]=sorted[size_t((sorted.size()-1)*.95)];
            }
            status["task_types"]={{{"type","time_advance"},{"supported",true}},{{"type","platform_motion"},{"supported",true}},{{"type","infrared"},{"supported",true}},{{"type","radar"},{"supported",true}},{{"type","optical"},{"supported",true}},{{"type","sar"},{"supported",true},{"product","P0 echo acquisition"}},{{"type","isar"},{"supported",false},{"reason","voxel runtime does not yet provide ISAR motion compensation and imaging"}}};
            status["task_types"].push_back({{"type","cpu_stage"},{"supported",true}});
            status["task_types"].push_back({{"type","navigation_truth"},{"supported",true},
                {"product","WGS84 coordinate and scene-frame velocity in platform telemetry"}});
            status["task_types"].push_back({{"type","sonar_depth"},{"supported",true},
                {"product","vertical sounding of designated scene seabed"}});
            status["ack"]=ack;publish();
        };
        auto tick=[&]{
            const auto begin=Clock::now();
            const auto expected=source->snapshot()->tick+1;
            if(!source->tick(running,[&](const auto& state){
                if(state->tick!=expected)throw std::runtime_error("non-contiguous world clock");
                if(cloud) {
                    cloud->advance(cloudTick(state));
                    if(accountRun&&running)cloud->stageDisplay();
                }
            }))throw std::runtime_error(source->diagnostics().dump());
            tickMs=millis(begin);
            timings.push_back(tickMs);
            if(timings.size()>600)timings.pop_front();
            const auto report=source->diagnostics();
            if(report.contains("stages"))for(const auto& [key,stage]:report.at("stages").items()){
                const auto items=stage.at("items").get<uint64_t>();
                if(!items)continue;
                stageCount[key]+=items;
                stageLanes[key]=std::max(stageLanes[key],stage.at("lanes").get<uint64_t>());
                auto& samples=stageTimes[key];
                samples.push_back(stage.at("ms").get<double>());
                if(samples.size()>600)samples.pop_front();
            }
            if(radioValidation) {
                const auto& stages=report;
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
                if(managed&&op=="suspend_service"){
                    if(status.at("state")!="stopped"){
                        running=requested=false;
                        source->setPaused(true);
                        checkpoint();
                        status["state"]="paused";
                        update();
                    }
                    quit=true;
                    break;
                }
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
                else if(managed&&op=="set_weather"){
                    if(command.at("expected_weather_revision")!=weatherRevision)
                        status["command_error"]="环境已更新，请刷新后重试";
                    else try {
                        const auto state=source->snapshot();
                        auto nextWeather=weather::intervene(state->weather,state->timeSeconds(),command.at("arguments"));
                        const auto& args=command.at("arguments");
                        auto origin=state->utcOrigin;
                        if(args.contains("utc_seconds"))
                            origin=weather::retime(origin,state->timeSeconds(),args.at("utc_seconds").get<int>());
                        source->applyWeather(nextWeather,state->revision,origin);
                        ++weatherRevision;
                    } catch(const std::invalid_argument& error){ status["command_error"]=error.what(); }
                }
                else if(managed&&op=="equipment_task"){
                    try{
                        const auto id=command.at("equipment_id").get<uint32_t>();
                        const auto action=command.at("action").get<std::string>();
                        const auto consumer=command.value("consumer",std::string{});
                        source->controlMeasurement(id,action,consumer);
                        const auto key=std::to_string(id);
                        auto policy=policies.value(key,json{{"action","auto"},{"consumers",json::array()}});
                        auto consumers=policy.at("consumers").get<std::set<std::string>>();
                        if(action=="require")consumers.insert(consumer);
                        else if(action=="release")consumers.erase(consumer);
                        else policy["action"]=action=="restart"?"start":action;
                        policy["consumers"]=consumers;
                        policies[key]=std::move(policy);
                        previewedRevision=UINT64_MAX;
                    }catch(const std::invalid_argument& error){status["command_error"]=error.what();}
                }
                else if(managed&&(op=="set_drive"||op=="set_receiver")){
                    try{
                        const auto id=command.at(op=="set_drive"?"platform_id":"equipment_id").get<uint32_t>();
                        source->stationCommand(op,id,command.at("arguments"));
                        if(op=="set_receiver"){
                            const auto key=std::to_string(id);
                            auto policy=policies.value(key,json{{"action","auto"},{"consumers",json::array()}});
                            policy["receiver"]=command.at("arguments");
                            policies[key]=std::move(policy);
                        }
                        previewedRevision=UINT64_MAX;
                    }catch(const std::invalid_argument& e){status["command_error"]=e.what();}
                }
                else if(managed&&op=="set_acquisition"){
                    try{
                        const auto id=command.at("equipment_id").get<uint32_t>();
                        const auto mode=command.at("mode").get<std::string>();
                        source->controlMeasurement(id,"acquisition",mode);
                        const auto key=std::to_string(id);
                        auto policy=policies.value(key,json{{"action","auto"},{"consumers",json::array()}});
                        policy["acquisition"]=mode;
                        policies[key]=std::move(policy);
                        previewedRevision=UINT64_MAX;
                    }catch(const std::invalid_argument& error){status["command_error"]=error.what();}
                }
                else if(managed&&op=="set_prescribed_course"){
                    try {
                        source->setPrescribedCourse(command.at("platform_id").get<uint32_t>(),
                            command.at("heading_deg").get<double>(),command.at("speed_mps").get<double>(),
                            command.contains("climb_mps")?std::optional<double>{command.at("climb_mps").get<double>()}:std::nullopt);
                    } catch(const std::invalid_argument& e) {status["command_error"]=e.what();}
                }
                else if(managed&&op=="radio_validation"){
                    try {
                        source->setRadioValidationMode(command.at("mode").get<std::string>());
                    } catch(const std::invalid_argument& e) {status["command_error"]=e.what();}
                }
                else if(op=="play"||op.rfind("play_to:",0)==0){stopAtTick=op=="play"?0:std::stoull(op.substr(8));if(op!="play"&&(!stopAtTick||stopAtTick<=source->snapshot()->tick||stopAtTick-source->snapshot()->tick>100000)){stopAtTick=0;status["command_error"]="target tick must be in the future and within 100000 steps";}else {requested=true;running=demand();status["state"]=running?"running":"waiting_for_leases";source->setPaused(!running);next=Clock::now()+wallStep;}}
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
                    timings.clear();cycles.clear();wallIntervals.clear();stageTimes.clear();stageLanes.clear();lastAdvance.reset();status.erase("wall_interval_p95_ms");measurementTimings.clear();laneTimes.clear();computeTimes.clear();receiverTimes.clear();sharedTimes.clear();radioSceneTimes.clear();radioPublicationTimes.clear();
                    source->takeMeasurementTimings();
                    backpressureMs=0;backpressureEpisodes=0;blockedSince.reset();
                }
                else if(op=="stop"){if(accountRun)quit=true;requested=false;running=false;endBackpressure();checkpoint();source->stop();status["state"]="stopped";}
                else if(op=="shutdown"){requested=false;running=false;quit=true;source->stop();status["state"]="stopped";}
                else throw std::runtime_error("unknown worker command: "+op);
                ack=seq;
                if(managed){
                    const auto state=source->snapshot();
                    status["ack_stamp"]={{"weather_revision",std::to_string(weatherRevision)},{"tick",std::to_string(state->tick)},
                        {"state_revision",std::to_string(state->revision)},{"content_revision",std::to_string(state->contentRevision)},
                        {"sim_time_ns",std::to_string(std::llround(state->timeSeconds()*1e9))},{"sim_time_s",state->timeSeconds()}};
                }
                update();published=Clock::now();
            }
            if(!running)lastAdvance.reset();
            const bool shouldRun=requested&&demand();if(shouldRun!=running){running=shouldRun;source->setPaused(!running);next=Clock::now()+wallStep;status["state"]=running?"running":requested?"waiting_for_leases":"paused";}
            const bool measurementSlot=!hasMeasurementPool||source->pollMeasurements();
            const bool tickDue=running&&Clock::now()>=next;
            if(tickDue&&!measurementSlot){
                if(!blockedSince){blockedSince=Clock::now();++backpressureEpisodes;}
            }else endBackpressure();
            if(tickDue&&measurementSlot){
                const auto startedStep=Clock::now();
                tick();advanced=true;
                if(!store.empty()&&checkpointSteps&&source->snapshot()->tick-status.at("recovery_tick").get<uint64_t>()>=checkpointSteps)
                    checkpoint();
                const auto completed=Clock::now();
                if(lastAdvance){
                    wallIntervals.push_back(millis(*lastAdvance,completed));
                    if(wallIntervals.size()>600)wallIntervals.pop_front();
                }
                lastAdvance=completed;
                // No accumulated wall-clock debt. Heavy steps slow this run only.
                next=startedStep+wallStep;
                status["pacing_policy"]="fixed_1x_no_catch_up";
                if(stopAtTick&&source->snapshot()->tick>=stopAtTick){stopAtTick=0;requested=false;running=false;source->setPaused(true);checkpoint();status["state"]="paused";update();published=Clock::now();}
            }
            if(millis(published)>=100){update();published=Clock::now();}
            if(advanced){cycles.push_back(millis(cycleBegin));if(cycles.size()>600)cycles.pop_front();}
            // Commands wake the pipe immediately. Sleep to the next deadline
            // instead of polling the scene owner at 1 kHz while it is idle.
            auto delay=std::chrono::milliseconds(10);
            if(running) {
                const auto left=next-Clock::now();
                delay=left<=Clock::duration::zero()?std::chrono::milliseconds(measurementSlot?0:1):
                    std::min(delay,std::chrono::duration_cast<std::chrono::milliseconds>(left));
            }
            if(input.find('\n')!=input.npos)continue;
            pollfd pipe{STDIN_FILENO,POLLIN,0};
            timespec timeout{0,delay.count()*1000000};
            if(running&&delay.count()==0&&next>Clock::now())
                timeout.tv_nsec=std::max<int64_t>(0,std::chrono::duration_cast<std::chrono::nanoseconds>(next-Clock::now()).count());
            ::ppoll(&pipe,1,&timeout,nullptr);
        }
        source->stop();source.reset();net.stop();return 0;
    } catch(const std::exception& error) {
        status["state"]="fault";status["running"]=false;status["error"]=error.what();try{publish();}catch(...){}
        spdlog::error("engine worker: {}",error.what());BrokerNet::instance().stop();return 2;
    }
}
}
