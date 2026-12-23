#include <CatalogAdditions.h>
#include "ViewportPeer.h"
#include <vsgraysim/engine/VideoInterop.h>
#include <vsgraysim/engine/GpuViewGroup.h>
#include <vsgraysim/engine/Project.h>
#include "WebWorkspace.h"
#include "ModelLibrary.h"
#include <Deployment.h>
#include <simcore/NativeGeodesy.h>
#include <vsgraysim/model_sdk/ModelExperiment.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <vsgraysim/process/Mailbox.h>
#include <QSocketNotifier>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <deque>
#include <set>

namespace vsgraysim::service {
namespace {
using Json = WebWorkspace::Json;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr qint64 layoutByteLimit = 1024*1024;

Json read(const QString& path, qint64 limit = layoutByteLimit) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > limit) return nullptr;
    const auto bytes = file.readAll();
    return Json::parse(bytes.begin(), bytes.end(), nullptr, false);
}

void saveFile(const QString& path, const Json& json) {
    QSaveFile file(path);
    const auto data = QByteArray::fromStdString(json.dump());
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        throw WorkspaceError{503, "workspace_storage", "工作区写入失败"};
}

Json readStored(const QString& path) {
    if (!QFileInfo::exists(path)) return nullptr;
    auto result = read(path,2*layoutByteLimit);
    if (!result.is_object())
        throw WorkspaceError{503,"workspace_storage","工作区记录无法读取或校验"};
    return result;
}

Json emptyLayout() {
    return {{"revision",uint64_t{0}},{"collaboration_base",uint64_t{0}},
            {"field_versions",Json::object()},{"last_edit",nullptr},
            {"positions",Json::object()},{"model_bindings",Json::object()},{"deployments",Json::array()}};
}

Json overlay(const Json& state) {
    return {{"positions",state.at("positions")},{"model_bindings",state.value("model_bindings",Json::object())},
            {"deployments",state.value("deployments",Json::array())}};
}

Json persistentLayout(const Json& state) {
    auto result = overlay(state);
    result.update({{"revision",state.at("revision")},{"collaboration_base",state.at("collaboration_base")},
                   {"field_versions",state.at("field_versions")},{"last_edit",state.at("last_edit")}});
    return result;
}

Json readonlyLayout(Json layout) {
    layout["editable"] = false;
    for (auto& object : layout.at("objects")) object["editable"] = false;
    return layout;
}

QString historyPath(const QString& head, uint64_t revision) {
    return QDir(head + ".history").filePath(QString::number(qulonglong(revision)) + ".json");
}

std::string digest(const Json& value) {
    return QCryptographicHash::hash(QByteArray::fromStdString(value.dump()),QCryptographicHash::Sha256)
        .toHex().toStdString();
}

std::string fileDigest(const QString& path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        throw WorkspaceError{503,"publication_source","发布基底资源无法读取"};
    return hash.result().toHex().toStdString();
}

Json baseFingerprint(const QString& topic, const QString& root, const Json& authored) {
    const auto source = engine::projects().open(topic.toStdString());
    Json result = {{"topic",fileDigest(topic)},
                   {"earth_map",fileDigest(QString::fromStdString(source.mapPath))},
                   {"equipment",digest(source.equipmentDocument)}};
    if (source.scenePath != source.path)
        result["scene"] = fileDigest(QString::fromStdString(source.scenePath));
    if (!authored.at("deployments").empty()) {
        const auto catalogPath = QDir(root).filePath("config/deployment/catalog.json");
        auto catalog = read(catalogPath);
        if (!catalog.is_object())
            throw WorkspaceError{503,"publication_source","部署目录无法读取"};
        result["deployment_catalog"] = fileDigest(catalogPath);
        bool extended=false;
        for(const auto& obj:authored.at("deployments")){
            extended|=!catalog.at("models").contains(obj.at("model").get<std::string>());
            for(const auto& sensor:obj.value("sensors",Json::array()))
                extended|=!catalog.at("sensors").contains(sensor.at("profile").get<std::string>());
        }
        if(extended){
            result["coastal_additions"]=fileDigest(QDir(root).filePath("config/deployment/coastal-additions.json"));
            scene_deployment::extendCoast(catalog,catalogPath.toStdString());
        }
        auto& assets = result["deployment_assets"] = Json::object();
        for (const auto& action : authored.at("deployments")) {
            const auto model = action.at("model").get<std::string>();
            if (assets.contains(model)) continue;
            const auto path = catalog.at("models").at(model).at("source").at("path").get<std::string>();
            assets[model] = fileDigest(QDir(root).filePath(QString::fromStdString(path)));
        }
    }
    return result;
}

