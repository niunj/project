#include "CoastalRadarPreview.h"
#include <vsgraysim/model_packages/stations/VehicleDrive.h>
#include <vsgraysim/model_packages/stations/SensorSettings.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <vsgraysim/broker/VoxelEquipmentSource.h>
#include <vsgraysim/world/WorldAssets.h>
#include <vsgraysim/broker/VoxelEquipmentProcess.h>
#include <vsgraysim/broker/BrokerNet.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <vsgraysim/kernel/TimeTick.h>
#include <vsgraysim/earth/VoxelScenePackage.h>
#include <vsgraysim/earth/ScenePresentation.h>
#include <vsgraysim/earth/SceneAcoustics.h>
#include <vsgraysim/earth/RadioValidation.h>
#include <simcore/Orientation.h>
#include <vsgraysim/render/PublishedCloudVolume.h>
#include <cstring>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <set>
#include <stdexcept>
#include <unistd.h>

namespace vsgraysim {
using vsgraysim::earth::operator*;
namespace {
using json=nlohmann::json;
namespace fs=std::filesystem;
json read(const std::string& path, uint64_t budget) {
    if(!fs::is_regular_file(path)||fs::file_size(path)>budget)throw std::invalid_argument("missing or oversized scene resource: "+path);
    std::ifstream input(path);return json::parse(input);
}
std::string resolve(const json& value,const fs::path& directory) {
    auto path=fs::path(value.get<std::string>());if(path.is_relative())path=directory/path;
    path=fs::weakly_canonical(path);if(!fs::is_regular_file(path))throw std::invalid_argument("missing scene resource: "+path.string());return path.string();
}
json matrixJson(const glm::dmat4& m) {auto out=json::array();for(int c=0;c<4;++c)for(int r=0;r<4;++r)out.push_back(m[c][r]);return out;}
glm::dvec3 vector(const json& j) {
    if(!j.is_array()||j.size()!=3)throw std::invalid_argument("invalid published velocity");
    glm::dvec3 out(j[0].get<double>(),j[1].get<double>(),j[2].get<double>());
    if(!std::isfinite(glm::length(out)))throw std::invalid_argument("nonfinite published velocity");return out;
}
}
json voxelSceneDescriptor(earth::VoxelSceneSnapshotPtr state,const std::string& archive){
    const bool pagedCoast=state->ocean&&fs::path(archive).filename().string().starts_with("geometry-");
    json poses=json::object();
    for(const auto& [id,o]:state->objects){
        const auto pose=o.pose(state->tick,state->fixedStep);
        // Preserve all dynamic transforms. Only encode a pure translation
        // when it reconstructs the exact matrix and both velocities are zero.
        if(pagedCoast&&o.body.motion=="static"&&(o.role=="terrain"||o.role=="structure")&&
           o.velocity==glm::dvec3(0.)&&o.angularVelocity==glm::dvec3(0.)&&
           pose==earth::spatial::translation(glm::dvec3(pose[3]))){
            poses[id]={pose[3][0],pose[3][1],pose[3][2]};
            continue;
        }
        poses[id]={{"pose",matrixJson(pose)},{"velocity",{o.velocity.x,o.velocity.y,o.velocity.z}},
                   {"angular_velocity",{o.angularVelocity.x,o.angularVelocity.y,o.angularVelocity.z}}};
    }
    json descriptor={{"checkpoint_file",archive},{"revision",state->revision},{"content_revision",state->contentRevision},{"tick",state->tick},{"fixed_step_seconds",state->fixedStep}};
    descriptor["objects"]=std::move(poses);
    if(pagedCoast)descriptor["static_translations"]=1;
    descriptor["utc_origin"]=state->utcOrigin;
    descriptor["weather"]=state->weather.encode();
    if(state->visualAssets)descriptor["world_assets"]=state->visualAssets->manifest.string();
    return descriptor;
}
VoxelSceneProject VoxelSceneProject::open(const std::string& path) {
    VoxelSceneProject out;out.path=fs::absolute(path).lexically_normal().string();out.document=read(out.path,256ULL*1024*1024);
    if(out.document.value("format",std::string())==earth::VoxelScenePackage::format){out.packageManifest=earth::VoxelScenePackage::inspect(out.path);out.document=out.packageManifest.at("topic");out.document["scene"]=out.path;out.document["earth_map"]=earth::VoxelScenePackage::resolveResource(out.document.at("earth_map"),out.path);}
    auto& j=out.document;if(j.at("format")!="earth-scene-topic-v1")throw std::invalid_argument("expected an Earth scene topic");
    for(const auto& f:j.items())if(f.key()!="format"&&f.key()!="name"&&f.key()!="scene"&&f.key()!="earth_map"&&f.key()!="sky"&&f.key()!="clouds"&&f.key()!="camera"&&f.key()!="earth"&&f.key()!="paused"&&f.key()!="equipment"&&f.key()!="checkpoint"&&f.key()!="terrain_paging"&&f.key()!="acoustics"&&f.key()!="radio_validation"&&f.key()!="thermal_landcover")throw std::invalid_argument("unknown scene topic field: "+f.key());
    if(j.contains("thermal_landcover")&&j.at("thermal_landcover")!="rgb-inferred-v1"&&
       j.at("thermal_landcover")!="rgb-inferred-v2")
        throw std::invalid_argument("unsupported terrain thermal profile");
    if(j.contains("acoustics"))earth::validateAcousticTopic(j.at("acoustics"));
    if(j.contains("terrain_paging") && j.at("terrain_paging")!="quad-v1")
        throw std::invalid_argument("unsupported scene topic terrain paging layout");
    const auto directory=fs::path(out.path).parent_path();
    if(!out.packageManifest.is_null())out.scenePath=out.path;
    else {auto source=fs::path(j.at("scene").get<std::string>());if(source.is_relative())source=directory/source;out.scenePath=j.contains("checkpoint")&&!fs::is_regular_file(source)?out.path:resolve(j.at("scene"),directory);}
    out.mapPath=resolve(j.at("earth_map"),directory);
    if(fs::file_size(out.scenePath)>256ULL*1024*1024)throw std::invalid_argument("topic source scene exceeds 256 MiB");
    j["scene"]=out.scenePath;j["earth_map"]=out.mapPath;
    if (j.contains("radio_validation") && !j.at("radio_validation").is_object())
        throw std::invalid_argument("radio_validation must embed a bounded study request");
    if(j.contains("checkpoint")&&j.at("checkpoint").at("format")!="voxel-scene-checkpoint-v1")throw std::invalid_argument("invalid authored voxel checkpoint");
    if(j.contains("equipment")) {
        if(j["equipment"].is_string()) {
            const auto configPath=resolve(j["equipment"],directory);out.equipmentDocument=read(configPath,1024*1024);
            // Resolve the config's old topic before moving the document; the
            // enclosing project intentionally overrides that reference below.
            earth::VoxelEquipmentConfig::parse(out.equipmentDocument,configPath);
        } else out.equipmentDocument=j["equipment"];
        // Embedded devices belong to the enclosing project. Do not persist a
        // stale back-reference which changes on each Save As/reopen.
        out.equipmentDocument.erase("topic");out.equipmentConfig();j["equipment"]=out.equipmentDocument;
    }
    return out;
}
earth::VoxelEquipmentConfig VoxelSceneProject::equipmentConfig() const {
    if(equipmentDocument.is_null()){
        if(document.contains("acoustics")){
            earth::VoxelEquipmentConfig config;
            config.topicPath=path;config.visualOnly=true;
            return config;
        }
        throw std::invalid_argument("scene topic has no equipment configuration");
    }
    auto j=equipmentDocument;j["topic"]=path;return earth::VoxelEquipmentConfig::parse(j,path);
}
std::unique_ptr<earth::VoxelScene> VoxelSceneProject::createScene() const {
    if(document.contains("checkpoint"))return earth::VoxelScene::load(document.at("checkpoint"),path);
    if(!document.contains("thermal_landcover")||!packageManifest.is_null())return earth::VoxelScene::open(scenePath);
    auto scene=read(scenePath,256ULL*1024*1024);
    if(scene.value("format","")!="voxel-scene-v1")return earth::VoxelScene::open(scenePath);
    // Defaults apply only to unassigned terrain. Never replace a calibrated
    // material, an explicit classification or a saved per-cell palette.
    for(auto& object:scene.at("objects")){
        if(object.value("role","")!="terrain"||object.contains("sensor_materials")||
           object.contains("scientific_landcover")||object.contains("scientific_material"))continue;
        auto& source=object.at("source");
        if(source.value("type","")!="earth"||source.contains("thermal_landcover"))continue;
        const auto material=object.value("material",json::object());
        if(material.contains("thermal_response")||material.contains("eps_mwir")||
           material.contains("eps_lwir")||material.contains("emissivity")||material.contains("temperature_k"))continue;
        source["thermal_landcover"]=document.at("thermal_landcover");
    }
    return earth::VoxelScene::load(scene,scenePath);
}
nlohmann::json VoxelSceneProject::saved(const json& checkpoint) const {
    if(checkpoint.at("format")!="voxel-scene-checkpoint-v1")throw std::invalid_argument("cannot save an invalid voxel checkpoint");
    auto out=document;out["checkpoint"]=checkpoint;out["paused"]=true;
    if(!equipmentDocument.is_null())out["equipment"]=equipmentDocument;return out;
}

void applyVoxelInitialPositions(earth::VoxelScene& scene, const json& positions) {
    if (positions.empty()) return;
    const auto state = scene.snapshot();
    auto edits = json::array();
    for (const auto& [id, coordinates] : positions.items()) {
        const auto found = state->objects.find(id);
        if (found == state->objects.end()) throw std::invalid_argument("unknown layout object: " + id);
        const auto& object = found->second;
        if (object.role != "target" || object.poseTrack || object.rotor || !object.parentId.empty())
            throw std::invalid_argument("object does not accept a layout position: " + id);
        auto pose = object.pose(state->tick, state->fixedStep);
        for (size_t axis = 0; axis < 3; ++axis) pose[3][axis] = coordinates.at(axis).get<double>();
        edits.push_back({{"kind","place"},{"object",id},{"pose",matrixJson(pose)},
                         {"velocity_mps",{object.velocity.x,object.velocity.y,object.velocity.z}}});
    }
    scene.edit(edits, state->revision);
}

void applyVoxelModelMaterials(earth::VoxelScene& scene, const json& bindings) {
    if (bindings.empty()) return;
    const auto state = scene.snapshot();
    auto edits = json::array();
    for (const auto& [id, binding] : bindings.items()) {
        const auto found = state->objects.find(id);
        if (found == state->objects.end() || (found->second.role!="target" && found->second.role!="terrain"))
            throw std::invalid_argument("invalid model material target: " + id);
        const auto& material=binding.at("material");
        auto patches=json::array();
        if (!material.empty()) patches.push_back({{"region",nullptr},{"material",material}});
        for (auto region : binding.value("regions",json::array())) {
            auto properties=region.at("material");
            region.erase("material");
            patches.push_back({{"region",std::move(region)},{"material",std::move(properties)}});
        }
        if (!patches.empty())
            edits.push_back({{"kind","sensor_paint"},{"object",id},{"patches",std::move(patches)}});
    }
    if (!edits.empty()) scene.edit(edits, state->revision);
}

struct VoxelEquipmentSource::AcousticPublication {
    earth::SceneAcoustics model;
    json readings=json::array();
    std::map<std::string,earth::AcousticMeter> meters;
    double last=-1.;
};

VoxelEquipmentSource::VoxelEquipmentSource(VoxelSceneProject project,rockyenv::sensor::SensorDevicePtr device):project_(std::move(project)),device_(device) {
    owner_=std::thread([this]{for(;;){std::function<void()> task;{std::unique_lock lock(taskMutex_);taskWake_.wait(lock,[this]{return stopping_||!tasks_.empty();});if(stopping_&&tasks_.empty())return;task=std::move(tasks_.front());tasks_.pop_front();}task();}});
}
void VoxelEquipmentSource::onOwner(std::function<void()> action) {
    if(std::this_thread::get_id()==owner_.get_id()){action();return;}
    auto task=std::make_shared<std::packaged_task<void()>>(std::move(action));auto result=task->get_future();
    {std::lock_guard lock(taskMutex_);if(stopping_||tasks_.size()>=8)throw std::runtime_error("voxel owner queue unavailable");tasks_.push_back([task]{(*task)();});}taskWake_.notify_one();result.get();
}
VoxelEquipmentSource::~VoxelEquipmentSource(){shutdown();{std::lock_guard lock(taskMutex_);stopping_=true;}taskWake_.notify_one();if(owner_.joinable())owner_.join();std::error_code error;if(!archiveDirectory_.empty())fs::remove_all(archiveDirectory_,error);}
bool VoxelEquipmentSource::initialize(const json& options) {
    return initialize(options,{});
}
bool VoxelEquipmentSource::initialize(const json& options,
    const std::function<void(earth::VoxelScene&, VoxelSceneProject&)>& prepare) {
    // TimingBus supplies JSON null when the subsystem has no explicit options.
    if(options.is_null())return initialize(json::object(),prepare);
    bool initialized=false;onOwner([&]{
    if(scene_){initialized=true;return;}
    try {
        instanceTasks_=std::make_unique<tasks::InstanceTasks>(options.value("instance_helpers",1u));
        scene_=project_.createScene();
        if (prepare) {
            scene_->setPaused(true);
            prepare(*scene_,project_);
        }
        const auto config=project_.equipmentConfig();equipment_config_=authoredEquipment_=config;drive_.clear();tuning_.clear();
        if (project_.document.contains("radio_validation")) {
            const auto& request=project_.document.at("radio_validation");
            if (!config.visualOnly || request.dump().size()>16384)
                throw std::invalid_argument("synthetic radio validation requires a visual-only topic and a bounded request");
            radioValidation_=std::make_unique<earth::RadioValidation>(request);
        }
        const bool coastalPreview=options.value("coastal_radar_preview",false) && scene_->snapshot()->ocean &&
            !config.visualOnly && !config.equipment.empty() && std::all_of(config.equipment.begin(),config.equipment.end(),
                [](const auto& e){ return e.equipment.type==SensorType::RADAR || e.equipment.type==SensorType::IR ||
                  (e.equipment.type==SensorType::VIS&&
                   int(e.sensor.output)==4&&e.sensor.profile.width<=96&&e.sensor.profile.height<=64&&
                   e.sensor.period_seconds>=.2); });
        if(!coastalPreview&&!config.visualOnly)for(const auto& e:config.equipment)
            if(!e.previewWaveform.samples.empty())throw std::invalid_argument("requested waveform needs the coastal preview backend");
        const bool infrared=std::any_of(config.equipment.begin(),config.equipment.end(),
            [](const auto& e){return e.equipment.type==SensorType::IR;});
        if(!coastalPreview&&!config.visualOnly&&project_.document.value("clouds",json::object()).value("cover",.5)!=0&&
           std::any_of(config.equipment.begin(),config.equipment.end(),[](const auto& e){return e.equipment.type==SensorType::VIS;}))
            throw std::invalid_argument("visible GPU equipment requires a clear-sky topic");
        if(project_.document.value("sky",json::object()).value("time_scale",1.)!=1)throw std::invalid_argument("equipment and sky must use the same simulation UTC");
        if(options.contains("initial_positions") || options.contains("initial_model_bindings")){
            scene_->setPaused(true);
            applyVoxelInitialPositions(*scene_,options.value("initial_positions",json::object()));
            applyVoxelModelMaterials(*scene_,options.value("initial_model_bindings",json::object()));
        }
        scene_->setPaused(false);fixedStep_=scene_->snapshot()->fixedStep;initialTime_=scene_->snapshot()->timeSeconds();
        for(const auto& platform:config.platforms)
            if(!scene_->snapshot()->objects.count(platform.object))throw std::invalid_argument("platform scene object is missing: "+platform.object);
        for(const auto& sounder:config.sounders){
            const auto snapshot=scene_->snapshot();
            const auto bed=snapshot->objects.find(sounder.seabedObject);
            if(!snapshot->ocean||(sounder.seabedObject!="@terrain"&&(bed==snapshot->objects.end()||bed->second.role!="terrain"||bed->second.body.motion!="static")))
                throw std::invalid_argument("depth sounder requires an ocean and a designated static seabed terrain");
            const auto id=sounder.equipment.equipment_id;
            if(!config.visualOnly&&EquipmentRegistry::instance().findById(id))throw std::invalid_argument("depth sounder ID already registered");
        }
        if(config.visualOnly) {
            for(const auto& equipment:config.equipment)
                if(!equipment.mountObject.empty()&&!scene_->snapshot()->objects.count(equipment.mountObject))
                    throw std::invalid_argument("equipment mount object is missing: "+equipment.mountObject);
        }
        for(const auto& p:config.platforms)if(!p.displayRig.empty()) {
            const auto snap=scene_->snapshot();
            const auto& body=snap->objects.at(p.object);
            if(!body.volume||body.role!="target"||body.provenance.value("up_axis",std::string("y"))!="y"||!fs::is_regular_file(fs::path(p.displayRig)/"m1a2-rig.json"))
                throw std::invalid_argument("missing M1A2 rig or scene object");
            const auto source=body.provenance.value("path",std::string());
            if(fs::path(source).filename()!="M1A2.obj")
                throw std::invalid_argument("M1A2 presentation requires the M1A2 voxel asset");
            auto& visual=presentation_[p.id];
            visual.initialVolume=body.volume;
            visual.position=body.pose(snap->tick,snap->fixedStep)*glm::dvec3{};
            visual.tick=snap->tick;
        }
        if(options.contains("archive_directory")) {
            const auto directory=options.at("archive_directory").get<std::string>();
            if(!fs::path(directory).is_absolute()||!fs::create_directory(directory))throw std::runtime_error("scene archive must be a new private directory");archiveDirectory_=directory;
        } else {
            std::string directory=(fs::temp_directory_path()/"vsgraysim_scene_XXXXXX").string();
            if(!::mkdtemp(directory.data()))throw std::runtime_error("cannot create published scene cache");archiveDirectory_=directory;
        }
        if(options.contains("incremental_geometry_publication")&&
           options.at("incremental_geometry_publication").get<bool>()&&
           (!scene_->snapshot()->ocean||coastalPreview))
            liveArchive_=std::make_unique<earth::VoxelLiveArchiveWriter>(archiveDirectory_);
        if(config.visualOnly){
            std::lock_guard lock(publicationMutex_);
            diagnostics_={{"visual_only",true}};
        }else if(coastalPreview&&!infrared&&(!options.contains("measurement_worker")||!options.contains("measurement_slots"))){
            coastalRadar_=std::make_unique<CoastalRadarPreview>(config,fixedStep_);
            std::lock_guard lock(publicationMutex_);
            diagnostics_["coastal_radar_preview"]=true;
        }else if(!config.equipment.empty()&&options.contains("measurement_worker")){
            auto document=project_.equipmentDocument;document["topic"]=project_.path;
            measurement_process_=std::make_unique<VoxelEquipmentProcess>(*scene_,config,std::move(document),
                options.at("measurement_worker").get<std::string>(),archiveDirectory_+"/gpu-pool",
                options.value("measurement_queue_capacity",size_t(1)),liveArchive_.get(),
                options.value("measurement_slots",1u),options.value("measurement_generation",std::string{}),coastalPreview);
            if(coastalPreview&&std::any_of(config.equipment.begin(),config.equipment.end(),
                [](const auto& e){return e.equipment.type!=SensorType::IR;})){std::lock_guard lock(publicationMutex_);diagnostics_["coastal_radar_preview"]=true;}
            {std::lock_guard lock(publicationMutex_);diagnostics_["gpu_pool"]=measurement_process_->diagnostics();}
        }else if(!config.equipment.empty())runtime_=std::make_unique<earth::VoxelEquipmentRuntime>(*scene_,config,device_,false);
        if(!config.visualOnly)for(const auto& sounder:config.sounders){
            const auto id=sounder.equipment.equipment_id;
            SimDataBroker::instance().resetEquipmentChannel(id);
            EquipmentRegistry::instance().registerEquipment(sounder.equipment);
            registeredSounders_.insert(id);
            sonarModes_[id]="continuous";
        }
        publishState();initialized=true;
    } catch(const std::exception& error) {
        unregisterSounders();instanceTasks_.reset();coastalRadar_.reset();measurement_process_.reset();liveArchive_.reset();runtime_.reset();radioValidation_.reset();scene_.reset();std::lock_guard lock(publicationMutex_);error_=error.what();
    }
    });return initialized;
}
void VoxelEquipmentSource::shutdown(){onOwner([this]{
    onStop();unregisterSounders();instanceTasks_.reset();coastalRadar_.reset();measurement_process_.reset();liveArchive_.reset();runtime_.reset();radioValidation_.reset();scene_.reset();presentation_.clear();acoustics_.reset();
    std::lock_guard lock(publicationMutex_);
    hostEarth_.reset();
    deferEarth_=false;
    world_->setPaused(true);
    world_=std::make_shared<world::WorldRuntime>();
});}
bool VoxelEquipmentSource::hasPresentationControls() const {
    for(const auto& platform:equipment_config_.platforms)if(!platform.displayRig.empty())return true;
    return false;
}
namespace {
// Limits for the prescribed trajectory editor, not certified airframe envelopes.
double courseSpeedLimit(const earth::VoxelEquipmentPlatform& platform,const earth::VoxelSceneSnapshot& state) {
    const auto found=state.objects.find(platform.object);
    if(found==state.objects.end())return 0;
    const auto& object=found->second;
    if(object.body.motion!="prescribed"||object.poseTrack||object.rotor||object.body.fracture||!object.parentId.empty())return 0;
    const auto model=stations::driveModel(platform.modelId);
    return model?model->courseLimit:0.;
}
}
json VoxelEquipmentSource::prescribedControls() const {
    const auto state=snapshot();
    auto controls=json::object();
    if(state)for(const auto& platform:equipment_config_.platforms)
        if(const auto limit=courseSpeedLimit(platform,*state);limit>0){
            auto& caps=controls[std::to_string(platform.id)];
            caps={{"max_speed_mps",limit},{"model","prescribed"}};
            if(const auto climb=stations::driveModel(platform.modelId)->climbLimit;climb>0)caps["max_climb_mps"]=climb;
        }
    return controls;
}

json VoxelEquipmentSource::stationState(){
    json out={{"platforms",json::object()},{"equipment",json::object()}};
    onOwner([&]{
        const auto state=scene_->snapshot();
        for(const auto& p:equipment_config_.platforms)if(courseSpeedLimit(p,*state)>0){
            const auto key=std::to_string(p.id);
            const auto data=drive_.value(key,json::object());
            auto& row=out["platforms"][key];
            const auto model=stations::driveModel(p.modelId);
            row={{"type",model->station},{"dynamics",model->revision},{"active",!data.empty()},
                 {"fields",stations::withValues(model->fields(),data.value("input",json::object()))}};
            row.update(data);
        }
        for(const auto& [id,mode]:sonarModes_)out["sounders"][std::to_string(id)]=mode;
        if(!measurement_process_)return;
        for(const auto& spec:authoredEquipment_.equipment){
            const auto key=std::to_string(spec.sensor.id);
            const auto fields=stations::sensorFields(spec,authoredEquipment_);
            if(fields.empty())continue;
            auto& row=out["equipment"][key];
            row=tuning_.value(key,json::object());
            row["fields"]=stations::withValues(fields,row.value("input",json::object()));
            row["type"]=spec.sensor.radar?"radar":"camera";
        }
    });
    return out;
}

void VoxelEquipmentSource::stationCommand(const std::string& op,uint32_t id,const json& args){
    onOwner([&]{
        const auto state=scene_->snapshot();
        const auto key=std::to_string(id);
        if(op=="set_drive"||op=="restore_drive"){
            for(const auto& p:equipment_config_.platforms)if(p.id==id&&courseSpeedLimit(p,*state)>0){
                const bool restore=op=="restore_drive";
                const auto model=stations::driveModel(p.modelId);
                if(restore&&args.contains("dynamics")&&args.at("dynamics")!=model->revision)
                    throw std::invalid_argument("驾驶模型版本与检查点不一致");
                const auto fields=model->fields();
                auto data=drive_.value(key,json{{"actual",json::object()}});
                data["dynamics"]=model->revision;
                data["input"]=stations::settings(fields,restore?args.at("input"):args);
                if(restore){
                    data["actual"]=args.at("actual");
                    if(args.contains("sample_tick"))data["sample_tick"]=args.at("sample_tick");
                }
                data["tick"]=restore?args.at("tick"):json(state->tick);
                drive_[key]=std::move(data);
                return;
            }
            throw std::invalid_argument("当前平台不可手动驾驶");
        }
        if(op=="set_receiver"&&measurement_process_)for(const auto& s:authoredEquipment_.equipment)if(s.sensor.id==id){
            auto input=stations::settings(stations::sensorFields(s,authoredEquipment_),args);
            auto next=stations::tune(s,authoredEquipment_,input);
            const auto& profile=next.sensor.profile;
            if(!state->ocean||next.equipment.type==SensorType::IR){
                const auto aperture=earth::voxelEquipmentAperture(next,*state);
                try{
                    earth::validateVoxelEarthView(*state,aperture.position,aperture.forward,aperture.up,profile.fov_deg,
                         double(profile.width)/profile.height,next.sensor.radar?next.sensor.radar->range_max_m:1e5);
                }catch(const std::out_of_range&){throw std::invalid_argument("视场超出已发布地形范围");}
            }
            json actual={{"fov_deg",profile.fov_deg}};
            if(next.sensor.radar){
                const auto& radar=*next.sensor.radar;
                actual.update({{"waveform",next.previewWaveform.name()},{"pulse_us",radar.pulse_width_s*1e6},
                    {"bandwidth_mhz",radar.bandwidth_hz/1e6},{"prf_hz",radar.prf}});
            }else actual["integration_ms"]=profile.detector.integration_ms;
            measurement_process_->control(id,"retune",input.dump());
            for(auto& current:equipment_config_.equipment)if(current.sensor.id==id)current=next;
            tuning_[key]={{"input",input},{"actual",actual},{"tick",state->tick}};
            refreshEquipmentVisuals();
            return;
        }
        throw std::invalid_argument("当前装备不支持参数调整");
    });
}

void VoxelEquipmentSource::setPrescribedCourse(uint32_t platformId,double heading,double speed,std::optional<double> climb) {
    onOwner([&]{
        if(!scene_)throw std::logic_error("world is not ready");
        const auto state=scene_->snapshot();
        const auto platform=std::find_if(equipment_config_.platforms.begin(),equipment_config_.platforms.end(),
            [platformId](const auto& candidate){return candidate.id==platformId;});
        const double limit=platform==equipment_config_.platforms.end()?0:courseSpeedLimit(*platform,*state);
        if(limit<=0)throw std::invalid_argument("platform does not support prescribed course control");
        if(!std::isfinite(heading)||heading<0||heading>=360||!std::isfinite(speed)||speed<0||speed>limit)
            throw std::invalid_argument("course heading or speed out of range");
        const auto climbLimit=stations::driveModel(platform->modelId)->climbLimit;
        if(climb&&(climbLimit<=0.||!std::isfinite(*climb)||std::abs(*climb)>climbLimit))
            throw std::invalid_argument("unsupported vertical rate");
        const auto& object=state->objects.at(platform->object);
        const auto actual=object.pose(state->tick,state->fixedStep);
        glm::dvec3 position,scale;
        glm::dquat rotation;
        earth::spatial::decompose(actual,position,rotation,scale);
        const auto angles=simcore::bodyHeadingAngles(rotation);
        const double localHeading=heading-state->anchor.heading_deg;
        const auto course=simcore::bodyHeading(localHeading-platform->modelHeadingDeg,angles.y,angles.z);
        const double radians=simcore::geo::nativegeo::deg2rad(localHeading);
        const json command={{"kind","place"},{"object",platform->object},
            {"pose",matrixJson(vsgraysim::earth::spatial::translation(position)*vsgraysim::earth::spatial::rotation(course))},
            {"velocity_mps",{speed*std::sin(radians),climb.value_or(object.velocity.y),-speed*std::cos(radians)}},
            {"angular_velocity_rad_s",{0,0,0}}};
        // The world owner already runs this command between fixed steps.
        // Reuse the same pose transaction and collision representation as authoring.
        if(measurement_process_)measurement_process_->flush();
        const bool originallyPaused=scene_->paused();
        scene_->setPaused(true);
        try {
            scene_->edit(json::array({command}),state->revision);
        } catch(...) {
            scene_->setPaused(originallyPaused);
            throw;
        }
        scene_->setPaused(originallyPaused);
        drive_.erase(std::to_string(platformId));
        publishState();
    });
}

void VoxelEquipmentSource::onStart(){
    onOwner([this]{
        if(scene_){
            SimDataBroker::instance().serverOnline(true);
            BrokerNet::instance().setFlightControlAvailable(hasPresentationControls());
        }
    });
}
void VoxelEquipmentSource::onStop(){onOwner([this]{if(scene_){BrokerNet::instance().setFlightControlAvailable(false);for(const auto& spec:equipment_config_.equipment)EquipmentRegistry::instance().setActive(spec.sensor.id,false);for(const auto id:registeredSounders_)EquipmentRegistry::instance().setActive(id,false);SimDataBroker::instance().serverOnline(false);}});}

void VoxelEquipmentSource::unregisterSounders() {
    for(const auto id:registeredSounders_){
        EquipmentRegistry::instance().unregisterEquipment(id);
        SimDataBroker::instance().resetEquipmentChannel(id);
    }
    registeredSounders_.clear();
    sonarModes_.clear();
}

void VoxelEquipmentSource::advanceSounders(const earth::VoxelSceneSnapshot& state) {
    auto& broker=SimDataBroker::instance();
    auto& registry=EquipmentRegistry::instance();
    for(const auto& sounder:equipment_config_.sounders){
        const auto id=sounder.equipment.equipment_id;
        if(!registeredSounders_.count(id))continue;
        const auto info=registry.findById(id);
        auto& mode=sonarModes_.at(id);
        if(mode=="standby"||mode=="held"||!info||!info->powered||!broker.isSubscribed(id)){
            registry.setActive(id,false);
            continue;
        }
        if(!state.tick)continue;
        const auto previous=double(state.tick-1)*state.fixedStep;
        tasks::Cadence(1./sounder.periodSeconds).visit(core::fromSeconds(previous),core::fromSeconds(state.timeSeconds()),
            [&](uint64_t ordinal,auto,auto deadline) {
                const auto time=std::clamp(core::toSeconds(deadline),previous,state.timeSeconds());
                const auto truth=scene_->sample(time);
                const auto position=sounder.origin(*truth);
                if(!position){registry.setActive(id,false);return;}
                auto frame=sounder.sample(*truth,*position);
                frame.frame_id=ordinal;
                const bool published=broker.publishSonar(frame);
                if(published&&mode=="single")mode="held";
                registry.setActive(id,published);
            });
    }
}
void VoxelEquipmentSource::onTick(const TimeTick& tick) {
    onOwner([&]{if(!scene_)return;
    try {
        const auto begin=std::chrono::steady_clock::now();
        if(measurement_process_)measurement_process_->beforeTick(archivePath_);
        const auto physicsBegin=std::chrono::steady_clock::now();
        const auto previousContent=scene_->snapshot()->contentRevision;
        auto& executor=*instanceTasks_;
        executor.beginWorldStep(scene_->snapshot()->tick);
        auto pendingDrive=drive_;
        const auto motion=[&](const earth::VoxelSceneSnapshot& previous,earth::VoxelSceneSnapshot& next){
            if(pendingDrive.empty())return;
            const double dt=next.fixedStep;
            glm::dvec3 wind{};
            if(previous.weather.enabled){
                const auto a=previous.weather.windTravel(previous.timeSeconds()),b=previous.weather.windTravel(next.timeSeconds());
                wind=simcore::bodyHeading(-previous.anchor.heading_deg,0,0)*glm::dvec3((b[0]-a[0])/dt,0.,(a[1]-b[1])/dt);
            }
            for(const auto& platform:equipment_config_.platforms){
                const auto key=std::to_string(platform.id);
                if(!pendingDrive.contains(key)||!courseSpeedLimit(platform,previous))continue;
                auto& channel=pendingDrive.at(key);
                const auto& before=previous.objects.at(platform.object);
                auto& after=next.objects.at(platform.object);
                const auto pose=before.pose(previous.tick,dt);
                const auto offset=simcore::bodyHeading(platform.modelHeadingDeg,0,0);
                const auto rotation=glm::quat_cast(glm::dmat3(pose));
                stations::Body body{before.velocity,rotation*glm::conjugate(offset)};
                auto position=glm::dvec3(pose[3]);
                const auto model=stations::driveModel(platform.modelId);
                position+=model->advance(body,channel.at("actual"),channel.at("input"),dt,
                    {wind,previous.anchor.alt_m+position.y});
                if(platform.modelId=="mercedes-amg-g63"){
                    const auto ground=earth::raycastVoxelScene(previous,{position.x,position.y+4,position.z},{0,-1,0},9.,true);
                    if(ground)position.y=ground->position.y-before.localBounds().min.y;
                    else {position=glm::dvec3(pose[3]);body.velocity={};channel["actual"]["speed_mps"]=0.;}
                }
                channel["sample_tick"]=next.tick;
                after.motionOriginTick=next.tick;
                after.basePose=earth::spatial::translation(position)*earth::spatial::rotation(body.orientation*offset);
                after.velocity=body.velocity;
                after.angularVelocity=spatial::bodyAngularVelocity(rotation,body.orientation*offset,dt);
            }
        };
        const auto advance=scene_->advanceTo(initialTime_+tick.sim_time,1,&executor,motion);
        if(advance.steps)drive_.swap(pendingDrive);
        const auto advanced=std::chrono::steady_clock::now();
        // Publish geometry before any product tagged with the new version.
        executor.run(tasks::Stage::Publication,1,[&](size_t){publishState();});
        const auto published=std::chrono::steady_clock::now();
        executor.requireSnapshot(scene_->snapshot()->tick);
        if(advance.steps&&!registeredSounders_.empty())advanceSounders(*scene_->snapshot());
        if(coastalRadar_&&advance.steps)coastalRadar_->advance(equipment_config_,*scene_,executor);
        if(measurement_process_)measurement_process_->advanceMeasurements(archivePath_);
        else if(runtime_)runtime_->advanceMeasurements();
        const auto finished=std::chrono::steady_clock::now();auto ms=[](auto a,auto b){return std::chrono::duration<double,std::milli>(b-a).count();};
        auto sensors=json{{"sensor_ms",0.},{"published",0},{"rejected_windows",0}};
        if(measurement_process_)sensors=measurement_process_->diagnostics();
        else if(runtime_){
            const auto stats=runtime_->statistics();
            sensors={{"sensor_ms",stats.sensorMs},{"published",stats.published},{"rejected_windows",stats.rejectedWindows}};
        }
        std::lock_guard lock(publicationMutex_);diagnostics_={{"scene_ms",ms(physicsBegin,advanced)},{"scene_publication_ms",ms(advanced,published)},{"source_tick_ms",ms(begin,finished)},{"sensor_ms",sensors.at("sensor_ms")},{"published",sensors.at("published")},{"rejected_windows",sensors.at("rejected_windows")},{"visual_only",equipment_config_.visualOnly}};if(measurement_process_)diagnostics_["gpu_pool"]=sensors;
        if(coastalRadar_||(measurement_process_&&scene_->snapshot()->ocean&&
            std::any_of(equipment_config_.equipment.begin(),equipment_config_.equipment.end(),
                [](const auto& e){return e.equipment.type!=SensorType::IR;})))diagnostics_["coastal_radar_preview"]=true;
        using tasks::Stage;
        for(const auto& [name,key]:std::initializer_list<std::pair<const char*,Stage>>{
                {"motion",Stage::Motion},{"environment",Stage::Environment},{"physics",Stage::Physics},
                {"publication",Stage::Publication},{"equipment",Stage::Equipment}}) {
            const auto stage=executor.report(key);
            diagnostics_["stages"][name]={{"items",stage.items},{"lanes",stage.lanes},{"ms",stage.elapsedMs}};
        }
        const auto state=scene_->snapshot();
        if(state->contentRevision!=previousContent)
            lastTopology_={{"tick",state->tick},{"content_revision",state->contentRevision},
                {"complete_world_step",ms(begin,finished)},{"scene_advance",ms(physicsBegin,advanced)},
                {"scene_publication",ms(advanced,published)},{"carve",advance.damageCarveMs},{"volume",advance.damageVolumeMs},
                {"surface",advance.topologyRefreshMs},{"collision",advance.collisionRefreshMs},
                {"terrain_mesh",advance.terrainMeshMs},{"terrain_mesh_stitch",advance.terrainMeshStitchMs},
                {"terrain_mesh_rebuilt",advance.terrainMeshRebuilt},{"terrain_mesh_reused",advance.terrainMeshReused},
                {"terrain_bvh",advance.terrainBvhMs},{"terrain_bvh_rebuilt",advance.terrainBvhRebuilt},
                {"terrain_bvh_reused",advance.terrainBvhReused}};
        if(!lastTopology_.is_null())diagnostics_["topology_timings_ms"]=lastTopology_;
    } catch(const std::exception& error){std::lock_guard lock(publicationMutex_);error_=error.what();}
    });
}
FlightControlResult VoxelEquipmentSource::applyPresentation(const FlightControlCommand& command) {
    auto result=flightResult(command,"rejected","presentation_unavailable","No presentation controller for this platform");
    const auto state=scene_->snapshot();
    result.sim_time=state->timeSeconds();
    auto it=presentation_.find(command.platform_id);
    if(!command.presentation_pose||it==presentation_.end())return result;
    const auto& platform=*std::find_if(equipment_config_.platforms.begin(),equipment_config_.platforms.end(),
        [&](const auto& p){return p.id==command.platform_id;});
    auto& visual=it->second;
    const auto object=state->objects.find(platform.object);
    if(object==state->objects.end()||object->second.volume!=visual.initialVolume)return result;
    const auto now=std::chrono::steady_clock::now();
    if(now<visual.lease&&visual.owner!=command.client_id) {
        result.code="presentation_busy";
        result.message="Another console is adjusting the display pose";
        return result;
    }
    visual.pose=*command.presentation_pose;
    visual.owner=command.client_id;
    visual.lastRequest=command.request_id;
    visual.lease=now+std::chrono::milliseconds(1500);
    result.stage="applied";
    result.code="presentation_applied";
    result.message="Display pose recorded at the current scene tick";
    result.revision=++visual.revision;
    return result;
}
void VoxelEquipmentSource::servicePresentationCommands() {
    if(!hasPresentationControls())return;
    auto& net=BrokerNet::instance();
    std::vector<FlightControlCommand> commands;
    FlightControlCommand command;
    for(int count=0;count<32&&net.pollFlightControl(&command);++count)commands.push_back(std::move(command));
    if(commands.empty())return;
    onOwner([&]{
        for(const auto& pending:commands) {
            const auto result=applyPresentation(pending);
            if(result.stage=="applied")publishState();
            net.completeFlightControl(result);
        }
    });
}

void VoxelEquipmentSource::applyWeather(const earth::SceneWeather& weather,uint64_t revision,const json& origin) {
    // Serialize with physics on the owner thread. Do not stop the timing bus,
    // advance time, or rebuild geometry to publish a weather-only change.
    onOwner([&]{
        const auto paused=scene_->paused();
        scene_->setPaused(true);
        try {
            json change={{"kind","environment"},{"weather",weather.encode()}};
            if(!origin.empty())change["utc_origin"]=origin;
            scene_->edit(json::array({change}),revision);
        } catch(...) {scene_->setPaused(paused);throw;}
        scene_->setPaused(paused);
        publishState();
    });
}

void VoxelEquipmentSource::setRadioValidationMode(const std::string& mode) {
    onOwner([&]{
        if (!radioValidation_) throw std::invalid_argument("当前会话没有传播校验链路");
        radioValidation_->select(mode);
        publishState();
    });
}

void VoxelEquipmentSource::deferEarthContextToHost() {
    std::lock_guard lock(publicationMutex_);
    deferEarth_=true;
}

json VoxelEquipmentSource::hostEarthContext() const {
    std::lock_guard lock(publicationMutex_);
    return hostEarth_.value();
}

void VoxelEquipmentSource::publishState() {
    const auto state=scene_->snapshot();
    if(archivedContent_!=state->contentRevision&&liveArchive_) {
        archivePath_=liveArchive_->publish(state);
        archivedContent_=state->contentRevision;
    } else if(archivedContent_!=state->contentRevision) {
        const auto path=fs::path(archiveDirectory_)/("geometry_"+std::to_string(state->contentRevision)+".json");
        const auto pending=path.string()+".pending";
        try {
            std::ofstream output(pending,std::ios::binary);
            if(!output)throw std::runtime_error("cannot create scene publication");
            output<<scene_->checkpoint()<<'\n';output.close();
            if(!output)throw std::runtime_error("cannot complete scene publication");
            if(fs::file_size(pending)>256ULL*1024*1024)throw std::runtime_error("published geometry exceeds 256 MiB");
            fs::rename(pending,path);
        } catch(...) {
            std::error_code error;fs::remove(pending,error);throw;
        }
        const auto bytes=fs::file_size(path);
        archivePath_=path.string();archivedContent_=state->contentRevision;
        archivedState_=state;archivedPaused_=scene_->paused();
        archives_.push_back({archivePath_,bytes});archiveBytes_+=bytes;
        // Bounded local geometry cache. A lagging reader whose old archive was
        // reclaimed must use the newest descriptor rather than mismatched data.
        while(archives_.size()>8||archiveBytes_>512ULL*1024*1024){fs::remove(archives_.front().first);archiveBytes_-=archives_.front().second;archives_.pop_front();}
    }
    const auto descriptor=voxelSceneDescriptor(state,archivePath_);
    const auto& a=state->anchor;const auto& u=state->utcOrigin;
    std::ostringstream epoch;epoch<<std::setfill('0')<<std::setw(4)<<u.at("year").get<int>()<<'-'<<std::setw(2)<<u.at("month").get<int>()<<'-'<<std::setw(2)<<u.at("day").get<int>()<<"T00:00:00Z";
    // hours_utc is kept explicitly; no truncation to integer hours or silently
    // assigning a saved nonzero scene time a new epoch.
    const double hours=u.at("hours_utc").get<double>();const auto seconds=std::llround(hours*3600);
    epoch.str("");epoch.clear();epoch<<std::setfill('0')<<std::setw(4)<<u.at("year").get<int>()<<'-'<<std::setw(2)<<u.at("month").get<int>()<<'-'<<std::setw(2)<<u.at("day").get<int>()<<'T'<<std::setw(2)<<seconds/3600<<':'<<std::setw(2)<<(seconds/60)%60<<':'<<std::setw(2)<<seconds%60<<'Z';
    auto atmosphere=project_.document.value("sky",json::object());atmosphere["cloud_cover"]=0;atmosphere["wind_speed"]=0;atmosphere["visibility"]=equipment_config_.visibilityM;
    json context={{"geo_anchor",{{"lat",a.lat_deg},{"lon",a.lon_deg},{"alt",a.alt_m},{"heading_deg",a.heading_deg}}},{"earth",{{"map",project_.mapPath}}},{"simulation",{{"epoch_utc",epoch.str()}}},{"atmosphere",atmosphere},{"source_scenario",project_.path},{"voxel_scene",descriptor}};
    context["utc_origin"]=u;
    context["clouds"]=project_.document.value("clouds",json::object());
    if(project_.document.contains("camera"))context["voxel_camera"]=project_.document.at("camera");
    if(project_.packageManifest.contains("terrain_pages"))context["terrain_display_paging"]=true;
    auto telemetry=earth::voxelEquipmentPlatformTelemetry(equipment_config_,state);
    for(auto& platform:telemetry) {
        const auto id=platform.at("platform_id").get<uint32_t>();
        if(drive_.contains(std::to_string(id))){
            const auto& channel=drive_.at(std::to_string(id));
            platform["flight_control"]={{"available",true},{"mode","manual_model"},{"actual",channel.at("actual")},
                {"command_tick",channel.at("tick")},{"input",channel.at("input")},{"dynamics",channel.at("dynamics")}};
            if(channel.contains("sample_tick"))platform["flight_control"]["sample_tick"]=channel.at("sample_tick");
        }
        auto it=presentation_.find(id);
        if(it==presentation_.end())continue;
        auto& visual=it->second;
        const auto& object=state->objects.at(platform.at("scene_object").get<std::string>());
        if(object.volume!=visual.initialVolume)continue;
        const auto matrix=object.pose(state->tick,state->fixedStep);
        const auto pos=matrix*glm::dvec3{};
        const auto axis=matrix*glm::dvec4(0.,0.,1.,0.);
        const auto delta=pos-visual.position;
        if(state->tick>visual.tick)
            visual.travel+=glm::dot(delta,glm::dvec3(axis.x,axis.y,axis.z));
        visual.tick=state->tick;
        visual.position=pos;
        const auto& spec=*std::find_if(equipment_config_.platforms.begin(),equipment_config_.platforms.end(),
            [&](const auto& p){return p.id==id;});
        platform["presentation"]={{"model","m1a2"},{"rig",spec.displayRig},{"tick",state->tick},
            {"content_revision",state->contentRevision},{"revision",visual.revision},{"last_request_id",visual.lastRequest},
            {"yaw_deg",visual.pose.yawDeg},{"pitch_deg",visual.pose.pitchDeg},{"travel_m",visual.travel}};
    }
    for(const auto& spec:equipment_config_.equipment) {
        bool found=false;for(const auto& p:telemetry)found|=p.at("platform_id")==spec.equipment.platform_id;
        if(!found)telemetry.push_back({{"platform_id",spec.equipment.platform_id},{"name",spec.equipment.platform_name},{"kind",spec.equipment.platform_kind},{"position",{spec.aperture.position.x,spec.aperture.position.y,spec.aperture.position.z}},{"sim_time",state->timeSeconds()},{"flight_control",{{"available",false},{"reason","sensor site has no flight controller"}}}});
    }
    auto equipmentState=earth::voxelEquipmentStateTelemetry(equipment_config_,*state);
    auto presentation=earth::scenePresentation(equipment_config_,*state,equipmentState,snapshot().get());
    if (radioValidation_) presentation["radio_validation"]=radioValidation_->sample(*state);
    if(const auto acousticTopic=project_.document.find("acoustics");acousticTopic!=project_.document.end()){
        earth::appendAcousticSources(*acousticTopic,*state,presentation);
        if(!acoustics_)acoustics_=std::make_unique<AcousticPublication>();
        acoustics_->model.ingest(*state,presentation);
        const double now=state->timeSeconds();
        if(acoustics_->last<0.||now-acoustics_->last>=.2-1e-9){
            acoustics_->last=now;
            acoustics_->readings=json::array();
            for(const auto& probe:presentation.at("acoustic_probes")){
                const auto p=vector(probe.at("position_m"));
                const auto resolved=acoustics_->model.listen(*state,p);
                auto reading=resolved.encode();
                reading.erase("paths");
                auto& meter=acoustics_->meters[probe.at("id").get<std::string>()];
                meter.observe(now,resolved);
                reading.update(meter.encode());
                reading["id"]=probe.at("id");reading["tick"]=state->tick;reading["sample_s"]=now;
                acoustics_->readings.push_back(std::move(reading));
            }
        }
        presentation["acoustic_readings"]=acoustics_->readings;
    }
    const auto previous=world_->read();
    const json emptyPresentation;
    earth::retainSceneSoundEvents(presentation,previous?previous->frame->presentation:emptyPresentation,*state);
    for(auto& row:telemetry)
        for(const auto& status:presentation.at("platforms"))
            if(row.at("platform_id")==status.at("id"))row["model_state"]=status.at("state");
    auto visualList=json::array();
    for(const auto& sample:telemetry)if(sample.contains("presentation"))visualList.push_back(sample);
    if(!visualList.empty())context["voxel_scene"]["presentation"]=std::move(visualList);
    auto equipment=buildEquipmentVisuals(*state);
    if(!equipment.at("items").empty())context["voxel_scene"]["equipment_visuals"]=equipment;
    context["voxel_scene"]["equipment_states"]=std::move(equipmentState);
    context["voxel_scene"]["scene_presentation"]=presentation;
    if(!equipment_config_.connections.empty()) {
        const auto history=scene_->history();
        auto messages=json::array();
        for(auto it=history.rbegin();it!=history.rend();++it) {
            if((*it)->tick>=state->tick)continue;
            messages=earth::voxelModelStateMessages(equipment_config_,**it,*state);
            break;
        }
        context["voxel_scene"]["model_state_messages"]=std::move(messages);
    }
    BrokerNet::instance().setPlatformTelemetry(telemetry.dump());
    std::lock_guard lock(publicationMutex_);
    if(!deferEarth_)BrokerNet::instance().setEarthContext(context.dump());
    // The bus can be embedded without a network role. Preserve the exact
    // descriptor directly instead of fetching it back from a heartbeat.
    hostEarth_=std::move(context);
    world_->publish(state,std::move(telemetry),std::move(presentation),std::move(equipment));
}
bool VoxelEquipmentSource::hasDataDemand() const {
    const auto demanded=[](uint32_t id){
        const auto e=EquipmentRegistry::instance().findById(id);
        return e&&e->powered&&SimDataBroker::instance().isSubscribed(id);
    };
    return std::any_of(equipment_config_.equipment.begin(),equipment_config_.equipment.end(),
               [&](const auto& spec){return demanded(spec.sensor.id);})||
           std::any_of(equipment_config_.sounders.begin(),equipment_config_.sounders.end(),
               [&](const auto& sounder){return demanded(sounder.equipment.equipment_id);});
}
void VoxelEquipmentSource::controlMeasurement(uint32_t id,const std::string& action,const std::string& consumer) {
    onOwner([&]{
        if(registeredSounders_.count(id)){
            if(action=="acquisition"&&(consumer=="single"||consumer=="standby"||consumer=="continuous")){
                sonarModes_[id]=consumer;
                return;
            }
            if(action=="auto")return;
            throw std::invalid_argument("unsupported depth sounder policy");
        }
        if(!measurement_process_)throw std::invalid_argument("no measurement workers");
        measurement_process_->control(id,action,consumer);
    });
}
bool VoxelEquipmentSource::pollMeasurements() {
    bool available = true;
    onOwner([&]{ if (measurement_process_) available = measurement_process_->poll(); });
    return available;
}
void VoxelEquipmentSource::flushMeasurements() {
    onOwner([&]{ if (measurement_process_) measurement_process_->flush(); });
}
json VoxelEquipmentSource::takeMeasurementTimings() {
    auto samples = json::array();
    onOwner([&]{ if (measurement_process_) samples = measurement_process_->takeTimings(); });
    return samples;
}
void VoxelEquipmentSource::idleMeasurements() {
    onOwner([this]{
        if (!measurement_process_) return;
        measurement_process_->idle(archivePath_);
        refreshEquipmentVisuals();
        const auto state = measurement_process_->diagnostics();
        std::lock_guard lock(publicationMutex_);
        diagnostics_["sensor_ms"] = state.at("sensor_ms");
        diagnostics_["published"] = state.at("published");
        diagnostics_["rejected_windows"] = state.at("rejected_windows");
        diagnostics_["gpu_pool"] = state;
    });
}
bool VoxelEquipmentSource::isHealthy() const {std::lock_guard lock(publicationMutex_);return error_.empty();}
nlohmann::json VoxelEquipmentSource::diagnostics() const {std::lock_guard lock(publicationMutex_);auto out=diagnostics_.is_object()?diagnostics_:json::object();out["error"]=error_;return out;}
earth::VoxelSceneSnapshotPtr VoxelEquipmentSource::snapshot() const {std::lock_guard lock(publicationMutex_);auto p=world_->read();return p?p->frame->scene:nullptr;}
nlohmann::json VoxelEquipmentSource::platforms() const {std::lock_guard lock(publicationMutex_);auto p=world_->read();return p?p->frame->platforms:json::array();}
nlohmann::json VoxelEquipmentSource::buildEquipmentVisuals(const earth::VoxelSceneSnapshot& state) const {
    return earth::voxelEquipmentVisualTelemetry(equipment_config_,state,true,[this](double seconds){
        try {return scene_->sample(seconds);}
        catch (const std::out_of_range&) {return earth::VoxelSceneSnapshotPtr{};}
    });
}
void VoxelEquipmentSource::refreshEquipmentVisuals() {
    // Pending measurements and lease changes may arrive while the physics tick is paused.
    if (std::none_of(equipment_config_.equipment.begin(),equipment_config_.equipment.end(),[](const auto& spec){
        return spec.sensor.radar && spec.sensor.radar->terrain_footprint;
    })) return;
    const auto state=snapshot();
    if (!state) return;
    auto next=buildEquipmentVisuals(*state);
    std::lock_guard lock(publicationMutex_);
    const auto current=world_->read();
    if(!current||current->frame->scene!=state||current->equipment==next)return;
    if(hostEarth_) {
        auto& scene=hostEarth_->at("voxel_scene");
        if(next.at("items").empty())scene.erase("equipment_visuals");
        else scene["equipment_visuals"]=next;
        if(!deferEarth_)BrokerNet::instance().setEarthContext(hostEarth_->dump());
    }
    world_->refresh(state,std::move(next));
}
nlohmann::json VoxelEquipmentSource::equipmentVisuals(const earth::VoxelSceneSnapshot& state) const {
    {
        std::lock_guard lock(publicationMutex_);
        if(auto p=world_->read();p&&p->frame->scene.get()==&state)return p->equipment;
    }
    return earth::voxelEquipmentVisualTelemetry(equipment_config_,state,true);
}
nlohmann::json VoxelEquipmentSource::presentationState(const earth::VoxelSceneSnapshot& state) const {
    std::lock_guard lock(publicationMutex_);
    auto p=world_->read();
    if(!p||p->frame->scene.get()!=&state)return nullptr;
    return p->frame->presentation;
}
void VoxelEquipmentSource::saveRecovery(const std::string& path) {
    onOwner([&]{
        if(!scene_||!isHealthy())throw std::runtime_error("cannot checkpoint an unhealthy source");
        // This source owns event scheduling. Once a revision is published,
        // another owner operation that changes the checkpoint swaps the scene snapshot.
        if(!liveArchive_&&archivedState_.lock()==scene_->snapshot()&&archivedPaused_==scene_->paused()) {
            const auto destination=fs::absolute(path);
            const auto temporary=destination.string()+".link-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
            std::error_code error;
            if(fs::equivalent(archivePath_,destination,error))return;
            error.clear();
            fs::create_hard_link(archivePath_,temporary,error);
            if(!error) {
                fs::rename(temporary,destination,error);
                if(!error)return;
                fs::remove(temporary,error);
            }
        }
        scene_->saveCheckpoint(path);
    });
}

AsyncVoxelSceneReadView::AsyncVoxelSceneReadView():worker_([this]{
    VoxelSceneReadView view;
    for(;;){json descriptor;{std::unique_lock lock(mutex_);wake_.wait(lock,[this]{return stop_||!pending_.is_null();});if(stop_)return;descriptor=std::move(pending_);pending_=nullptr;}
        try{auto result=view.update(descriptor);std::lock_guard lock(mutex_);
            // An obsolete generation may finish decoding after a restart.
            if(requested_.value("checkpoint_file",std::string())==descriptor.value("checkpoint_file",std::string())){result_=std::move(result);resultPresentation_=descriptor.value("presentation",json::array());resultEquipmentVisuals_=descriptor.value("equipment_visuals",json::object());error_.clear();}
        }catch(const std::exception& e){std::lock_guard lock(mutex_);if(requested_==descriptor)error_=e.what();}
    }
}){}
AsyncVoxelSceneReadView::~AsyncVoxelSceneReadView(){{std::lock_guard lock(mutex_);stop_=true;}wake_.notify_one();worker_.join();}
void AsyncVoxelSceneReadView::submit(const json& descriptor){std::lock_guard lock(mutex_);if(requested_==descriptor&&error_.empty())return;if(requested_.value("checkpoint_file",std::string())!=descriptor.value("checkpoint_file",std::string()))result_.reset();requested_=descriptor;pending_=descriptor;error_.clear();wake_.notify_one();}
earth::VoxelSceneSnapshotPtr AsyncVoxelSceneReadView::take(json* presentation,json* equipmentVisuals){
    std::lock_guard lock(mutex_);
    if(presentation&&result_)*presentation=std::move(resultPresentation_);
    if(equipmentVisuals&&result_)*equipmentVisuals=std::move(resultEquipmentVisuals_);
    return std::exchange(result_,{});
}
std::string AsyncVoxelSceneReadView::error() const {std::lock_guard lock(mutex_);return error_;}

earth::VoxelSceneSnapshotPtr VoxelSceneReadView::update(const json& descriptor) {
    const auto path=descriptor.at("checkpoint_file").get<std::string>();const auto content=descriptor.at("content_revision").get<uint64_t>();
    auto geometry=geometry_;
    if(path!=archivePath_||!geometry||geometry->contentRevision!=content) {
        const auto document=read(path,256ULL*1024*1024);
        if(document.at("format")==earth::VoxelLiveArchiveReader::format)
            geometry=projection_?projection_(liveArchive_,document,path,geometry):
                                 liveArchive_.read(document,path,geometry);
        else geometry=earth::VoxelScene::load(document,path)->snapshot();
        if(geometry->contentRevision!=content)throw std::invalid_argument("published voxel geometry revision mismatch");
        // Cloud pages have a much shorter lifetime than a large cold geometry
        // decode. Cache the validated immutable base even if that frame expires.
        // Only return a frame after its cloud, poses and revisions all match.
        archivePath_=path;
        geometry_=geometry;
    }
    auto state=std::make_shared<earth::VoxelSceneSnapshot>(*geometry);
    // Preserve the source manifest across local live-archive rebases. A
    // checkpoint in the worker cache is not the source scene directory.
    if(auto it=descriptor.find("world_assets");it!=descriptor.end()) {
        const fs::path manifest=it->get<std::string>();
        if(!manifest.is_absolute())throw std::invalid_argument("expected a local world asset path");
        if(!state->visualAssets||state->visualAssets->manifest!=manifest) {
            auto bound=std::make_shared<earth::VoxelSceneSnapshot>(*geometry);
            bound->visualAssets=world::WorldAssets::resolve({},manifest);
            state->visualAssets=bound->visualAssets;
            geometry=std::move(bound);
        }
    }
    state->tick=descriptor.at("tick").get<uint64_t>();state->revision=descriptor.at("revision").get<uint64_t>();
    if(!content||content>1000000000000ULL||state->tick>1000000000000ULL||state->revision>1000000000000ULL||state->revision<content||descriptor.at("fixed_step_seconds").get<double>()!=state->fixedStep)throw std::invalid_argument("invalid published voxel time/revision");
    if(descriptor.contains("utc_origin"))state->utcOrigin=descriptor.at("utc_origin");
    if(descriptor.contains("weather"))state->weather=earth::SceneWeather::load(descriptor.at("weather"));
    const auto audio=descriptor.find("scene_presentation");
    if(audio!=descriptor.end()&&audio->is_object()&&audio->contains("version")&&audio->at("version")==1&&
       audio->contains("tick")&&audio->at("tick")==state->tick&&audio->contains("revision")&&audio->at("revision")==state->revision)
        state->scenePresentation=*audio;
    if(auto it=descriptor.find("local_cloud");it!=descriptor.end()) {
        const auto& pub=*it;
        const auto revision=std::stoull(pub.at("revision").get<std::string>());
        const auto tick=std::stoull(pub.at("field_tick").get<std::string>());
        if(tick>state->tick)throw std::invalid_argument("cloud publication is ahead of scene");
        const auto origin=pub.at("origin_east_up_north_m").get<std::array<float,3>>();
        const auto wind=pub.value("wind_travel_east_north_m",std::array<double,2>{});
        const bool sameField=cloud_&&cloud_->generation==pub.at("generation")&&cloud_->revision==revision&&
            cloud_->sha256==pub.at("sha256")&&cloud_->fieldTick==tick&&cloud_->size==pub.at("shape_xyz").get<std::array<uint32_t,3>>()&&
            cloud_->cellMetres==pub.at("voxel_m").get<float>()&&pub.at("bytes")==cloud_->liquidKgM3.size()*16&&
            pub.at("format")=="rgba32f-le-x-fastest";
        if(sameField&&(cloud_->origin!=origin||cloud_->windTravel!=wind)){
            // A weather override can move a verified volume without updating
            // its density page. Older snapshots must retain the old transform.
            auto moved=std::make_shared<render::PublishedCloudVolume>(*cloud_);
            for(size_t axis=0;axis<3;++axis){
                if(!std::isfinite(origin[axis]))throw std::invalid_argument("invalid cloud origin");
                const float shift=origin[axis]-cloud_->origin[axis];
                moved->liquidMin[axis]+=shift;
                moved->liquidMax[axis]+=shift;
            }
            if(!std::isfinite(wind[0])||!std::isfinite(wind[1]))throw std::invalid_argument("invalid cloud wind travel");
            moved->windTravel=wind;
            moved->origin=origin;
            cloud_=std::move(moved);
        } else if(!sameField) {
            auto field=std::make_shared<render::PublishedCloudVolume>();
            field->generation=pub.at("generation");field->sha256=pub.at("sha256");
            field->revision=revision;field->fieldTick=tick;
            field->size=pub.at("shape_xyz").get<std::array<uint32_t,3>>();
            field->origin=pub.at("origin_east_up_north_m").get<std::array<float,3>>();
            field->cellMetres=pub.at("voxel_m");
            field->windTravel=pub.value("wind_travel_east_north_m",std::array<double,2>{});
            if(!std::isfinite(field->windTravel[0])||!std::isfinite(field->windTravel[1]))
                throw std::invalid_argument("invalid cloud wind travel");
            size_t count=1;
            for(auto n:field->size) {
                if(n==0||n>1024)throw std::invalid_argument("invalid cloud extent");
                count*=n;
            }
            if(count>8*1024*1024||pub.at("bytes")!=count*16||
               pub.at("format")!="rgba32f-le-x-fastest"||!std::isfinite(field->cellMetres)||field->cellMetres<=0||
               !std::all_of(field->origin.begin(),field->origin.end(),[](float v){return std::isfinite(v);}))
                throw std::invalid_argument("invalid cloud volume layout");
            std::vector<uint8_t> bytes(count*16);
            std::ifstream in(pub.at("file").get<std::string>(),std::ios::binary);
            if(!in.read(reinterpret_cast<char*>(bytes.data()),bytes.size())||
                earth::VoxelScenePackage::sha256(bytes)!=field->sha256)
                throw std::runtime_error("cloud field unavailable or changed before scene delivery");
            field->liquidKgM3.resize(count);
            const auto dims=field->size;
            auto lo=dims;
            std::array<uint32_t,3> hi{};
            size_t index=0;
            // Even a diagonal ray through omitted liquid loses at most 1e-6 in optical depth.
            const double diagonal=field->cellMetres*std::hypot(double(dims[0]),double(dims[1]),double(dims[2]));
            const double negligible=1.e-6/(150.*diagonal);
            for(uint32_t z=0;z<dims[2];++z)for(uint32_t y=0;y<dims[1];++y)
                for(uint32_t x=0;x<dims[0];++x,++index) {
                    auto& liquid=field->liquidKgM3[index];
                    std::memcpy(&liquid,bytes.data()+16*index+4,4);
                    if(!std::isfinite(liquid)||liquid<0.f)throw std::invalid_argument("invalid published liquid density");
                    if(liquid<=negligible)continue;
                    lo={std::min(lo[0],x),std::min(lo[1],y),std::min(lo[2],z)};
                    hi={std::max(hi[0],x),std::max(hi[1],y),std::max(hi[2],z)};
                }
            if(lo[0]<dims[0])for(size_t axis=0;axis<3;++axis) {
                // Trilinear interpolation reaches half a cell beyond the first and last occupied cells.
                field->liquidMin[axis]=field->origin[axis]+field->cellMetres*std::max(0.f,float(lo[axis])-.5f);
                field->liquidMax[axis]=field->origin[axis]+field->cellMetres*std::min(float(dims[axis]),float(hi[axis])+1.5f);
            }
            cloud_=std::move(field);
        }
        state->publishedCloud=cloud_;
    } else cloud_.reset();
    const auto& poses=descriptor.at("objects");if(!poses.is_object()||poses.size()!=state->objects.size())throw std::invalid_argument("published voxel object set differs from geometry");
    const bool translations=descriptor.value("static_translations",0)==1;
    for(auto& [id,object]:state->objects) {
        const auto& value=poses.at(id);
        if(translations&&value.is_array()&&object.body.motion=="static"&&
           (object.role=="terrain"||object.role=="structure")){
            object.basePose=earth::spatial::translation(vector(value));
            object.motionOriginTick=state->tick;
            object.velocity=object.angularVelocity=glm::dvec3(0.);
            continue;
        }
        const auto& m=value.at("pose");if(!m.is_array()||m.size()!=16)throw std::invalid_argument("invalid published voxel pose");
        for(int c=0;c<4;++c)for(int r=0;r<4;++r){double v=m[4*c+r].get<double>();if(!std::isfinite(v))throw std::invalid_argument("nonfinite published voxel pose");object.basePose[c][r]=v;}
        object.motionOriginTick=state->tick;object.velocity=vector(value.at("velocity"));object.angularVelocity=vector(value.at("angular_velocity"));
    }
    archivePath_=path;geometry_=std::move(geometry);return state;
}
}