bool validDigest(const std::string& value) {
    return value.size() == 64 && std::all_of(value.begin(),value.end(),[](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

constexpr const char* publicationFormat = "vsgraysim-layout-publication-v1";

Json readPublication(const QString& path,const std::string& id,const std::string& project,const std::string& revision) {
    auto record=readStored(path);
    if (record.is_null()) throw WorkspaceError{404,"publication_not_found","场景发布版本不存在"};
    try {
        const auto& payload=record.at("payload");
        if (record.at("snapshot_id")==id && payload.at("format")==publicationFormat &&
            payload.at("project_id")==project && payload.at("base_revision_id")==revision &&
            record.at("published_at").is_string() && record.at("author").is_string() && digest(payload)==id)
            return record;
    } catch (const Json::exception&) {
        throw WorkspaceError{503,"publication_integrity","场景发布快照校验失败"};
    }
    throw WorkspaceError{503,"publication_integrity","场景发布快照校验失败"};
}

Json publicPublication(const Json& record) {
    const auto& payload=record.at("payload");
    return {{"snapshot_id",record.at("snapshot_id")},{"project_id",payload.at("project_id")},
            {"base_revision_id",payload.at("base_revision_id")},{"layout_revision",payload.at("layout").at("revision")},
            {"published_at",record.at("published_at")},{"author",record.at("author")},
            {"base_fingerprint",payload.at("base_fingerprint")}};
}

std::set<std::string> changedFields(const Json& current,const Json& restored) {
    std::set<std::string> fields;
    const auto compare = [&](const Json& a,const Json& b,const auto& mark) {
        for (const auto& [id,value] : a.items())
            if (!b.contains(id) || b.at(id)!=value) mark(id);
        for (const auto& [id,value] : b.items())
            if (!a.contains(id)) mark(id);
    };
    compare(current.at("positions"),restored.at("positions"),
            [&](const std::string& id){fields.insert("placement/"+id+"/position");});
    compare(current.at("model_bindings"),restored.at("model_bindings"),
            [&](const std::string& id){fields.insert("materials/"+id);});
    const auto byId=[](const Json& actions) {
        auto result=Json::object();
        for (const auto& action:actions) result[action.at("id").get<std::string>()]=action;
        return result;
    };
    compare(byId(current.at("deployments")),byId(restored.at("deployments")),[&](const std::string& id) {
        fields.insert("placement/"+id+"/definition");
        fields.insert("placement/"+id+"/position");
    });
    return fields;
}

Json validatedCamera(const Json& camera, bool modelView) {
    if (!camera.is_object()) throw WorkspaceError{400, "invalid_camera", "无效的视口相机"};
    const auto mode = camera.value("preset", "tb");
    const double yaw = camera.value("yaw_deg", 0.);
    const double pitch = camera.value("pitch_deg", 0.);
    const double zoom = camera.value("zoom", 1.);
    const double panX = camera.value("pan_x", 0.), panY = camera.value("pan_y", 0.);
    const bool workspace = mode == "workspace";
    if ((!workspace && mode != "tb" && mode != "area" && mode != "scene" && mode != "globe") || !std::isfinite(yaw) ||
        std::abs(yaw) > 360 || !std::isfinite(pitch) || std::abs(pitch) > 89 ||
        !std::isfinite(zoom) || zoom < ((workspace || (mode == "scene" && camera.contains("focus_m"))) ? .004 : .25) || zoom > (workspace ? 1600 : 4) ||
        !std::isfinite(panX) || !std::isfinite(panY) || std::abs(panX) > 4 || std::abs(panY) > 4)
        throw WorkspaceError{400, "invalid_camera", "视口相机参数超出范围"};
    Json result = {{"preset", mode == "area" ? "tb" : mode}, {"yaw_deg", yaw}, {"pitch_deg", pitch},
                   {"zoom", zoom}, {"pan_x", panX}, {"pan_y", panY}};
    if (camera.contains("input_revision")) {
        const auto& revision = camera.at("input_revision");
        if (!revision.is_number_unsigned() || revision.get<uint64_t>() > 9007199254740991ULL)
            throw WorkspaceError{400,"invalid_camera","无效的相机输入版本"};
        result["input_revision"] = revision;
    }
    if(camera.contains("lighting_visible")) {
        if(!camera.at("lighting_visible").is_boolean())
            throw WorkspaceError{400,"invalid_camera","无效的视口可见性"};
        result["lighting_visible"]=camera.at("lighting_visible");
    }
    if(camera.contains("lighting_priority")) {
        const auto& priority=camera.at("lighting_priority");
        if(!priority.is_number_unsigned()||priority.get<uint64_t>()>2)
            throw WorkspaceError{400,"invalid_camera","无效的视口刷新优先级"};
        result["lighting_priority"]=priority;
    }
    if(!modelView&&camera.contains("scene_overlays")) {
        const auto& overlays=camera.at("scene_overlays");
        if(!overlays.is_object()||overlays.size()>3||
           std::any_of(overlays.begin(),overlays.end(),[](const auto& mode){return !mode.is_boolean();})||
           (overlays.size()!=size_t(overlays.contains("reference_grid"))+size_t(overlays.contains("pose_tracks"))+
                size_t(overlays.contains("observed_tracks"))))
            throw WorkspaceError{400,"invalid_scene_overlays","场景叠层开关无效"};
        result["scene_overlays"]=overlays;
    }
    if(!modelView&&camera.contains("section")) {
        const auto& section=camera.at("section");
        if(!section.is_object()||!section.contains("axis")||!section.at("axis").is_number_unsigned()||
           section.at("axis").get<uint64_t>()>2||!section.contains("position")||!section.at("position").is_number()||
           !std::isfinite(section.at("position").get<double>())||section.at("position").get<double>()<0.||
           section.at("position").get<double>()>1.||!section.contains("reverse")||!section.at("reverse").is_boolean()||
           !section.contains("object")||!section.at("object").is_string()||
           section.at("object").get_ref<const std::string&>().size()>128)
            throw WorkspaceError{400,"invalid_voxel_section","体素剖切参数无效"};
        result["section"]={{"axis",section.at("axis")},{"position",section.at("position")},
            {"reverse",section.at("reverse")},{"object",section.at("object")}};
    }
    if(!modelView&&camera.contains("section_pick")) {
        const auto& pick=camera.at("section_pick");
        const auto counter=[&](const char* key) {
            return pick.contains(key)&&pick.at(key).is_number_unsigned()&&
                pick.at(key).get<uint64_t>()<=9007199254740991ULL;
        };
        const auto fraction=[&](const char* key) {
            return pick.contains(key)&&pick.at(key).is_number()&&std::isfinite(pick.at(key).get<double>())&&
                pick.at(key).get<double>()>=0.&&pick.at(key).get<double>()<=1.;
        };
        if(!pick.is_object()||!counter("seq")||!counter("frame_serial")||!fraction("x")||!fraction("y"))
            throw WorkspaceError{400,"invalid_voxel_section_pick","体素剖切拾取位置或帧号无效"};
        result["section_pick"]={{"seq",pick.at("seq")},{"frame_serial",pick.at("frame_serial")},
            {"x",pick.at("x")},{"y",pick.at("y")}};
    }
    if (modelView && camera.contains("model_rotation_deg")) {
        const auto& angle = camera.at("model_rotation_deg");
        if (!angle.is_array() || angle.size()!=3 || !std::all_of(angle.begin(),angle.end(),[](const Json& component) {
            return component.is_number() && std::abs(component.get<double>()) <= 180.;
        })) throw WorkspaceError{400,"invalid_model_pose","模型姿态须为 −180° 至 180° 的三个角度"};
        result["model_rotation_deg"] = angle;
    }
    if (modelView && camera.contains("radar_rays")) {
        if (!camera.at("radar_rays").is_boolean())
            throw WorkspaceError{400,"invalid_model_overlay","雷达射线开关无效"};
        result["radar_rays"] = camera.at("radar_rays");
    }
    if (modelView && camera.contains("model_experiment")) {
        const auto experiment=model_sdk::validateModelExperiment(camera.at("model_experiment"));
        if (!experiment) throw WorkspaceError{400,"invalid_model_experiment","模型实验参数无效"};
        result["model_experiment"]=*experiment;
    }
    if (modelView && camera.contains("pick_cell")) {
        const auto& pick=camera.at("pick_cell");
        if (!pick.is_object() || !pick.contains("seq") || !pick.at("seq").is_number_unsigned() ||
            pick.at("seq").get<uint64_t>()>9007199254740991ULL)
            throw WorkspaceError{400,"invalid_cell_pick","体素拾取序号无效"};
        for (const auto* axis : {"x","y"}) {
            if (!pick.contains(axis) || !pick.at(axis).is_number() || !std::isfinite(pick.at(axis).get<double>()) ||
                pick.at(axis).get<double>()<0. || pick.at(axis).get<double>()>1.)
                throw WorkspaceError{400,"invalid_cell_pick","体素拾取位置超出视口"};
        }
        result["pick_cell"]={{"seq",pick.at("seq")},{"x",pick.at("x")},{"y",pick.at("y")}};
    }
    if ((workspace || mode == "tb" || mode == "scene") && camera.contains("focus_m")) {
        const auto& focus = camera.at("focus_m");
        if (!focus.is_array() || focus.size() != 3 ||
            !std::all_of(focus.begin(),focus.end(),[](const Json& value) {
                return value.is_number() && std::isfinite(value.get<double>()) && std::abs(value.get<double>()) <= 1e6;
            })) throw WorkspaceError{400,"invalid_camera","无效的场景定位坐标"};
        result["focus_m"] = focus;
    }
    return result;
}

Json validatePositions(const Json& items, const Json& positions) {
    if (!positions.is_object() || positions.size() > 96)
        throw WorkspaceError{400, "invalid_layout", "目标坐标必须以对象 ID 为键"};
    for (const auto& [id, triple] : positions.items()) {
        const auto known = std::any_of(items.begin(), items.end(), [&](const Json& item) {
            return item.at("id") == id && item.at("editable") == true;
        });
        if (!known || !triple.is_array() || triple.size() != 3)
            throw WorkspaceError{400, "invalid_layout", "目标不支持位置编辑或坐标不完整"};
        for (const auto& component : triple) {
            if (!component.is_number() || std::abs(component.get<double>()) > 1000000)
                throw WorkspaceError{400, "invalid_layout", "局部坐标必须是有效的米制数值"};
        }
    }
    return positions;
}

void appendDeployedObject(Json& items, const Json& action) {
    items.push_back({{"id",action.at("id")},{"role","target"},{"position_m",action.at("position").at("local_m")},
                     {"editable",!action.contains("route")},{"label",action.value("name",action.at("model").get<std::string>())}});
}

Json localPosition(const Json& position, const Json& anchor) {
    if (position.size() == 1 && position.contains("local_m")) return position.at("local_m");
    if (position.size() == 1 && position.contains("wgs84") && anchor.contains("lat")) {
        const auto& point = position.at("wgs84");
        const simcore::geo::GeoAnchor origin{anchor.at("lat").get<double>(),anchor.at("lon").get<double>(),
            anchor.at("alt").get<double>(),anchor.value("heading_deg",0.)};
        const auto local = simcore::geo::nativegeo::ecefToLocal(origin,simcore::geo::nativegeo::geodeticToECEF(
            point[0].get<double>(),point[1].get<double>(),point[2].get<double>()));
        return Json::array({local.x,local.y,local.z});
    }
    throw WorkspaceError{400,"deployment_position","请输入东、上、南米制坐标，或 WGS84 经纬度与椭球高"};
}

void recordEdit(Json& layout, const Json& expected, const std::set<std::string>& fields, const std::string& author) {
    const auto current = layout.at("revision").get<uint64_t>();
    if (!expected.is_number_unsigned() || expected.get<uint64_t>() > current ||
        expected.get<uint64_t>() < layout.at("collaboration_base").get<uint64_t>())
        throw WorkspaceError{409,"layout_conflict","工程版本不可用，请刷新后重试"};
    const auto base = expected.get<uint64_t>();
    auto& versions = layout.at("field_versions");
    for (const auto& field : fields)
        if (versions.value(field,uint64_t(0)) > base)
            throw WorkspaceError{409,"field_conflict","该对象的同一属性已被其他编辑更新，请重新预检"};
    for (const auto& field : fields) versions[field] = current + 1;
    layout["last_edit"] = {{"author",author},{"base_revision",base},{"revision",current + 1},{"fields",fields},
                           {"edited_at",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString()}};
}
}

namespace {
// One owner for compatible scene publications. Each encoder receives only
// the descriptor pair for its own slot, never another client's inputs.
// Measure only completed frame deliveries. A mirrored pair carries the same
// submission number, although the two encoders can finish out of order.
struct DeliveryWindow {
    struct Sample {Clock::time_point time; double ms; uint64_t sequence;};
    std::deque<Sample> samples;
    int pid=0;
    void record(int process,uint64_t sequence,double ms) {
        if(process!=pid){samples.clear();pid=process;}
        if(sequence){
            // Encoders may finish in either order. A high-water mark alone
            // would discard a late, distinct camera's submission.
            for(auto& item:samples)if(item.sequence==sequence){
                item.ms=std::max(item.ms,ms);
                return;
            }
        }
        samples.push_back({Clock::now(),ms,sequence});
        if(samples.size()>600)samples.pop_front();
    }
    Json describe(const scheduling::Lease& ticket,const char* kind)const {
        Json data={{"pid",ticket.pid},{"kind",kind},{"state",ticket.parked?"parked":ticket.loading?"loading":"ready"},
                   {"cpu_pct",ticket.usage.cpuPercent},{"rss_mib",ticket.usage.rss/1048576},{"unit","frame"}};
        if(ticket.gpuBytes)data["gpu_mib"]=*ticket.gpuBytes/1048576;
        if(ticket.pid!=pid||samples.empty())return data;
        const auto cutoff=Clock::now()-2s;
        std::vector<double> times;
        size_t count=0;
        for(auto& sample:samples){
            times.push_back(sample.ms);
            if(sample.time>=cutoff)++count;
        }
        const auto i=(times.size()-1)*95/100;
        std::nth_element(times.begin(),times.begin()+i,times.end());
        data["p95_ms"]=times[i];
        data["rate"]=count/2.;
        return data;
    }
};
struct GpuGroup {
    DeliveryWindow deliveries;
    struct Channel {
        process::Mailbox requests{engine::stream::maxViewRequest};
        process::Mailbox pixels{engine::stream::rawCapacity};
        engine::stream::VideoLink video;
        bool used=false;
        std::function<void()> onRestart;
    };
    std::array<Channel,engine::stream::groupSlots> slots;
    process::Mailbox heartbeat{1024};
    scheduling::Ticket ticket;
    process::ProcessPool::Worker worker;
    std::unique_ptr<QSocketNotifier> notify;
    std::string key;
    GpuGroup(std::string identity,scheduling::Ticket budget,const QString& renderer,const QString& root)
        : ticket(std::move(budget)),key(std::move(identity)){
        auto& spec=worker.spec;
        spec.executable=renderer.toStdString();
        spec.arguments={".","--gpu-owner"};
#if defined(__GLIBC__)
        // Bound retained arenas across parallel asset decoding and shader jobs.
        if(!std::getenv("MALLOC_ARENA_MAX"))spec.environment["MALLOC_ARENA_MAX"]="4";
        if(!std::getenv("MALLOC_TRIM_THRESHOLD_"))spec.environment["MALLOC_TRIM_THRESHOLD_"]="524288";
#endif
        spec.workingDirectory=root.toStdString();
        spec.pass=heartbeat.descriptors();
        for(auto& channel:slots){
            for(int fd:channel.requests.descriptors())spec.pass.push_back(fd);
            for(int fd:channel.pixels.descriptors())spec.pass.push_back(fd);
        }
        for(auto& channel:slots)spec.pass.push_back(channel.video.fd[0]);
        notify=std::make_unique<QSocketNotifier>(heartbeat.notification(),QSocketNotifier::Read);
        QObject::connect(notify.get(),&QSocketNotifier::activated,notify.get(),[this]{
            heartbeat.acknowledge();
            worker.pulse(Clock::now());
        });
        worker.replace(Clock::now());
        ticket->pid=worker.child.pid();
    }
    ~GpuGroup(){worker.close();worker.child.stop(800);}
};
}

struct WebWorkspace::RunRenderers {
    // Live-world keys include the generation-specific status path. Camera,
    // output, encoder, session and access control stay private to each view.
    std::map<std::string,std::weak_ptr<GpuGroup>> groups;
};

struct WebWorkspace::View {
    DeliveryWindow deliveries;
    std::shared_ptr<GpuGroup> group;
    unsigned index=0;
    ~View(){
        if(group){
            auto& slot=group->slots[index];
            try {slot.requests.publish("close","1");} catch(const std::exception&){}
            slot.onRestart={};
            slot.used=false;
        }
    }
    std::string id;
    QString directory, topic, statusPath;
    Json state=Json::object();
    scheduling::Ticket ticket;
    process::Mailbox mailbox{engine::stream::maxMetadata+engine::stream::maxPayload};
    process::Mailbox requests{engine::stream::maxViewRequest};
    process::Mailbox::Record latest;
    process::ProcessPool::Handle worker;
    std::unique_ptr<ViewportPeer> peer;
    std::unique_ptr<QSocketNotifier> ready;
    Json stamp;
    QByteArray payload;
    Clock::time_point used = Clock::now();
};

WebWorkspace::WebWorkspace(QString projectRoot, QString scratch, const ModelLibrary& models, scheduling::ResourceScheduler& scheduler, QString account)
    : runRenderers_(std::make_shared<RunRenderers>()), root_(std::move(projectRoot)), scratch_(std::move(scratch)),
      renderer_(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../app/vsgraysim_web_view")),
      drafts_(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + (account.isEmpty()?QString("/layouts"):"/users/"+account+"/layouts")), models_(models), scheduler_(scheduler) {}

WebWorkspace::~WebWorkspace() {
    for(auto& [key,v]:views_){v->ready.reset();v->worker->close();}
    for(auto& [key,v]:views_)v->worker->child.stop(1500);
}

bool WebWorkspace::available() const { return QFileInfo(renderer_).isExecutable(); }

void WebWorkspace::setFrameNotification(std::function<void()> notify) {notify_=std::move(notify);}

void WebWorkspace::appendRunProcesses(const QString& statusPath,Json& rows,std::set<int>& owners)const{
    for(const auto& [_,view]:views_){
        if(view->statusPath!=statusPath||view->id.empty())continue;
        if(auto& group=view->group;group&&owners.insert(group->ticket->pid).second)
            rows.push_back(group->deliveries.describe(*group->ticket,"render"));
        rows.push_back(view->deliveries.describe(*view->ticket,view->group?"encoder":"view"));
    }
}

WebWorkspace::Json WebWorkspace::workerStatus() const {
    Json jobs=Json::array();
    for(auto& [key,v]:views_){
        const auto& t=*v->ticket;
        const auto& proc=*v->worker;
        jobs.push_back({{"pid",proc.child.pid()},{"transport","memfd"},{"generation",proc.child.generation()},
            {"restarts",proc.recovery.attempts()},{"error",proc.error},{"parked",t.parked},{"loading",t.loading},
            {"role",t.role==scheduling::Role::Render?"render":"measurement_view"},
            {"cpu_percent",t.usage.cpuPercent},{"threads",t.usage.threads},{"rss_bytes",t.usage.rss},
            {"peak_rss_bytes",t.usage.peakRss},{"gpu_bytes",t.gpuBytes?Json(*t.gpuBytes):Json(nullptr)},
            {"gpu_ms_ewma",t.gpuMs},{"frame_interval_ms",t.frameMs}});
        if(v->stamp.is_object()&&v->stamp.contains("native_voxel"))
            jobs.back()["residency"]=v->stamp.at("native_voxel");
        if(v->group){
            const auto& owner=*v->group;
            const auto& gpu=*owner.ticket;
            jobs.back()["gpu_owner"]={{"pid",gpu.pid},{"generation",owner.worker.child.generation()},
                {"slot",v->index},{"in_flight",v->stamp.is_object()?v->stamp.value("in_flight",0u):0u},
                {"gpu_bytes",gpu.gpuBytes?Json(*gpu.gpuBytes):Json(nullptr)},
                {"rss_bytes",gpu.usage.rss},{"cpu_percent",gpu.usage.cpuPercent},
                {"shared_scene_output",v->stamp.is_object()&&v->stamp.value("shared_scene_output",false)},
                {"submissions",v->stamp.is_object()?v->stamp.value("gpu_submission",uint64_t{}):0}};

            for(const auto* field:{"cpu_stages","gpu_stages"})
                if(v->stamp.is_object()&&v->stamp.contains(field))jobs.back()[field]=v->stamp.at(field);
        }
    }
    return jobs;
}

QString WebWorkspace::layoutPath(const std::string& project, const std::string& revision) const {
    const auto key = QByteArray::fromStdString(project) + '\0' + QByteArray::fromStdString(revision);
    return QDir(drafts_).filePath(QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex()) + ".json");
}

WebWorkspace::Json WebWorkspace::layout(const QString& topic, const std::string& project, const std::string& revision) const {
    const auto stored = readStored(layoutPath(project,revision));
    return composeLayout(topic,project,revision,stored.is_object()?stored:emptyLayout());
}

WebWorkspace::Json WebWorkspace::composeLayout(const QString& topic, const std::string& project,
                                              const std::string& revision, const Json& stored) const {
    const auto source = engine::projects().open(topic.toStdString());
    const bool packaged = source.packageManifest.is_object();
    const auto scene = packaged ? source.packageManifest.at("checkpoint")
        : source.document.contains("checkpoint") ? source.document.at("checkpoint") : read(QString::fromStdString(source.scenePath));
    const bool editableBaseObjects = !packaged && !source.document.contains("checkpoint") &&
        scene.is_object() && scene.value("format", "") == std::string("voxel-scene-v1");
    auto items = Json::array();
    const auto canonicalScene = QFileInfo(QString::fromStdString(source.scenePath)).canonicalFilePath();
    if (packaged) {
        // A package describes immutable base assets. Its index exposes their
        // identities without materializing a full physical scene in the service.
        for (const auto& entry:source.packageManifest.at("objects")) {
            const auto& pose=entry.at("grid").at("base_pose");
            items.push_back({{"id",entry.at("id")},{"role",entry.at("role")},{"editable",false},
                             {"position_m",Json::array({pose.at(12),pose.at(13),pose.at(14)})}});
        }
    } else if (scene.is_object()) {
        for (const auto& entry : scene.value("objects", Json::array())) {
            const auto role = entry.value("role", "target");
            Json item = {{"id",entry.at("id")},{"role",role},
                {"position_m",entry.value("position_m",Json::array({0,0,0}))},
                {"editable",editableBaseObjects && role=="target" && !entry.contains("pose_track") &&
                    !entry.contains("rotor_drive") && !entry.contains("parent")}};
            if (editableBaseObjects && (role=="target" || role=="terrain")) {
                const auto model = models_.matchingModel(canonicalScene, entry.at("id"));
                if (!model.empty()) item["model_id"] = model;
            }
            items.push_back(std::move(item));
        }
    }
    const auto deployments = stored.value("deployments",Json::array());
    const auto current = stored.at("revision").get<uint64_t>();
    const auto platforms = source.equipmentDocument.is_object()
        ? source.equipmentDocument.value("platforms",Json::array()).size() : size_t(0);
    for (const auto& action : deployments) appendDeployedObject(items,action);
    return {{"project_id",project},{"published_revision_id",revision},{"editable",packaged || editableBaseObjects},
            {"revision",current},
            {"collaboration_base",stored.value("collaboration_base",current)},
            {"field_versions",stored.value("field_versions",Json::object())},
            {"last_edit",stored.value("last_edit",Json(nullptr))},
            {"sensor_budget",16 - std::min<size_t>(16,source.equipmentDocument.is_object() ?
                source.equipmentDocument.value("equipment",Json::array()).size():0)},
            {"added_target_budget",64 - std::min(size_t(64),platforms)},
            {"environment",{{"ocean",scene.is_object() && scene.contains("ocean")}}},
            {"positions",stored.at("positions")},
            {"model_bindings",stored.value("model_bindings",Json::object())},
            {"deployments",deployments},
            {"objects",items},{"geo_anchor",scene.is_object()?scene.value("geo_anchor",Json::object()):Json::object()}};
}

WebWorkspace::Json WebWorkspace::save(const QString& topic, const std::string& project, const std::string& revision,
                                      const Json& data, const std::string& author) {
    if (!QDir().mkpath(drafts_)) throw WorkspaceError{503,"workspace_storage","无法创建草稿目录"};
    QLockFile lock(layoutPath(project,revision) + ".lock");
    if (!lock.tryLock()) throw WorkspaceError{409,"layout_busy","工程正在提交，请重试"};
    auto result = layout(topic, project, revision);
    if (!result.at("editable").get<bool>()) throw WorkspaceError{409, "layout_read_only", "该版本仅可浏览"};
    std::set<std::string> fields;
    if (data.contains("plan")) {
        result = previewDeployment(std::move(result),data.at("plan"));
        result.erase("preview_plan");
        for (const auto& action : data.at("plan").at("actions")) {
            if (action.at("op") == "add_target") {
                const auto id = action.at("id").get<std::string>();
                fields.insert("placement/" + id + "/definition");
                fields.insert("placement/" + id + "/position");
            } else {
                const auto prefix="placement/" + action.at("object").get<std::string>();
                if (action.at("op") != "place") fields.insert(prefix + "/definition");
                if (action.at("op") != "attach_sensor") fields.insert(prefix + "/position");
            }
        }
    } else if (data.contains("position_updates")) {
        if (data.contains("positions"))
            throw WorkspaceError{400,"invalid_layout","请提交坐标变更或完整坐标表"};
        const auto& updates=data.at("position_updates");
        if (!updates.is_object() || updates.empty())
            throw WorkspaceError{400,"invalid_layout","坐标变更必须以对象 ID 为键"};
        auto& positions=result.at("positions");
        for (const auto& [id,value]:updates.items()) {
            if (value.is_null()) {
                const auto& items=result.at("objects");
                if (std::none_of(items.begin(),items.end(),[&](const Json& item) {
                    return item.at("id")==id && item.at("editable")==true;
                })) throw WorkspaceError{400,"invalid_layout","目标不支持位置编辑"};
                positions.erase(id);
            } else positions[id]=value;
            fields.insert("placement/"+id+"/position");
        }
        validatePositions(result.at("objects"),positions);
    } else {
        if (data.at("expected_revision") != result.at("revision"))
            throw WorkspaceError{409,"layout_conflict","工程已更新，请刷新后重试"};
        const auto positions = validatePositions(result.at("objects"), data.at("positions"));
        for (const auto& [id,value] : positions.items())
            if (value != result["positions"].value(id,Json(nullptr))) fields.insert("placement/" + id + "/position");
        for (const auto& [id,value] : result["positions"].items())
            if (!positions.contains(id)) fields.insert("placement/" + id + "/position");
        result["positions"] = positions;
    }
    recordEdit(result,data.at("expected_revision"),fields,author);
    saveLayout(project, revision, result);
    publishLayout(topic,result);
    return result;
}

WebWorkspace::Json WebWorkspace::readHistory(const std::string& project,const std::string& revision,
                                             const Json& head,uint64_t requested) const {
    const auto current=head.at("revision").get<uint64_t>();
    if (requested < head.value("history_start",current) || requested > current)
        throw WorkspaceError{404,"layout_history_not_found","草稿历史版本不存在"};
    if (requested==current) return head;
    const auto old=readStored(historyPath(layoutPath(project,revision),requested));
    if (!old.is_object() || old.at("revision")!=requested)
        throw WorkspaceError{503,"layout_history_missing","草稿历史记录缺失"};
    return old;
}

WebWorkspace::Json WebWorkspace::history(const QString& topic,const std::string& project,
                                         const std::string& revision,std::optional<uint64_t> before) const {
    // Validate the registered project even if it has no shared edits yet.
    (void)engine::projects().open(topic.toStdString());
    auto head=readStored(layoutPath(project,revision));
    if (!head.is_object()) head=emptyLayout();
    const auto current=head.at("revision").get<uint64_t>();
    const auto earliest=head.value("history_start",current);
    auto entries=Json::array();
    auto cursor=before ? std::min(*before,current+1) : current+1;
    while (cursor>earliest && entries.size()<32) {
        const auto state=readHistory(project,revision,head,--cursor);
        entries.push_back({{"revision",cursor},{"last_edit",state.at("last_edit")}});
    }
    return {{"project_id",project},{"base_revision_id",revision},{"current_revision",current},
            {"earliest_revision",earliest},{"next_before",cursor>earliest?Json(cursor):Json(nullptr)},
            {"entries",std::move(entries)}};
}

WebWorkspace::Json WebWorkspace::historicalLayout(const QString& topic,const std::string& project,
                                                  const std::string& revision,uint64_t requested) const {
    auto head=readStored(layoutPath(project,revision));
    if (!head.is_object()) head=emptyLayout();
    return readonlyLayout(composeLayout(topic,project,revision,readHistory(project,revision,head,requested)));
}

WebWorkspace::Json WebWorkspace::restoreLayout(const QString& topic,const std::string& project,
                                               const std::string& revision,const Json& data,const std::string& author) {
    if (!QDir().mkpath(drafts_)) throw WorkspaceError{503,"workspace_storage","无法创建草稿目录"};
    const auto path=layoutPath(project,revision);
    QLockFile lock(path+".lock");
    if (!lock.tryLock()) throw WorkspaceError{409,"layout_busy","工程正在提交，请重试"};
    auto head=readStored(path);
    if (!head.is_object()) head=emptyLayout();
    const auto current=composeLayout(topic,project,revision,head);
    if (!current.at("editable").get<bool>()) throw WorkspaceError{409,"layout_read_only","该版本仅可浏览"};
    if (!data.at("expected_revision").is_number_unsigned() || data.at("expected_revision")!=head.at("revision"))
        throw WorkspaceError{409,"layout_conflict","工程已更新，请刷新后重试"};
    if (!data.at("target_revision").is_number_unsigned())
        throw WorkspaceError{400,"invalid_layout_revision","草稿修订号无效"};
    const auto target=data.at("target_revision").get<uint64_t>();
    auto result=composeLayout(topic,project,revision,readHistory(project,revision,head,target));
    const auto fields=changedFields(current,result);
    if (fields.empty()) return current;
    for (const auto* key:{"revision","collaboration_base","field_versions","last_edit"})
        result[key]=current.at(key);
    recordEdit(result,data.at("expected_revision"),fields,author);
    result["last_edit"].update({{"operation","restore"},{"restored_revision",target}});
    saveLayout(project,revision,result);
    publishLayout(topic,result);
    return result;
}

WebWorkspace::Json WebWorkspace::publishSnapshot(const QString& topic,const std::string& project,
                                                 const std::string& revision,const Json& data,const std::string& author) {
    if (!QDir().mkpath(drafts_)) throw WorkspaceError{503,"workspace_storage","无法创建草稿目录"};
    const auto head=layoutPath(project,revision);
    QLockFile lock(head+".lock");
    if (!lock.tryLock()) throw WorkspaceError{409,"layout_busy","工程正在提交，请重试"};
    const auto state=layout(topic,project,revision);
    if (!data.at("expected_revision").is_number_unsigned() || data.at("expected_revision")!=state.at("revision"))
        throw WorkspaceError{409,"layout_conflict","工程已更新，请刷新后重试"};
    const auto persisted=persistentLayout(state);
    const Json payload={{"format",publicationFormat},{"project_id",project},{"base_revision_id",revision},
                        {"base_fingerprint",baseFingerprint(topic,root_,persisted)},{"layout",persisted}};
    const auto id=digest(payload);
    const QDir folder(head+".publications");
    if (!QDir().mkpath(folder.absolutePath())) throw WorkspaceError{503,"workspace_storage","无法创建发布目录"};
    const auto path=folder.filePath(QString::fromStdString(id)+".json");
    if (QFileInfo::exists(path)) return publicPublication(readPublication(path,id,project,revision));
    const Json record={{"snapshot_id",id},{"payload",payload},{"author",author},
                       {"published_at",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString()}};
    saveFile(path,record);
    return publicPublication(record);
}

WebWorkspace::Json WebWorkspace::publications(const QString& topic,const std::string& project,
                                              const std::string& revision) const {
    (void)engine::projects().open(topic.toStdString());
    const QDir folder(layoutPath(project,revision)+".publications");
    auto entries=Json::array();
    for (const auto& file:folder.entryInfoList({"*.json"},QDir::Files|QDir::NoSymLinks,QDir::Time)) {
        const auto id=file.completeBaseName().toStdString();
        if (validDigest(id)) entries.push_back(publicPublication(readPublication(file.absoluteFilePath(),id,project,revision)));
    }
    return {{"project_id",project},{"base_revision_id",revision},{"entries",std::move(entries)}};
}

WebWorkspace::Json WebWorkspace::publishedLayout(const QString& topic,const std::string& project,
                                                 const std::string& revision,const std::string& id) const {
    const auto stored=checkedPayload(topic,project,revision,id,publicationPayload(project,revision,id));
    auto result=readonlyLayout(composeLayout(topic,project,revision,stored));
    result["snapshot_id"]=id;
    return result;
}

// Export only the sealed scene, never the publisher's session or editable workspace.
WebWorkspace::Json WebWorkspace::publicationPayload(const std::string& project,const std::string& revision,
                                                     const std::string& id) const {
    if (!validDigest(id)) throw WorkspaceError{400,"invalid_publication","场景发布编号无效"};
    const QDir folder(layoutPath(project,revision)+".publications");
    return readPublication(folder.filePath(QString::fromStdString(id)+".json"),id,project,revision).at("payload");
}

WebWorkspace::Json WebWorkspace::checkedPayload(const QString& topic,const std::string& project,
        const std::string& revision,const std::string& id,const Json& payload) const {
    if(payload.at("format")!=publicationFormat || payload.at("project_id")!=project ||
       payload.at("base_revision_id")!=revision || digest(payload)!=id)
        throw WorkspaceError{409,"publication_integrity","上线快照校验失败"};
    const auto& stored=payload.at("layout");
    if (baseFingerprint(topic,root_,stored)!=payload.at("base_fingerprint"))
        throw WorkspaceError{409,"publication_base_changed","发布使用的基底已更改，请恢复该基底版本再启动"};
    return stored;
}

WebWorkspace::Json WebWorkspace::previewDeployment(Json layout, const Json& plan) const {
    if (!layout.at("editable").get<bool>()) throw WorkspaceError{409,"layout_read_only","该版本仅可浏览"};
    Json validated;
    try { validated = scene_deployment::validate(plan); }
    catch (const std::invalid_argument&) { throw WorkspaceError{400,"invalid_plan","智能部署方案无效"}; }
    auto& actions = validated.at("actions");
    if (actions.empty()) throw WorkspaceError{400,"empty_plan","请至少提供一项部署操作"};
    auto& objects = layout.at("objects");
    auto& deployments = layout.at("deployments");
    auto& positions = layout.at("positions");
    const auto catalogPath=QDir(root_).filePath("config/deployment/catalog.json");
    auto catalog=read(catalogPath);
    if(catalog.is_object())scene_deployment::extendCoast(catalog,catalogPath.toStdString());
    const auto models = catalog.is_object() ? catalog.at("models") : Json::object();
    for (auto& action : actions) {
        const auto op = action.at("op").get<std::string>();
        if (op == "route" || op == "attach_sensor") {
            const auto id=action.at("object").get<std::string>();
            auto target=std::find_if(deployments.begin(),deployments.end(),
                [&](const Json& entry){ return entry.at("id")==id; });
            if (target==deployments.end())
                throw WorkspaceError{400,"deployment_target","请先在当前草稿添加目录模型"};
            if (op=="route") {
                Json last;
                double elapsed=0;
                for (auto& point : action.at("points")) {
                    const auto xyz=localPosition(point,layout.at("geo_anchor"));
                    for(const auto& value:xyz) if(std::abs(value.get<double>())>1e6)
                        throw WorkspaceError{400,"route_bounds","航点超出场景坐标范围"};
                    if (!last.is_null()) {
                        double squared=0;
                        for(size_t i=0;i<3;++i) {
                            const auto delta=xyz.at(i).get<double>()-last.at(i).get<double>();
                            squared+=delta*delta;
                        }
                        const auto dt=std::sqrt(squared)/action.at("speed_mps").get<double>();
                        elapsed+=dt;
                        if (dt<.0015 || elapsed>86400.)
                            throw WorkspaceError{400,"route_interval","航点过近或航线超过一天"};
                    }
                    last=xyz;
                    point={{"local_m",xyz}};
                }
                (*target)["route"]=action;
                (*target)["position"]=action.at("points").front();
                positions.erase(id);
                for(auto& item:objects) if(item.at("id")==id) {
                    item["position_m"]=target->at("position").at("local_m");
                    item["editable"]=false;
                }
            } else {
                const auto profile=action.at("profile").get<std::string>();
                if (!catalog.at("sensors").contains(profile) ||
                    !models.at(target->at("model").get<std::string>()).contains("mounts"))
                    throw WorkspaceError{400,"sensor_profile","传感器或平台挂点不可用"};
                (*target)["sensors"].push_back(action);
            }
            continue;
        }
        if (op != "add_target" && op != "place")
            throw WorkspaceError{400,"unsupported_plan","支持添加、移动目录模型、设置航线和挂载传感器"};
        auto coordinates=action.at("position");
        const auto agl=coordinates.value("agl_m",-1.);
        if(op=="add_target")coordinates.erase("agl_m");
        const auto position = localPosition(coordinates,layout.at("geo_anchor"));
        if (std::any_of(position.begin(),position.end(),[](const Json& value){ return std::abs(value.get<double>()) > 1e6; }))
            throw WorkspaceError{400,"deployment_position","坐标超出工程可编辑范围"};
        action["position"] = {{"local_m",position}};
        if(agl>=0)action["position"]["agl_m"]=agl;
        if (op == "add_target") {
            if (deployments.size() >= layout.at("added_target_budget").get<size_t>())
                throw WorkspaceError{400,"deployment_limit","此工程的目标容量已满"};
            const auto id = action.at("id").get<std::string>();
            if (std::any_of(objects.begin(),objects.end(),[&](const Json& item){ return item.at("id") == id; }))
                throw WorkspaceError{409,"duplicate_target","目标编号已存在，请为新目标指定不同编号"};
            const auto model = action.at("model").get<std::string>();
            if (!models.contains(model) || !QFileInfo(QDir(root_).filePath(QString::fromStdString(
                    models.at(model).at("source").at("path").get<std::string>()))).isFile())
                throw WorkspaceError{400,"deployment_model","目录模型不可用，请检查部署目录中的型号和模型文件"};
            auto entry = action;
            if (!entry.contains("name")) entry["name"] = models.at(model).at("label");
            appendDeployedObject(objects,entry);
            deployments.push_back(std::move(entry));
        } else {
            positions[action.at("object").get<std::string>()] = position;
        }
    }
    size_t sensors=0, routes=0;
    for(const auto& entry:deployments) {
        if(entry.contains("sensors")) sensors+=entry.at("sensors").size();
        if(entry.contains("route")) ++routes;
    }
    if(sensors>layout.at("sensor_budget").get<size_t>() || deployments.size()+routes+sensors>64)
        throw WorkspaceError{400,"deployment_limit","超出场景传感器或部署操作数量上限"};
    validatePositions(objects,positions);
    layout["preview_plan"] = std::move(validated);
    return layout;
}

WebWorkspace::Json WebWorkspace::deployment(const Json& layout) const {
    if (layout.at("deployments").empty()) return nullptr;
    auto actions=Json::array();
    for(auto entry:layout.at("deployments")) {
        const auto route=entry.value("route",Json(nullptr));
        const auto sensors=entry.value("sensors",Json::array());
        entry.erase("route");
        entry.erase("sensors");
        actions.push_back(std::move(entry));
        if (!route.is_null()) actions.push_back(route);
        for(const auto& sensor:sensors) actions.push_back(sensor);
    }
    return {{"catalog",QDir(root_).filePath("config/deployment/catalog.json").toStdString()},
            {"plan",{{"format",scene_deployment::format},{"actions",std::move(actions)}}}};
}

WebWorkspace::Json WebWorkspace::bindModel(const QString& topic, const std::string& project, const std::string& revision,
                                           const Json& data, const std::string& author) {
    if (!QDir().mkpath(drafts_)) throw WorkspaceError{503,"workspace_storage","无法创建草稿目录"};
    QLockFile lock(layoutPath(project,revision) + ".lock");
    if (!lock.tryLock()) throw WorkspaceError{409,"layout_busy","工程正在提交，请重试"};
    auto result = layout(topic, project, revision);
    const auto id = data.at("object").get<std::string>();
    const auto& objects = result.at("objects");
    const auto found = std::find_if(objects.begin(), objects.end(), [&](const Json& item) {
        return item.at("id") == id && item.contains("model_id");
    });
    if (found == objects.end()) throw WorkspaceError{400,"model_binding","目标没有可用的模型档案"};
    recordEdit(result,data.at("expected_revision"),{"materials/" + id},author);
    auto& bindings = result.at("model_bindings");
    if (data.at("model_revision").is_null()) bindings.erase(id);
    else bindings[id] = models_.sensorBinding(found->at("model_id").get<std::string>(), data.at("model_revision"));
    saveLayout(project, revision, result);
    publishLayout(topic,result);
    return result;
}

void WebWorkspace::saveLayout(const std::string& project, const std::string& revision, Json& result) {
    const auto current=result.at("revision").get<uint64_t>();
    if (current>=9007199254740991ULL)
        throw WorkspaceError{409,"layout_revision_limit","场景草稿修订号超出客户端表示范围"};
    if (!QDir().mkpath(drafts_)) throw WorkspaceError{503, "workspace_storage", "无法创建草稿目录"};
    const auto head=layoutPath(project,revision);
    auto previous=readStored(head);
    if (!previous.is_object()) previous=emptyLayout();
    if (previous.at("revision")!=current)
        throw WorkspaceError{409,"layout_conflict","工程已更新，请刷新后重试"};
    if (!QDir().mkpath(head+".history"))
        throw WorkspaceError{503,"workspace_storage","无法创建草稿历史目录"};
    result["revision"]=current+1;
    auto next=persistentLayout(result);
    next["history_start"]=previous.value("history_start",current);
    if (next.dump().size()>size_t(layoutByteLimit))
        throw WorkspaceError{413,"layout_too_large","场景草稿超过存储上限"};

    // Stage an immutable copy of the old head before advancing the live head.
    // A failed head commit can leave that copy, but history cannot advance
    // beyond the revision already visible to readers.
    const auto archived=historyPath(head,current);
    if (!QFileInfo::exists(archived)) saveFile(archived,previous);
    saveFile(head,next);
}

WebWorkspace::Json WebWorkspace::open(const std::string& owner, const QString& topic,
                                     const QString& statusPath, const Json& camera, const Json& positions, const Json& model,
                                     const Json& bindings, const Json& deployment, const Json& sharedLayout, bool measurement, bool video, bool rtcOnly) {
    if (!available()) throw WorkspaceError{503, "renderer_unavailable", "请构建原生浏览器视口进程"};
    const auto next = validatedCamera(camera,model.is_object());
    const bool shared = sharedLayout.is_object();
    if (shared != (next.at("preset") == "workspace"))
        throw WorkspaceError{400,"invalid_camera","协作视口需要选择场景工程"};
    const auto project = shared ? sharedLayout.at("project_id") : Json(nullptr);
    const auto revision = shared ? sharedLayout.at("published_revision_id") : Json(nullptr);
    const auto pinned = shared ? sharedLayout.value("snapshot_id",Json(nullptr)) : Json(nullptr);
    const auto slot = measurement ? owner + "/measurement" : owner;
    std::string identity;
    if(!measurement&&model.is_null()&&scheduler_.limits().total.cpu>=2&&!qEnvironmentVariableIsSet("VSGRAYSIM_ISOLATED_VIEW_GPU")){
        // Distinct runs and authored edits must not alias even at equal ticks.
        const auto key=Json::array({topic.toStdString(),statusPath.toStdString(),project,revision,pinned,shared,
            shared?Json(nullptr):positions,shared?Json(nullptr):bindings,shared?Json(nullptr):deployment,
            QFileInfo(topic).lastModified().toMSecsSinceEpoch()});
        identity=QCryptographicHash::hash(QByteArray::fromStdString(key.dump()),QCryptographicHash::Sha256).toHex().toStdString();
    }
    auto found=views_.find(slot);
    if(found!=views_.end()&&(found->second->group?found->second->group->key:std::string{})!=identity){
        const auto directory=found->second->directory;
        views_.erase(found);
        QDir(directory).removeRecursively();
        found=views_.end();
    }
    if (found == views_.end()) {
        std::shared_ptr<GpuGroup> group;
        unsigned index=0;
        if(!identity.empty()){
            if(!statusPath.isEmpty()){
                auto& groups=runRenderers_->groups;
                std::erase_if(groups,[](const auto& item){return item.second.expired();});
                if(auto it=groups.find(identity);it!=groups.end())group=it->second.lock();
            }else for(auto& [name,other]:views_)
                if(other->group&&other->group->key==identity){group=other->group;break;}
            if(!group){
                auto budget=scheduler_.request(scheduling::Role::GpuOwner,{1,2816,1152});
                if(!budget)throw WorkspaceError{429,"gpu_limit","GPU 渲染资源不足"};
                group=std::make_shared<GpuGroup>(identity,std::move(budget),renderer_,root_);
                if(!statusPath.isEmpty())runRenderers_->groups[identity]=group;
            }
            while(index<group->slots.size()&&group->slots[index].used)++index;
            if(index==group->slots.size())throw WorkspaceError{429,"view_limit","共享视口已满"};
        }
        const scheduling::Cost cost=group?scheduling::Cost{1,384,256}:
            scheduling::Cost{std::min(2u,scheduler_.limits().total.cpu),3072,1280};
        auto ticket=scheduler_.request(measurement?scheduling::Role::Measurement:scheduling::Role::Render,cost);
        if(!ticket)throw WorkspaceError{429,"view_limit","视口资源不足，请稍后重试"};
        found = views_.emplace(slot, std::make_unique<View>()).first;
        auto& view = *found->second;
        view.ticket=std::move(ticket);
        view.worker=pool_.acquire(slot);
        view.directory = scratch_ + "/web-" + QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
        if (!QDir().mkpath(view.directory)) {
            views_.erase(found);
            throw WorkspaceError{503, "workspace_storage", "无法创建视口目录"};
        }
        auto& spec=view.worker->spec;
        spec.executable=renderer_.toStdString();
        spec.workingDirectory=root_.toStdString();
        spec.arguments={view.directory.toStdString(),group?"--encode-ipc":"--frame-ipc"};
        spec.pass=view.mailbox.descriptors();
        if(group){
            view.group=group;
            view.index=index;
            group->slots[index].used=true;
            group->slots[index].onRestart=[this,&view]{
                if(view.id.empty())return;
                view.state["epoch"]=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
                view.state.erase("resume_from");
                view.ticket->loading=true;
                view.stamp=nullptr;
                view.payload.clear();
                write(view);
            };
            for(int fd:group->slots[index].pixels.descriptors())spec.pass.push_back(fd);
            spec.pass.push_back(group->slots[index].video.fd[1]);
        }else for(int fd:view.requests.descriptors())spec.pass.push_back(fd);
        view.ready=std::make_unique<QSocketNotifier>(view.mailbox.notification(),QSocketNotifier::Read);
        QObject::connect(view.ready.get(),&QSocketNotifier::activated,view.ready.get(),[this,&view] {
            view.mailbox.acknowledge();
            view.worker->pulse(Clock::now());
            if(view.peer)view.peer->notify();
            if(notify_)notify_();
        });
    }
    auto& view = *found->second;
    view.ticket->parked=false;
    view.used = Clock::now();
    const bool different = view.topic != topic || view.statusPath != statusPath ||
        view.state.value("project_id",Json(nullptr)) != project || view.state.value("published_revision_id",Json(nullptr)) != revision ||
        view.state.value("layout_snapshot_id",Json(nullptr)) != pinned ||
        view.state.value("shared_earth",false) != shared || view.state.value("model", Json(nullptr)) != model ||
        (!shared && (view.state.value("positions", Json::object()) != positions ||
        view.state.value("model_bindings", Json::object()) != bindings || view.state.value("deployment",Json(nullptr)) != deployment));
    const bool resume=view.worker->active()&&!view.state.value("stopping",false)&&
        !different&&view.id.empty()&&view.state.value("parked",false)&&
        view.state.value("layout_revision",Json(-1))==(shared?sharedLayout.at("revision"):Json(-1));
    if (different || view.id.empty() || view.state.value("video",false)!=video || view.state.value("rtc_only",false)!=rtcOnly || !view.worker->active()) {
        const bool reuse=view.worker->active()&&
            !model.is_object()&&view.state.value("model",Json(nullptr)).is_null()&&!view.state.value("stopping",false);
        const auto previous=view.state.value("epoch",std::string{});

        view.peer.reset();
        view.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        view.topic = topic;
        if(view.statusPath!=statusPath)view.deliveries={};
        view.statusPath = statusPath;
        view.state = {{"id",view.id},{"topic",topic.toStdString()},{"status_path",statusPath.toStdString()},
                      {"camera",next},{"camera_revision",0},{"positions",positions},{"model",model},
                      {"model_bindings",bindings},{"deployment",deployment},
                      {"shared_earth",shared},{"layout_revision",shared ? sharedLayout.at("revision") : Json(-1)},
                      {"project_id",project},{"published_revision_id",revision},{"layout_snapshot_id",pinned}};
        view.state["video"]=video;
        view.state["rtc_only"]=rtcOnly;
        if(reuse) {
            view.state["epoch"]=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
            if(resume)view.state["resume_from"]=previous;
            write(view);
        } else restart(view);
    } else if (view.state.at("camera") != next) {
        this->camera(owner, view.id, next);
    }
    updateFrameIntervals();
    return {{"view_id",view.id},{"resumed",resume},{"video",video}};
}

void WebWorkspace::publishLayout(const QString& topic, const Json& layout) {
    for (auto& [owner,view] : views_) {
        if (view->topic != topic || !view->state.value("shared_earth",false) || !view->statusPath.isEmpty() ||
            !view->state.value("layout_snapshot_id",Json(nullptr)).is_null() ||
            view->state.at("project_id") != layout.at("project_id") ||
            view->state.at("published_revision_id") != layout.at("published_revision_id")) continue;
        view->state["positions"] = layout.at("positions");
        view->state["model_bindings"] = layout.at("model_bindings");
        view->state["deployment"] = deployment(layout);
        view->state["layout_revision"] = layout.at("revision");
        try { write(*view); } catch (const WorkspaceError&) {
            // The committed draft is durable. Reopening the view rehydrates it.
            view->worker->close();
        }
    }
}

WebWorkspace::View& WebWorkspace::view(const std::string& owner, const std::string& id) {
    for (const auto& slot : {owner, owner + "/measurement"}) {
        const auto found = views_.find(slot);
        if (found == views_.end() || found->second->id != id) continue;
        found->second->used = Clock::now();
        return *found->second;
    }
    throw WorkspaceError{404, "view_expired", "视口已切换或已过期"};
}

void WebWorkspace::write(View& view) {
    // A full snapshot is replayable across a worker restart. Commands that
    // mutate the simulation always stay on its sequenced control channel.
    try {
        auto& channel=view.group?view.group->slots[view.index].requests:view.requests;
        channel.publish("view-v1",view.state.dump());
    }
    catch(const std::length_error&){throw WorkspaceError{413,"view_size","视口配置超出共享内存容量"};}
    catch(const std::system_error&){throw WorkspaceError{503,"view_ipc","视口通信暂时不可用"};}
}

void WebWorkspace::updateFrameIntervals() {
    for (auto& [owner, view] : views_) {
        const int interval=view->ticket->frameMs;
        if (view->id.empty() || view->state.value("frame_interval_ms",33)==interval) continue;
        auto old = view->state;
        view->state["frame_interval_ms"] = interval;
        try {
            write(*view);
        } catch (const WorkspaceError&) {
            view->state = std::move(old);
        }
    }
}

void WebWorkspace::restart(View& view) {
    view.state["epoch"] = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    write(view);
    view.worker->replace(Clock::now());
    view.ticket->pid=view.worker->child.pid();
    view.ticket->loading=true;
}

void WebWorkspace::camera(const std::string& owner, const std::string& id, const Json& data) {
    auto& current = view(owner, id);
    const auto next = validatedCamera(data,current.state.at("model").is_object());
    const auto& previous = current.state.at("camera");
    if (current.state.value("shared_earth",false) != (next.at("preset")=="workspace"))
        throw WorkspaceError{400,"invalid_camera","此视口使用当前工程的地球相机"};
    if (previous.contains("input_revision") && next.contains("input_revision") &&
        next.at("input_revision") <= previous.at("input_revision")) return;
    if (previous == next) return;
    const bool changeRange = current.state.at("model").is_object() && (previous.at("preset") == "globe") != (next.at("preset") == "globe");
    current.state["camera"] = next;
    current.state["camera_revision"] = current.state.at("camera_revision").get<uint64_t>() + 1;
    if (changeRange) restart(current);
    else write(current);
}

WebWorkspace::Json WebWorkspace::rtc(const std::string& owner,const std::string& id,
                                     const Json& offer,std::function<QByteArray(Frame)> pack) {
    auto& v=view(owner,id);
    if(!ViewportPeer::available()||!v.state.value("rtc_only",false))
        throw WorkspaceError{409,"rtc_unavailable","WebRTC requires an AVC viewport and the RTC worker"};
    if(pack){
        if(!offer.is_object()||offer.value("type","")!="offer"||!offer.contains("sdp")||!offer["sdp"].is_string())
            throw WorkspaceError{400,"invalid_offer","Expected a WebRTC offer"};
        v.peer=std::make_unique<ViewportPeer>(offer,[this,owner,id,pack=std::move(pack),after=QByteArray{},delivery=view_runtime::CameraDelivery{}]() mutable {
            auto f=frame(owner,id,after);
            if(f.payload.isEmpty())return QByteArray{};
            if(f.stamp.value("codec","")!="h264")throw std::runtime_error("AVC required");
            after=QByteArray::fromStdString(f.stamp.at("token").get<std::string>());
            const auto requested=view(owner,id).state.at("camera").value("input_revision",int64_t(-1));
            // Consume the old token but keep the peer's credit. No stale
            // refinement is fragmented onto the reliable channel.
            if(!delivery.accept(f.stamp.value("camera_input_revision",int64_t(-1)),requested))return QByteArray{};
            return pack(std::move(f));
        },[this,owner,id](const Json& input){camera(owner,id,input);});
    }
    if(!v.peer)throw WorkspaceError{404,"rtc_not_found","No active RTC session"};
    return v.peer->status();
}

WebWorkspace::Frame WebWorkspace::frame(const std::string& owner, const std::string& id, const QByteArray& after) {
    auto& current = view(owner, id);
    if(current.group&&!current.group->worker.active()){
        if(current.group->worker.state==process::ProcessPool::Worker::State::Failed)
            throw WorkspaceError{503,"gpu_owner_exited","共享渲染进程重试已达上限"};
        return {};
    }
    if(!current.worker->active()){
        if(current.worker->state==process::ProcessPool::Worker::State::Failed)
            throw WorkspaceError{503,"renderer_exited","三维渲染进程重试已达上限"};
        return {};
    }
    if(current.mailbox.read(current.latest)){
        const auto& message=current.latest;
        if(!engine::stream::validRecord(message.header.size(),message.payload.size()))return {};
        auto stamp=Json::parse(message.header,nullptr,false);
        if(!stamp.is_object()||stamp.value("view_id","")!=id||stamp.value("epoch","")!=current.state.at("epoch"))return {};
        stamp["token"]=stamp.at("epoch").get<std::string>()+"/"+stamp.at("sequence").get<std::string>();
        current.ticket->observeFrame(stamp.value("gpu_ms",0.));
        if(!current.statusPath.isEmpty()){
            const double render=stamp.value("render_ms",0.);
            const double encode=stamp.value("encode_ms",0.);
            current.deliveries.record(current.ticket->pid,0,current.group?encode:render+encode);
            if(auto& group=current.group){
                group->ticket->observeFrame(stamp.value("gpu_ms",0.));
                group->deliveries.record(group->ticket->pid,stamp.value("gpu_submission",uint64_t{}),render);
            }
        }
        current.stamp=std::move(stamp);
        current.payload=QByteArray::fromStdString(message.payload);
    }
    if(!current.stamp.is_object()||current.stamp.value("view_id","")!=id||
       current.stamp.at("epoch")!=current.state.at("epoch")||
       current.stamp.at("token")==after.toStdString())return {};
    return {current.payload,current.stamp};
}

void WebWorkspace::close(const std::string& owner) {
    for (const auto& slot : {owner, owner + "/measurement"}) {
        const auto it = views_.find(slot);
        if (it == views_.end()) continue;
        auto& view = *it->second;
        view.peer.reset();
        view.id.clear();
        view.state["stopping"]=true;
        view.used = Clock::now() - 15s;
        view.worker->close();
    }
}

void WebWorkspace::close(const std::string& owner,const std::string& id) {
    auto& current=view(owner,id);
    current.peer.reset();
    current.id.clear();
    if(current.state.at("model").is_null()&&current.worker->active()) {
        current.used=Clock::now();
        current.ticket->parked=true;
        current.state["parked"]=true;
        write(current);
        updateFrameIntervals();
        return;
    }
    current.used=Clock::now()-15s;
    current.worker->close();
}

void WebWorkspace::sweep() {
    const auto now = Clock::now();

    std::set<GpuGroup*> checked;
    for(auto& [key,v]:views_)if(auto* group=v->group.get();group&&checked.insert(group).second){
        group->worker.poll(now,[&]{
            for(auto& slot:group->slots)if(slot.onRestart)slot.onRestart();
        });
        group->ticket->pid=group->worker.child.pid();
    }
    for (auto it = views_.begin(); it != views_.end();) {
        auto& view = *it->second;
        if(now-view.used<15s){
            if(!view.id.empty())view.worker->poll(now,[&]{
                view.state["epoch"]=QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
                view.state.erase("resume_from");
                view.ticket->loading=true;
                view.stamp=nullptr;view.payload.clear();
                write(view);
            });
            view.ticket->pid=view.worker->child.pid();
            ++it;continue;
        }
        view.worker->close();
        view.state["stopping"]=true;
        if(view.worker->child.running()){
            if(now-view.used>20s)view.worker->child.kill();
            ++it;continue;
        }
        view.ready.reset();
        QDir(view.directory).removeRecursively();
        it = views_.erase(it);
    }
    updateFrameIntervals();
}
}
