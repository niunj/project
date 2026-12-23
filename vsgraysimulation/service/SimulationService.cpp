#include "ViewportPeer.h"
#include <vsgraysim/engine/ViewportStream.h>
#include "SimulationService.h"
#include "WorldWeather.h"
#include "LobbyPublication.h"
#include <vsgraysim/model_packages/stations/StationFields.h>
#include "RunHistory.h"
#include "BrowserEarthSurface.h"
#include <QDateTime>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QStandardPaths>
#include <QThread>
#include "WebWorkspace.h"
#include "ModelLibrary.h"
#include <Deployment.h>
#include <vsgraysim/radio/Products.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHttpServerRequest>
#include <QHttpServerConfiguration>
#include <QHttpServerResponder>
#include <QHttpServerResponse>
#include <QMimeDatabase>

#include <QSaveFile>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QtEndian>
#include <QUuid>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <utility>

namespace vsgraysim::service {
namespace {
using Json = nlohmann::json;
using Method = QHttpServerRequest::Method;
using Status = QHttpServerResponse::StatusCode;
using namespace std::chrono_literals;

constexpr auto leaseDuration = 12s;
constexpr auto sessionDuration = 45s;
constexpr auto commandTimeout = 15s;
struct ApiError { int status; const char* code; const char* message; };

size_t configuredSlots(const char* name, int fallback, int limit) {
    bool valid = false;
    const int value = qEnvironmentVariableIntValue(name, &valid);
    return size_t(valid ? std::clamp(value, 1, limit) : fallback);
}

std::string uniqueId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
}

Json readJson(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        return nullptr;
    const auto body = file.readAll();
    return Json::parse(body.begin(), body.end(), nullptr, false);
}

Json bodyOf(const QHttpServerRequest& request, qsizetype limit = 16 * 1024) {
    const auto bytes = request.body();
    if (bytes.size() > limit) throw ApiError{413, "body_too_large", "Request exceeds endpoint size limit"};
    const auto json = Json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (!json.is_object()) throw ApiError{400, "invalid_json", "Expected one JSON object"};
    return json;
}

QHttpServerResponse response(int code, const Json& data = nullptr) {
    if (code == 204) return QHttpServerResponse(Status::NoContent);
    return QHttpServerResponse("application/json", QByteArray::fromStdString(data.dump()), Status(code));
}

QHttpServerResponse noCache(QHttpServerResponse result) {
    auto headers = result.headers();
    if (!headers.contains("Cache-Control")) headers.append("Cache-Control", "no-store");
    headers.replaceOrAppend("X-Content-Type-Options", "nosniff");
    headers.replaceOrAppend("Content-Security-Policy", "default-src 'self'; frame-ancestors 'none'; base-uri 'none'");
    result.setHeaders(std::move(headers));
    return result;
}

QHttpServerResponse frameResponse(WebWorkspace::Frame frame) {
    if (frame.payload.isEmpty()) return response(204);
    const bool video=frame.stamp.value("codec","jpeg")=="h264";
    auto result = QHttpServerResponse(video?"video/h264":"image/jpeg", std::move(frame.payload));
    auto headers = result.headers();
    for (const auto& [name,field] : {std::pair{"X-Frame-Sequence","sequence"}, {"X-Frame-Token","token"}, {"X-Sim-Tick","tick"}})
        headers.append(name, QByteArray::fromStdString(frame.stamp.at(field).get<std::string>()));
    if(frame.stamp.contains("snapshot_revision"))
        headers.append("X-Snapshot-Revision",QByteArray::fromStdString(frame.stamp.at("snapshot_revision").get<std::string>()));
    if (frame.stamp.contains("cloud_pass_ms"))
        headers.append("X-Cloud-Pass-Ms",QByteArray::fromStdString(frame.stamp.at("cloud_pass_ms").dump()));
    if (frame.stamp.contains("cloud_field"))
        headers.append("X-Cloud-Field",QByteArray::fromStdString(frame.stamp.at("cloud_field").dump()));
    if (frame.stamp.contains("content_revision"))
        headers.append("X-Content-Revision",QByteArray::fromStdString(frame.stamp.at("content_revision").get<std::string>()));
    for (const auto& [name,field] : {std::pair{"X-Layout-Revision","layout_revision"}, {"X-Camera-Revision","camera_input_revision"}})
        if (frame.stamp.contains(field)) headers.append(name, QByteArray::number(frame.stamp.at(field).get<qint64>()));
    if (frame.stamp.contains("camera_zoom"))
        headers.append("X-Camera-Zoom", QByteArray::number(frame.stamp.at("camera_zoom").get<double>()));
    if (frame.stamp.contains("ground_revision"))
        headers.append("X-Ground-Revision", QByteArray::number(frame.stamp.at("ground_revision").get<qulonglong>()));
    if (frame.stamp.contains("local_lighting_results"))
        headers.append("X-Local-Lighting-Results",QByteArray::fromStdString(frame.stamp.at("local_lighting_results").dump()));
    if (frame.stamp.contains("device_pages"))
        headers.append("X-Device-Pages",QByteArray::fromStdString(frame.stamp.at("device_pages").dump()));
    if (frame.stamp.contains("geometry_pool"))
        headers.append("X-Geometry-Pool",QByteArray::fromStdString(frame.stamp.at("geometry_pool").dump()));
    if (frame.stamp.contains("texture_pool"))
        headers.append("X-Texture-Pool",QByteArray::fromStdString(frame.stamp.at("texture_pool").dump()));
    if (frame.stamp.contains("cell_pick"))
        headers.append("X-Cell-Pick",QByteArray::fromStdString(frame.stamp.at("cell_pick").dump()));
    if (frame.stamp.contains("frame_serial"))
        headers.append("X-Native-Frame",QByteArray::fromStdString(frame.stamp.at("frame_serial").get<std::string>()));
    if (frame.stamp.contains("render_backend"))
        headers.append("X-Render-Backend",QByteArray::fromStdString(frame.stamp.at("render_backend").get<std::string>()));
    if (const auto voxel=frame.stamp.find("native_voxel"); voxel!=frame.stamp.end()) {
        headers.append("X-Video-Path",QByteArray::fromStdString(frame.stamp.value("video_path","host")));
        headers.append("X-Host-Readback-Bytes",QByteArray::number(voxel->value("host_readback_bytes",qulonglong{})));
        headers.append("X-Native-Solid-Instances", QByteArray::number(voxel->at("solid_instances").get<qulonglong>()));
        headers.append("X-Native-Solid-Fallback", QByteArray::number(qulonglong(voxel->at("solid_fallback_objects").size())));
    }
    if (const auto earth=frame.stamp.find("native_earth"); earth!=frame.stamp.end())
        headers.append("X-Earth-Tiles", QByteArray::number(earth->at("tiles").get<qulonglong>()));
    for (const auto& [name,field] : {std::pair{"X-Voxel-Solids","section_objects"},{"X-Voxel-Section","section_target"},
                                    {"X-Section-Pick","section_pick"}})
        if(frame.stamp.contains(field))
            headers.append(name,QByteArray::fromStdString(frame.stamp.at(field).dump(-1,' ',true)));
    if (frame.stamp.contains("radio_validation"))
        headers.append("X-Radio-Validation",QByteArray::fromStdString(frame.stamp.at("radio_validation").dump()).toBase64());
    // Local delivery diagnostics only. Remote hosts require synchronized clocks.
    headers.append("X-Sent-Unix-Ms",QByteArray::number(QDateTime::currentMSecsSinceEpoch()));
    headers.append("X-Render-Ms", QByteArray::number(frame.stamp.value("render_ms", 0.), 'f', 1));
    for(const auto& [name,key]:{std::pair{"X-Gpu-Ms","gpu_ms"},{"X-Render-Readback-Ms","render_readback_ms"}})
        if(frame.stamp.contains(key))headers.append(name,QByteArray::number(frame.stamp.at(key).get<double>(),'f',3));
    for(const auto& [name,key]:{std::pair{"X-Internal-Width","internal_width"},{"X-Internal-Height","internal_height"}})
        if(frame.stamp.contains(key))headers.append(name,QByteArray::number(frame.stamp.at(key).get<unsigned>()));
    headers.append("X-Terrain-Async",frame.stamp.value("terrain_async",false)?"1":"0");
    headers.append("X-Late-Camera",frame.stamp.value("late_camera",false)?"1":"0");
    headers.append("X-Frame-Codec",video?engine::stream::avcCodec:"jpeg");
    if(frame.stamp.contains("surface_slot"))headers.append("X-Video-Slot",QByteArray::number(frame.stamp.at("surface_slot").get<unsigned>()));
    if(frame.stamp.contains("cpu_stages"))
        headers.append("X-Render-Cpu",QByteArray::fromStdString(frame.stamp.at("cpu_stages").dump()));
    if(frame.stamp.contains("first_stage_ms"))
        headers.append("X-First-Stage-Ms",QByteArray::fromStdString(frame.stamp.at("first_stage_ms").dump()));
    headers.append("X-Encode-Ms", QByteArray::number(frame.stamp.value("encode_ms", 0.), 'f', 3));
    if (frame.stamp.value("frame_output", "") == "vulkan_offscreen") {
        headers.append("X-Frame-Output", "vulkan_offscreen");
        if(frame.stamp.contains("render_fenced_ms"))headers.append("X-Render-Fenced-Ms", QByteArray::number(frame.stamp.at("render_fenced_ms").get<double>(), 'f', 2));
        if(frame.stamp.contains("readback_cpu_ms"))headers.append("X-Readback-Cpu-Ms", QByteArray::number(frame.stamp.at("readback_cpu_ms").get<double>(), 'f', 2));
    }
    result.setHeaders(std::move(headers));
    return result;
}

QHttpServerResponse earthChunk(const QString& root, const QString& name, QStringView extension, int maximum) {
    const bool image = name.endsWith(".png");
    if (root.isEmpty() || name.size()!=68 || (!image && !name.endsWith(extension)) ||
        !std::all_of(name.begin(),name.begin()+64,[](QChar c) {
            return (c>=u'0'&&c<=u'9')||(c>=u'a'&&c<=u'f');
        })) throw ApiError{404,"earth_missing","体素地球资源不存在"};
    const auto source=QFileInfo(QDir(root).filePath(name)).canonicalFilePath();
    QFile file(source);
    if (!source.startsWith(root+"/") || !file.open(QIODevice::ReadOnly) || file.size()>maximum)
        throw ApiError{404,"earth_missing","体素地球资源不存在"};
    QHttpServerResponse result(image ? "image/png" : "application/octet-stream",file.readAll());
    auto headers=result.headers();
    headers.append("Cache-Control","private, max-age=31536000, immutable");
    headers.append("ETag",QByteArray("\"")+name.left(64).toLatin1()+'"');
    result.setHeaders(std::move(headers));
    return result;
}

template<class T>
T number(const Json& value) {
    if (value.is_number_unsigned() && value.get<uint64_t>() <= std::numeric_limits<T>::max())
        return T(value.get<uint64_t>());
    if (value.is_string()) {
        const auto& input = value.get_ref<const std::string&>();
        T parsed{};
        const auto result = std::from_chars(input.data(), input.data() + input.size(), parsed);
        if (result.ec == std::errc{} && result.ptr == input.data() + input.size()) return parsed;
    }
    throw ApiError{400, "invalid_counter", "Invalid unsigned counter or identifier"};
}

const Json* findId(const Json& list, const char* key, uint32_t id) {
    for (const auto& entry : list)
        if (entry.value(key, uint32_t(0)) == id) return &entry;
    return nullptr;
}

Json publicProject(Json entry) {
    entry.erase("topic");
    return entry;
}
}

struct SimulationService::MonitorStream {
    QHttpServerResponder responder;
    bool brief=false,control=false,urgent=true;
    Clock::time_point deadline=Clock::now()+18s;
    size_t bytes=0;
    void finish() {
        if(!responder.isResponseCanceled())responder.writeEndChunked(": end\n\n");
    }
};

static QByteArray avcRecord(const QHttpServerResponse& result) {
    const auto headers=result.headers();
    Json fields=Json::object();
    for(qsizetype i=0;i<headers.size();++i) {
        const auto name=headers.nameAt(i);
        if(name.startsWith(QLatin1StringView("x-"),Qt::CaseInsensitive))
            fields[std::string(name.data(),name.size())]=headers.valueAt(i).toByteArray().toStdString();
    }
    const auto metadata=QByteArray::fromStdString(fields.dump());
    const auto payload=result.data();
    QByteArray record(engine::stream::prefixSize,Qt::Uninitialized);
    qToBigEndian<quint32>(metadata.size(),record.data());
    qToBigEndian<quint32>(payload.size(),record.data()+4);
    record.append(metadata);
    record.append(payload);
    return record;
}

struct SimulationService::FrameWait {
    QByteArray after;
    Clock::time_point deadline;
    QHttpServerResponder responder;
    bool video=false;
    size_t packets=0,bytes=0;

    // Short bounded bursts avoid a request per frame while limiting the
    // amount Qt can enqueue for a slow receiver. Each record is self-contained.
    bool deliver(QHttpServerResponse result) {
        if(responder.isResponseCanceled())return true;
        if(video&&result.statusCode()==Status::Ok&&result.headers().value("X-Frame-Codec")==engine::stream::avcCodec) {
            if(!packets) {
                QHttpHeaders headers;
                headers.append("Content-Type",engine::stream::mediaType);
                headers.append("Cache-Control","private, no-store");
                headers.append("X-Accel-Buffering","no");
                responder.writeBeginChunked(headers);
            }
            const auto headers=result.headers();
            after=headers.value("X-Frame-Token").toByteArray();
            auto record=avcRecord(result);
            bytes+=size_t(record.size());
            if(++packets>=engine::stream::maxBurstFrames||bytes>=engine::stream::burstByteThreshold||Clock::now()>=deadline) {
                responder.writeEndChunked(record);
                return true;
            }
            responder.writeChunk(record);
            return false;
        }
        if(packets)responder.writeEndChunked({});
        else {
            auto headers=result.headers();
            headers.append("X-Frame-Wait","1");
            result.setHeaders(std::move(headers));
            responder.sendResponse(noCache(std::move(result)));
        }
        return true;
    }
};

struct SimulationService::SurfaceWait {
    std::string run, generation;
    QByteArray after;
    Clock::time_point deadline;
    QHttpServerResponder responder;
};

struct SimulationService::Run {
    // Control may move to another participant. Admission stays charged to the creator.
    std::string account,creator;
    std::map<std::string,uint32_t> applications;
    std::string successor;
    std::string id, project, publishedRevision, layoutSnapshotId, generation, pendingJob, startOwner;
    QString topic, directory, checkpoint;
    Json status, demand, initialLayout = Json::object();
    std::string scenario,scenarioName;
    void labelWorld(Json& out)const{
        if(scenario.empty())return;
        out["scenario_id"]=scenario;
        out["scenario_name"]=scenarioName;
    }
    std::set<std::string> excluded; // Explicit seat revocation also blocks self-rejoin.
    Json browserSurface, lastAck;
    mutable Json metrics;
    mutable std::string metricsGeneration,metricsState;
    mutable Clock::time_point metricsDeadline{};
    RunHistory history;
    std::map<std::string,uint32_t> seats; // 0 = observer, otherwise one delegated platform
    // Independent operator overrides take precedence over the platform driver.
    std::map<uint32_t,std::string> operators;
    bool operates(const std::string& user)const{
        return std::any_of(operators.begin(),operators.end(),[&](const auto& e){return e.second==user;});
    }
    uint64_t seatRevision=0;
    bool checkpointDirty=false;
    QString committedPin;
    uint64_t committedSeats=0;
    bool committedStop=false;
    std::string parentArchive;
    bool visible(const std::string& user)const{return user==account||seats.contains(user);}
    bool canDrive(const std::string& user,uint32_t platform)const{
        if(!platform)return user==account;
        for(const auto& [guest,id]:seats)if(platform==id)return guest==user;
        return user==account;
    }
    bool canOperate(const std::string& user,uint32_t id)const{
        if(!status.contains("equipment"))return false;
        const auto* equipment=findId(status.at("equipment"),"id",id);
        if(!equipment||!equipment->contains("acquisition"))return false;
        auto assigned=operators.find(id);
        return assigned!=operators.end()?assigned->second==user:canDrive(user,equipment->value("platform_id",0u));
    }
    Json controlStatus(const std::string& user)const{
        const bool host=account==user;
        Json result={{"role",host?"owner":seats.at(user)?"pilot":operates(user)?"operator":"observer"},
                     {"owner",account},{"revision",seatRevision}};
        if(host){
            result["members"]=seats;
            result["available"]=Json::array();
            if(status.contains("prescribed_controls"))for(const auto& item:status.at("prescribed_controls").items())
                result["available"].push_back(item.key());
        }
        return result;
    }
    Json forViewer(Json status,const std::string& user)const{
        status["access"]=controlStatus(user);
        status["events"]=history.tail(12);
        status["parent_archive"]=parentArchive;
        if(status.contains("equipment"))for(auto& unit:status["equipment"])
            if(unit.contains("acquisition"))unit["can_operate"]=canOperate(user,unit.at("id").get<uint32_t>());
        if(status.contains("prescribed_controls")){
            auto& controls=status.at("prescribed_controls");
            for(auto it=controls.begin();it!=controls.end();)
                if(!canDrive(user,number<uint32_t>(it.key())))it=controls.erase(it);
                else ++it;
        }
        if(user!=account){
            Json allowed=Json::object();
            for(auto field:{"run_id","generation_id","project_id","published_revision_id","clock","fixed_step_s",
                    "platforms","equipment","prescribed_controls","initialized","state","geo_anchor","access","events","local_cloud","lifecycle","scenario_id","scenario_name","world_weather","resource_summary"})
                if(status.contains(field))allowed[field]=status.at(field);
            return allowed;
        }
        return status;
    }
    QDateTime browserSurfaceModified, statusModified;
    qint64 statusBytes=-1;
    qint64 browserSurfaceSize = -1;
    std::unique_ptr<QTemporaryDir> cloudStorage;
    scheduling::Ticket ticket;
    process::Launch launch;
    process::Child process;
    QStringList startArguments;
    struct QueuedCommand { std::string job, lease; Json message; };
    std::deque<QueuedCommand> queued;
    uint64_t seq = 0;
    Clock::time_point deadline, enqueued;
    int64_t queueMs = 0;
    bool recovered = false, coastalPreview = false;

    std::string phase()const{
        return !startArguments.isEmpty()?"queued":status.value("state","loading");
    }
    bool durable()const{
        return !committedPin.isEmpty()&&!status.contains("persistence_error");
    }
    bool canRecover(){
        const auto state=phase();
        return (state=="fault"||state=="stopped")&&pendingJob.empty()&&queued.empty()&&
            !process.running()&&QFileInfo::exists(checkpoint);
    }
    Json lifecycle()const{
        return {{"phase",phase()},{"restored",recovered},{"durable",durable()},
            {"checkpoint_tick",status.value("recovery_tick",uint64_t{})},
            {"checkpoint_pending",checkpointDirty||phase()=="running"||!pendingJob.empty()}};
    }
    bool send(const Json& request) {
        return process.running()&&process.send(request.dump()+"\n");
    }
};

SimulationService::SimulationService(QString root, QString web, QString catalogFile)
    : root_(std::move(root)), web_(QDir(root_).absoluteFilePath(web)),
      catalogFile_(catalogFile.isEmpty()
          ? (QDir(root_).exists("config/service/kaikoura-projects.json")
              ? QStringLiteral("config/service/kaikoura-projects.json") : QStringLiteral("config/service/projects.json"))
          : std::move(catalogFile)),
      models_(std::make_unique<ModelLibrary>(root_)),
      maxWorldWorkers_(configuredSlots("VSGRAYSIM_WORLD_WORKERS", 4, 16)),
      maxConcurrentLoads_(std::min(configuredSlots("VSGRAYSIM_WORLD_LOADS", 1, 16), maxWorldWorkers_)),
      maxRunRecords_(maxWorldWorkers_ + configuredSlots("VSGRAYSIM_WAITING_RUNS", 8, 32)),
      scheduler_(scheduling::ResourceScheduler::localLimits(maxWorldWorkers_,maxConcurrentLoads_)),
      workspace_(std::make_unique<WebWorkspace>(root_, cache_.path(), *models_,scheduler_)) {
    auto configuration = http_.configuration();
    configuration.setMaximumUrlSize(2048);
    configuration.setMaximumBodySize(24 * 1024 * 1024);
    configuration.setMaximumConnections(128);
    http_.setConfiguration(configuration);
    http_.setMissingHandler(this, [this](const auto& request, auto& responder) {
        auto answer = handle(request);
        // dispatch() validates Host, Origin, method and session before upgrading
        // this response to a bounded, account-scoped server-sent event stream.
        if(answer.statusCode()==Status::NoContent && request.method()==Method::Get &&
           request.url().path()=="/api/v1/monitor/stream"){
            const auto id=request.value("X-Client-Id").toStdString();
            if(auto old=monitors_.find(id);old!=monitors_.end())old->second->finish();
            QHttpHeaders headers;
            headers.append("Content-Type","text/event-stream");
            headers.append("Cache-Control","private, no-store");
            headers.append("X-Accel-Buffering","no");
            responder.writeBeginChunked(headers);
            monitors_[id]=std::make_unique<MonitorStream>(MonitorStream{std::move(responder),request.query().queryItemValue("view")=="workspace",request.query().queryItemValue("view")=="control"});
            return;
        }
        const bool video=request.value("X-Video-Stream")=="1";
        if ((answer.statusCode()==Status::NoContent || (video&&answer.statusCode()==Status::Ok)) &&
            request.method()==Method::Get && request.value("X-Wait-For-Frame")=="1") {
            const auto parts=request.url().path().split('/');
            if (parts.size()==6 && parts[1]=="api" && parts[2]=="v1" && parts[3]=="views" && parts[5]=="frame") {
                const auto owner=request.value("X-Client-Id").toStdString();
                const auto key=std::pair{owner,parts[4].toStdString()};
                if(auto current=frameWaiters_.find(key);current!=frameWaiters_.end()) {
                    current->second->deliver(response(204));
                    frameWaiters_.erase(current);
                }
                auto pending=std::make_unique<FrameWait>(FrameWait{
                    request.value("X-After-Frame"),Clock::now()+900ms,std::move(responder),video});
                if(answer.statusCode()==Status::NoContent||!pending->deliver(std::move(answer)))
                    frameWaiters_[key]=std::move(pending);
                return;
            }
        }
        if (answer.statusCode() == Status::NoContent && request.method() == Method::Get &&
            request.value("X-Wait-For-Surface") == "1") {
            const auto parts=request.url().path().split('/');
            if (parts.size()==7 && parts[3]=="runs" && parts[5]=="earth") {
                const auto owner=request.value("X-Client-Id").toStdString();
                if (auto current=surfaceWaiters_.find(owner);current!=surfaceWaiters_.end())
                    current->second->responder.sendResponse(std::move(answer));
                surfaceWaiters_[owner]=std::make_unique<SurfaceWait>(SurfaceWait{
                    parts[4].toStdString(),parts[6].toStdString(),request.value("X-After-Surface"),
                    Clock::now()+900ms,std::move(responder)});
                return;
            }
        }
        responder.sendResponse(std::move(answer));
    });
    workspace_->setFrameNotification([this] { flushFrameWaiters(); });
    connect(&timer_, &QTimer::timeout, this, [this] { poll(); });
}

WebWorkspace& SimulationService::workspaceFor(const std::string& account) {
    if (account.empty()) return *workspace_;
    auto& space=spaces_[account];
    if (!space.workspace) {
        const auto name=QString::fromStdString(account);
        space.models=std::make_unique<ModelLibrary>(root_,name);
        space.workspace=std::make_unique<WebWorkspace>(root_,cache_.path(),*space.models,scheduler_,name);
        space.workspace->shareRunRenderers(*workspace_);
        space.workspace->setFrameNotification([this]{flushFrameWaiters();});
    }
    return *space.workspace;
}

SimulationService::~SimulationService() {
    timer_.stop();
    monitors_.clear();
    frameWaiters_.clear();
    surfaceWaiters_.clear();
    spaces_.clear();
    workspace_.reset();
    std::set<std::string> suspending;
    for(auto& [id,r]:runs_){
        if(!stateRoot_.isEmpty()&&r->status.value("initialized",false)&&r->status.value("state","")!="stopped"&&
           (r->checkpointDirty||!r->pendingJob.empty()||r->status.value("running",false))&&
           r->send({{"command","suspend_service"},{"generation",r->generation}}))suspending.insert(id);
        else r->process.closeInput();
    }
    const auto deadline=Clock::now()+20s;
    for(const auto& id:suspending){
        auto& r=*runs_.at(id);
        while(r.process.running()&&Clock::now()<deadline)QThread::msleep(20);
        r.process.closeInput();
        const auto finalStatus=readJson(r.directory+"/status.json");
        if(finalStatus.is_object()&&finalStatus.value("generation","")==r.generation&&finalStatus.contains("recovery_checkpoint")){
            r.status=finalStatus;
            r.checkpoint=QString::fromStdString(finalStatus.at("recovery_checkpoint").get<std::string>());
            persist(r);
        }
    }
    for(auto& [id,run]:runs_)run->process.stop(2000);
}

QTcpSocket* SimulationService::StreamServer::nextPendingConnection() {
    auto* client = QTcpServer::nextPendingConnection();
    // HTTP chunk headers and the last bytes of a video packet must not wait
    // for a delayed ACK before the decoder can consume the complete frame.
    if (client) client->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    return client;
}

quint16 SimulationService::listen(quint16 port) {
    try { accounts_.load(qEnvironmentVariable("VSGRAYSIM_ACCOUNTS_FILE")); }
    catch (const std::exception&) { qCritical("Invalid VSGRAYSIM_ACCOUNTS_FILE"); return 0; }
    accountSlots_ = accounts_.size()>1
        ? std::min(maxWorldWorkers_,configuredSlots("VSGRAYSIM_ACCOUNT_WORKERS",std::max<size_t>(1,maxWorldWorkers_-1),16))
        : maxWorldWorkers_;
    const auto root = QFileInfo(root_).canonicalFilePath();
    const auto catalog = QFileInfo(QDir(root_).filePath(catalogFile_)).canonicalFilePath();
    if (root.isEmpty() || !catalog.startsWith(root + "/")) return 0;
    const auto published = readJson(catalog);
    if (!published.is_object() || published.value("format", "") != std::string("vsgraysim-service-projects-v1") ||
        !published.contains("projects") || !published["projects"].is_array()) return 0;
    std::set<std::pair<std::string, std::string>> versions;
    for (const auto& item : published.at("projects")) {
        if (!item.is_object() || !item.contains("project_id") || !item["project_id"].is_string() ||
            !item.contains("published_revision_id") || !item["published_revision_id"].is_string() ||
            !item.contains("name") || !item["name"].is_string() || !item.contains("topic") || !item["topic"].is_string())
            return 0;
        if (!versions.emplace(item.at("project_id").get<std::string>(), item.at("published_revision_id").get<std::string>()).second)
            return 0;
        const auto relative = QString::fromStdString(item.at("topic").get<std::string>());
        const auto file = QFileInfo(QDir(root_).filePath(relative)).canonicalFilePath();
        if (!file.startsWith(root + "/") ||
            (!file.endsWith(".vtopic.json") && !file.endsWith(".vsimscene"))) return 0;
    }
    catalog_ = published.at("projects");
    // A standalone service owns the whole catalogue. In a cluster only the
    // declared host may start a scenario, even while another node is down.
    const auto node=qEnvironmentVariable("VSGRAYSIM_NODE_ID","local").toStdString();
    try {
        lobby_.clear();
        std::set<std::string> ids;
        for (auto scenario:published.value("scenarios",Json::array())) {
            const auto id=scenario.at("scenario_id").get<std::string>();
            if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_")!=std::string::npos
                || !ids.insert(id).second || scenario.at("access")!="participants"
                || !versions.contains({scenario.at("project_id").get<std::string>(),scenario.at("published_revision_id").get<std::string>()}))
                return 0;
            if(node!="local" && scenario.at("host_node")!=node)continue;
            const auto path=QFileInfo(QDir(root_).filePath(QString::fromStdString(scenario.at("plan").get<std::string>()))).canonicalFilePath();
            if(!path.startsWith(root+"/"))return 0;
            scenario["plan"]=readJson(path);
            if(scenario.at("plan").at("format")!="scene-deployment-v1" || !scenario.at("name").is_string()
                || !scenario.at("environment").at("weather").contains("initial") ||
                !scenario.at("environment").contains("utc_origin"))return 0;
            lobby_.emplace(id,std::move(scenario));
        }
    }catch(const std::exception& e){qCritical("Invalid scenario catalogue: %s",e.what());return 0;}
    if (!cache_.isValid() || !socket_.listen(QHostAddress::LocalHost, port) || !http_.bind(&socket_)) return 0;
    // Anonymous ephemeral ports are also used by independent preview processes.
    if((accounts_.enabled()||port||!qEnvironmentVariableIsEmpty("VSGRAYSIM_STATE_DIR"))&&!restoreRuns(catalog,node))return 0;
    timer_.start(75);
    return socket_.serverPort();
}

QHttpServerResponse SimulationService::handle(const QHttpServerRequest& request) {
    auto result = [&]() -> QHttpServerResponse {
        try {
            const auto host = request.value("Host");
            const auto port = QByteArray::number(socket_.serverPort());
            if (host != "127.0.0.1:" + port && host != "localhost:" + port)
                throw ApiError{403, "invalid_host", "Use the local service address"};
            const auto origin = request.value("Origin");
            if ((!origin.isEmpty() && origin != "http://" + host) ||
                request.value("Sec-Fetch-Site") == "cross-site")
                throw ApiError{403, "invalid_origin", "Only same-origin requests are accepted"};
            return dispatch(request);
        } catch (const ApiError& error) {
            return response(error.status, {{"code", error.code}, {"message", error.message}, {"request_id", uniqueId()}});
        } catch (const WorkspaceError& error) {
            return response(error.status, {{"code", error.code}, {"message", error.message}, {"request_id", uniqueId()}});
        } catch (const Json::exception&) {
            return response(400, {{"code", "invalid_request"}, {"message", "Missing or invalid request field"}, {"request_id", uniqueId()}});
        } catch (const std::exception&) {
            return response(500, {{"code", "workspace_error"}, {"message", "无法读取场景或准备工作区"}, {"request_id", uniqueId()}});
        }
    }();
    return noCache(std::move(result));
}

QHttpServerResponse SimulationService::dispatch(const QHttpServerRequest& request) {
    const auto method = request.method();
    const auto path = request.url().path();
    if (method==Method::Get && path.startsWith("/model-thumbnails/")) {
        QFile file(models_->thumbnail(path.mid(18).toStdString()));
        if (file.open(QIODevice::ReadOnly) && file.size()<=2*1024*1024)
            return QHttpServerResponse(QMimeDatabase().mimeTypeForFile(file.fileName()).name().toUtf8(),file.readAll());
        throw ApiError{404,"not_found","找不到资产预览图"};
    }
    if (!path.startsWith("/api/v1/")) {
        QString relative = path.mid(1);
        if (path == "/" || path == "/workspace") relative = "workspace.html";
        else if (path == "/design" || path == "/models") relative = "index.html";
        else if (path == "/simulation") relative = "simulation.html";
        else if (path == "/display") relative = "display.html";
        else if (path == "/manager") relative = "manager.html";
        const auto asset = QFileInfo(QDir(web_).filePath(relative)).canonicalFilePath();
        const auto root = QFileInfo(web_).canonicalFilePath();
        if (method == Method::Get && !root.isEmpty() && asset.startsWith(root + "/") &&
            (relative == "workspace.html" || relative == "index.html" || relative == "simulation.html" || relative == "display.html" || relative == "manager.html" || relative.startsWith("assets/"))) {
            QFile file(asset);
            if (file.open(QIODevice::ReadOnly) && file.size() <= 8 * 1024 * 1024)
                return QHttpServerResponse(QMimeDatabase().mimeTypeForFile(asset).name().toUtf8(), file.readAll());
        }
        throw ApiError{404, "not_found", "Resource not found"};
    }
    const auto parts = path.mid(8).split('/');
    const auto first = parts[0];
    auto client = request.value("X-Client-Id").toStdString();
    auto session = sessions_.find(client);
    if (session != sessions_.end() && session->second.expiry <= Clock::now()) session = sessions_.end();
    if (session != sessions_.end()) session->second.expiry = Clock::now() + sessionDuration;

    if (first == "sessions" && parts.size() == 1 && method == Method::Post) {
        poll();
        if (sessions_.size() >= 64) throw ApiError{429, "session_limit", "Too many active client sessions"};
        const auto id = uniqueId();
        const auto config=request.body().isEmpty()?Json::object():bodyOf(request);
        const auto kind=config.value("client_kind",std::string());
        const auto author = kind == "browser" ? "B/S" : kind == "qt" ? "Qt" : "API";
        const auto identity=accounts_.identify(request.value("Authorization"));
        if(!identity) throw ApiError{401,"account_required","请输入有效的仿真访问令牌"};
        Session opened{Clock::now() + sessionDuration, {},std::string(author) + " · " + id.substr(0,6),*identity};
        if(config.contains("instrument")){
            const auto& pin=config.at("instrument");
            opened.instrumentRun=pin.at("run_id").get<std::string>();
            opened.instrumentGeneration=pin.at("generation_id").get<std::string>();
            opened.instrumentId=number<uint32_t>(pin.at("equipment_id"));
            const auto r=runs_.find(opened.instrumentRun);
            if(r==runs_.end()||!r->second->visible(*identity))
                throw ApiError{403,"instrument_scope","无法访问该装备所在的仿真"};
            const auto& run=*r->second;
            const auto* unit=run.status.contains("equipment")?findId(run.status.at("equipment"),"id",opened.instrumentId):nullptr;
            if(!opened.instrumentId||!unit||run.generation!=opened.instrumentGeneration)
                throw ApiError{409,"instrument_changed","仿真实例或装备已变更，请从平台重新打开"};
            opened.instrumentPlatform=unit->at("platform_id").get<uint32_t>();
            if(pin.contains("platform_id")&&pin.at("platform_id")!=opened.instrumentPlatform)
                throw ApiError{409,"instrument_changed","挂载平台已变更，请重新打开"};
        }
        sessions_.emplace(id,std::move(opened));
        const auto node=qEnvironmentVariable("VSGRAYSIM_NODE_ID","local").toStdString();
        return response(201, {{"client_id", id},{"account",*identity},{"node",node}});
    }
    if (first == "capabilities" && parts.size() == 1 && method == Method::Get)
        return response(200, {{"api_version", "1"}, {"deployment", "localhost"},
            {"features", {{"account_isolation",accounts_.enabled()},{"multi_run", true}, {"run_control", true}, {"platform_telemetry", true},
                          {"shared_run_control", true}, {"world_lobby", !lobby_.empty()||!stateRoot_.isEmpty()}, {"lobby_publications",!stateRoot_.isEmpty()}, {"seat_coordination",true}, {"draft_edit", true}, {"live_view", workspace_->available()}, {"avc_stream",workspace_->available()},
                          {"shared_drafts", true}, {"layout_publications", true}, {"local_worker_queue", true},
                          {"distributed_workers", !qEnvironmentVariableIsEmpty("VSGRAYSIM_MEASUREMENT_HUB")}, {"equipment_task_control",true}, {"monitor_stream",true},{"director_status",true},{"runtime_weather",true},{"measurement_partitions", true}, {"radio_models", true},
                          {"web_voxel_earth", !qEnvironmentVariableIsEmpty("VSGRAYSIM_WEB_EARTH_ROOT") &&
                              QFileInfo(QDir(qEnvironmentVariable("VSGRAYSIM_WEB_EARTH_ROOT")).filePath("manifest.json")).isFile()},
                          {"frozen_view", false}, {"webrtc", ViewportPeer::available()}, {"continuous_platform_input", false}}},
            {"models", Json::array()}, {"limits", {{"max_active_runs", maxWorldWorkers_},
                {"max_concurrent_world_loads", maxConcurrentLoads_}, {"max_run_records", maxRunRecords_}}},
            {"equipment_previews", {"visible", "infrared", "navigation", "depth_sounder", "radar"}},
            {"equipment_command_ids", {"set_acquisition","set_receiver"}},{"platform_command_ids", {"set_prescribed_course","set_drive"}}});
    if (session == sessions_.end()) throw ApiError{401, "session_required", "Open a client session"};
    const auto account=session->second.account;
    const auto& pin=session->second;
    if(pin.instrumentId){
        // Allow-list routes before workspace, world and renderer dispatch. Lease
        // renewal/deletion still verifies ownership in the common handler.
        const bool get=method==Method::Get, post=method==Method::Post;
        bool allowed=(first=="sessions"&&method==Method::Delete&&parts.size()==2&&parts[1].toStdString()==client)||
            (first=="leases"&&((parts.size()==2&&method==Method::Delete)||(parts.size()==3&&post&&parts[2]=="renew")));
        if(first=="jobs"&&get&&parts.size()==2){
            const auto job=jobs_.find(parts[1].toStdString());
            allowed=job!=jobs_.end()&&job->second.value("run_id","")==pin.instrumentRun&&
                job->second.value("generation_id","")==pin.instrumentGeneration&&
                job->second.value("equipment_id","")==std::to_string(pin.instrumentId);
        }
        if(first=="runs"&&parts.size()>=2&&parts[1].toStdString()==pin.instrumentRun){
            const auto r=runs_.find(pin.instrumentRun);
            if(r==runs_.end()||!r->second->visible(account))
                throw ApiError{403,"instrument_scope","装备所属会话已关闭"};
            const auto& run=*r->second;
            const auto* unit=run.status.contains("equipment")?findId(run.status.at("equipment"),"id",pin.instrumentId):nullptr;
            if(run.generation!=pin.instrumentGeneration||!unit||unit->value("platform_id",0u)!=pin.instrumentPlatform)
                throw ApiError{409,"instrument_changed","仿真实例或挂载关系已变更，请重新打开"};
            const auto id=QString::number(pin.instrumentId);
            allowed=(get&&(parts.size()==2||(parts.size()==3&&parts[2]=="equipment")||
                        (parts.size()==6&&parts[2]=="display"&&parts[5]==id)))||
                (post&&parts.size()==5&&parts[2]=="equipment"&&parts[3]==id&&parts[4]=="commands");
            if(post&&parts.size()==3&&parts[2]=="leases"){
                const auto data=bodyOf(request);
                const auto kind=data.value("kind","");
                allowed=(kind=="equipment_data"||kind=="equipment_control")&&data.contains("equipment_id")&&
                    number<uint32_t>(data.at("equipment_id"))==pin.instrumentId;
            }
        }
        if(!allowed)throw ApiError{403,"instrument_scope","装备窗口只能订阅和操作当前装备"};
    }
    auto& workspace=workspaceFor(account);
    auto& models=account.empty()?*models_:*spaces_.at(account).models;
    if(first=="archives"&&method==Method::Delete&&parts.size()==2){
        const auto id=parts.at(1).toStdString();
        const auto dir=RunArchives::path(account,id);
        if(!RunArchives::read(dir).is_object())throw ApiError{404,"archive_missing","找不到实验记录"};
        for(const auto& [_,r]:runs_)if(r->account==account&&r->parentArchive==id&&
            (!r->startArguments.isEmpty()||r->status.value("state","")=="loading"))
            throw ApiError{409,"branch_loading","分支正在加载，稍后再试"};
        if(!QDir(dir).removeRecursively())throw ApiError{503,"archive_delete_failed","无法删除实验归档"};
        return response(204);
    }
    if(first=="archives" && method==Method::Get){
        if(parts.size()==1)return response(200,{{"archives",RunArchives::list(account)}});
        if(parts.size()==2){
            const auto dir=RunArchives::path(account,parts[1].toStdString());
            const auto meta=RunArchives::read(dir);
            if(meta.is_object())return response(200,{{"archive",meta},{"timeline",RunArchives::read(dir,"timeline")}});
        }
        throw ApiError{404,"archive_missing","找不到实验记录"};
    }
    if (first=="monitor" && method==Method::Get) {
        if(parts.size()==1)return response(200,monitorSnapshot(account));
        if(parts.size()==2 && parts[1]=="stream")return response(204);
    }
    if (first == "scheduler" && parts.size() == 1 && method == Method::Get)
        return response(200, schedulerStatus(account));

    if (first=="radio" && parts.size()==2) {
        if (parts[1]=="models" && method==Method::Get) return response(200,radio::modelCatalog());
        if (parts[1]=="evaluate" && method==Method::Post) {
            try {
                return response(200,radio::evaluateProduct(bodyOf(request, 1024 * 1024)));
            } catch (const std::invalid_argument&) {
                throw ApiError{400,"invalid_radio_request","Expected a valid radio-model-request-v1 batch"};
            }
        }
    }

    if (first == "earth" && method == Method::Get) {
        const auto configured = qEnvironmentVariable("VSGRAYSIM_WEB_EARTH_ROOT");
        if (configured.isEmpty()) throw ApiError{404,"earth_unpublished","体素地球瓦片包尚未发布"};
        const auto root = QFileInfo(configured).canonicalFilePath();
        if (!root.isEmpty() && parts.size()==2 && parts[1]=="manifest") {
            QFile file(QDir(root).filePath("manifest.json"));
            if (file.open(QIODevice::ReadOnly) && file.size()<=8*1024*1024)
                return QHttpServerResponse("application/json",file.readAll());
        }
        if (!root.isEmpty() && parts.size()==3 && parts[1]=="chunks")
            return earthChunk(root+"/chunks",parts[2],u".vxt",8*1024*1024);
        throw ApiError{404,"earth_missing","体素地球资源不存在"};
    }

    if (first == "sessions" && parts.size() == 2 && method == Method::Delete && parts[1].toStdString() == client) {
        sessions_.erase(session);
        workspace.close(client);
        poll();
        return response(204);
    }
    const auto findTopic = [&](const std::string& project, const Json& revision) -> QString {
        for (const auto& entry : catalog_) {
            if (entry.at("project_id") == project && entry.at("published_revision_id") == revision)
                return QDir(root_).filePath(QString::fromStdString(entry.at("topic").get<std::string>()));
        }
        throw ApiError{404, "revision_not_found", "场景版本不存在"};
    };
    if(first=="collaborations"&&method==Method::Get){
        auto invitations=Json::array();
        for(const auto& [key,group]:editors_)if(group.members.contains(account)){
            const auto& [host,project,revision]=key;
            invitations.push_back({{"owner",host},{"project",project},{"revision",revision}});
        }
        return response(200,{{"invitations",invitations}});
    }
    if(first=="projects"&&parts.size()==3&&parts[2]=="editors"&&!account.empty()){
        const auto project=parts[1].toStdString();
        const auto revision=request.query().queryItemValue("revision",QUrl::FullyDecoded).toStdString();
        findTopic(project,revision);
        auto& group=editors_[{account,project,revision}];
        if(method==Method::Post){
            const auto data=bodyOf(request);
            const auto editor=data.at("account").get<std::string>();
            if(!accounts_.contains(editor)||account==editor)throw ApiError{400,"unknown_account","请输入同一服务的其他账号"};
            if(data.at("expected_revision")!=group.revision)throw ApiError{409,"editors_changed","成员已更新，请刷新后再操作"};
            if(data.at("allow").get<bool>()){
                if(group.members.size()>=16)throw ApiError{409,"editors_limit","协作成员达到上限"};
                group.members.insert(editor);
            }else{
                group.members.erase(editor);
                const auto key=Json::array({account,project,revision}).dump();
                for(auto& [id,s]:sessions_)if(s.account==editor&&s.sharedView==key){
                    workspaceFor(editor).close(id);
                    s.sharedView.clear();
                }
            }
            ++group.revision;
        }else if(method!=Method::Get)throw ApiError{405,"unsupported","仅允许查询或修改成员"};
        return response(200,{{"revision",group.revision},{"members",group.members}});
    }
    const auto checkEditor=[&](const std::string& host,const std::string& project,const std::string& revision){
        const auto it=editors_.find({host,project,revision});
        if(it==editors_.end()||!it->second.members.contains(account))
            throw ApiError{403,"editor_required","工程位置编辑授权已失效"};
    };
    if (first == "models") {
        if (parts.size() == 1 && method == Method::Get) return response(200, {{"models",models.list()}});
        if (parts.size() == 1 && method == Method::Post) {
            if (request.value("Content-Type") != "model/gltf-binary")
                throw ApiError{415,"model_format","请上传自包含 GLB 文件"};
            return response(201,models.importGlb(request.body()));
        }
        if (parts.size() == 2 && method == Method::Get) return response(200,models.get(parts[1].toStdString()));
        if (parts.size() == 2 && method == Method::Put)
            return response(200,models.update(parts[1].toStdString(),bodyOf(request)));
    }
    if (first == "projects" && parts.size() == 3 && parts[2] == "layout-plan" && method == Method::Post) {
        const auto project = parts[1].toStdString();
        const auto revision = request.query().queryItemValue("revision", QUrl::FullyDecoded).toStdString();
        const auto layout = workspace.layout(findTopic(project,revision),project,revision);
        const auto body = bodyOf(request);
        if (body.at("expected_revision") != layout.at("revision"))
            throw ApiError{409,"layout_conflict","草稿已更新，请重新读取"};
        const auto instruction = QString::fromStdString(body.at("instruction").get<std::string>()).trimmed();
        if (instruction.size() > 4096) throw ApiError{400,"plan_length","指令过长"};
        Json plan;
        try {
            if (project=="kaikoura" && (instruction=="凯库拉六人协同" || instruction=="飞机雷达示例" || instruction=="船舶雷达示例" || instruction=="多速率仿真示例")) {
                const auto file=instruction=="凯库拉六人协同"?"kaikoura-six.json":instruction=="多速率仿真示例"?"kaikoura-multirate.json":instruction=="飞机雷达示例"?"kaikoura-wing.json":"kaikoura-ship.json";
                plan=readJson(QDir(root_).filePath("config/deployment/"+QString::fromLatin1(file)));
                if (!plan.is_object()) throw ApiError{503,"sample_missing","凯库拉示例文件缺失"};
            } else if (instruction.startsWith('{')) plan = scene_deployment::parse(instruction.toStdString());
            else {
                const auto simple = scene_deployment::simplePlan(instruction.toStdString(),body.value("selected",std::string()));
                if (!simple)
                    throw ApiError{400,"plan_instruction","请用“添加 skywalker-x8 到 (东, 上, 南) 米”、选中目标后输入“移动到 (东, 上, 南) 米”，或输入部署 JSON"};
                plan = *simple;
            }
        } catch (const std::logic_error&) {
            throw ApiError{400,"invalid_plan","智能部署方案无效，请检查型号、目标编号和坐标"};
        }
        const auto preview = workspace.previewDeployment(layout,plan);
        return response(200,{{"expected_revision",layout.at("revision")},{"positions",preview.at("positions")},{"plan",preview.at("preview_plan")}});
    }
    if (first == "projects" && parts.size() == 3 && parts[2] == "layout") {
        const auto project = parts[1].toStdString();
        const auto revision = request.query().queryItemValue("revision", QUrl::FullyDecoded).toStdString();
        const auto topic = findTopic(project, revision);
        if(request.query().hasQueryItem("owner")){
            const auto host=request.query().queryItemValue("owner",QUrl::FullyDecoded).toStdString();
            checkEditor(host,project,revision);
            auto& source=workspaceFor(host);
            Json layout;
            if(method==Method::Get)layout=source.layout(topic,project,revision);
            else if(method==Method::Put){
                const auto updates=bodyOf(request);
                if(!updates.contains("position_updates")||!updates.contains("expected_revision")||updates.size()!=2)
                    throw ApiError{403,"positions_only","协作者仅可提交位置变更"};
                layout=source.save(topic,project,revision,updates,account+" · "+session->second.author);
            }else throw ApiError{405,"unsupported","仅允许读取和提交坐标"};
            Json result=Json::object();
            for(auto field:{"project_id","published_revision_id","revision","objects","positions","geo_anchor","last_edit","environment"})
                if(layout.contains(field))result[field]=layout.at(field);
            return response(200,result);
        }
        if (method == Method::Get) return response(200, workspace.layout(topic, project, revision));
        if (method == Method::Put) return response(200, workspace.save(topic, project, revision, bodyOf(request), session->second.author));
    }
    if (first == "projects" && parts.size() >= 3 && parts.size() <= 4 &&
        (parts[2] == "layout-history" || parts[2] == "layout-restore" || parts[2] == "layout-publications")) {
        const auto project = parts[1].toStdString();
        const auto query = request.query();
        const auto revision = query.queryItemValue("revision", QUrl::FullyDecoded).toStdString();
        const auto topic = findTopic(project, revision);
        if (parts[2] == "layout-history" && method == Method::Get) {
            if (parts.size() == 4)
                return response(200, workspace.historicalLayout(topic, project, revision,
                                                                  number<uint64_t>(parts[3].toStdString())));
            const auto before = query.queryItemValue("before", QUrl::FullyDecoded).toStdString();
            return response(200, workspace.history(topic, project, revision,
                before.empty() ? std::nullopt : std::optional{number<uint64_t>(before)}));
        }
        if (parts[2] == "layout-restore" && parts.size() == 3 && method == Method::Post)
            return response(200, workspace.restoreLayout(topic, project, revision, bodyOf(request), session->second.author));
        if (parts[2] == "layout-publications") {
            if (parts.size() == 4 && method == Method::Get)
                return response(200, workspace.publishedLayout(topic, project, revision, parts[3].toStdString()));
            if (parts.size() == 3 && method == Method::Get)
                return response(200, workspace.publications(topic, project, revision));
            if (parts.size() == 3 && method == Method::Post)
                return response(201, workspace.publishSnapshot(topic, project, revision, bodyOf(request), session->second.author));
        }
        throw ApiError{405, "method_not_allowed", "Unsupported layout operation"};
    }
    if (first == "projects" && parts.size() == 3 && parts[2] == "model-binding" && method == Method::Put) {
        const auto project = parts[1].toStdString();
        const auto revision = request.query().queryItemValue("revision", QUrl::FullyDecoded).toStdString();
        return response(200, workspace.bindModel(findTopic(project, revision), project, revision, bodyOf(request), session->second.author));
    }
    if (first == "views" && parts.size() == 1 && method == Method::Post) {
        const auto body = bodyOf(request);
        const auto camera = body.value("camera", Json::object());
        const auto transport=body.value("video",std::string{});
        const bool video=transport=="h264"||transport=="webrtc";
        if(transport=="webrtc"&&!ViewportPeer::available())
            throw ApiError{503,"rtc_unavailable","WebRTC worker unavailable"};
        const auto channel = body.value("channel", "viewport");
        const bool measurement = channel == "measurement" && body.contains("model_id") && body.value("representation","original") == "sensor";
        if (channel != "viewport" && !measurement) throw ApiError{400,"invalid_view_channel","视口通道与请求类型不匹配"};
        if (body.contains("model_id")) {
            const auto spec = models.renderSpec(body.at("model_id").get<std::string>(),
                                                 body.value("representation","original"),
                                                 body.value("sensor_preview",Json(nullptr)),
                                                 body.value("rotation_deg",Json(nullptr)));
            auto opened=workspace.open(client,{}, {},camera,Json::object(),spec,Json::object(),nullptr,nullptr,measurement,video,transport=="webrtc");
            if(!measurement)session->second.sharedView.clear();
            return response(201,opened);
        }
        if (body.contains("run_id")) {
            const auto found = runs_.find(body.at("run_id").get<std::string>());
            if (found == runs_.end() || !found->second->visible(account)) throw ApiError{404, "run_not_found", "运行会话不存在"};
            const auto& run = *found->second;
            if (body.at("expected_generation_id") != run.generation)
                throw ApiError{409, "generation_mismatch", "会话版本已更新"};
            auto opened=workspace.open(client, run.topic, run.directory + "/status.json", camera, Json::object(),nullptr,Json::object(),nullptr,nullptr,false,video,transport=="webrtc");
            session->second.sharedView=run.id;
            return response(201,opened);
        }
        const auto project = body.at("project_id").get<std::string>();
        const auto revision = body.at("published_revision_id").get<std::string>();
        const auto topic = findTopic(project, revision);
        if(body.contains("draft_owner")){
            const auto host=body.at("draft_owner").get<std::string>();
            checkEditor(host,project,revision);
            auto& source=workspaceFor(host);
            auto draft=source.layout(topic,project,revision);
            // Pin this foreign revision. The guest's own workspace must never
            // overwrite it on a publish of the same catalog project.
            draft["snapshot_id"]="editor-"+host+"-"+draft.at("revision").dump();
            auto opened=workspace.open(client,topic,{},camera,draft.at("positions"),nullptr,
                draft.at("model_bindings"),source.deployment(draft),draft,false,video,transport=="webrtc");
            session->second.sharedView=Json::array({host,project,revision}).dump();
            return response(201,opened);
        }
        const auto layout = body.contains("layout_snapshot_id")
            ? workspace.publishedLayout(topic,project,revision,body.at("layout_snapshot_id").get<std::string>())
            : workspace.layout(topic, project, revision);
        const auto shared = camera.value("preset",std::string()) == "workspace" ? layout : Json(nullptr);
        auto opened=workspace.open(client,topic,{},camera,layout.at("positions"),nullptr,
            layout.at("model_bindings"),workspace.deployment(layout),shared,false,video,transport=="webrtc");
        session->second.sharedView.clear();
        return response(201,opened);
    }
    if (first=="views" && parts.size()==2 && method==Method::Delete) {
        workspace.close(client,parts[1].toStdString());
        return response(204);
    }
    if (first == "views" && parts.size() == 3) {
        const auto id = parts[1].toStdString();
        if(parts[2]=="rtc" && method==Method::Post)
            return response(200,workspace.rtc(client,id,bodyOf(request,96*1024),[](WebWorkspace::Frame f){
                return avcRecord(frameResponse(std::move(f)));
            }));
        if(parts[2]=="rtc" && method==Method::Get)return response(200,workspace.rtc(client,id));
        if (parts[2] == "camera" && method == Method::Put) {
            workspace.camera(client, id, bodyOf(request));
            return response(204);
        }
        if (parts[2] == "frame" && method == Method::Get) {
            return frameResponse(workspace.frame(client, id, request.value("X-After-Frame")));
        }
    }
    if (first == "projects" && method == Method::Get) {
        if (parts.size() == 1) {
            Json projects = Json::array();
            for (const auto& entry : catalog_) projects.push_back(publicProject(entry));
            return response(200, {{"projects", projects}});
        }
        if (parts.size() == 3 && parts[2] == "revisions") {
            auto revisions = Json::array();
            for (const auto& entry : catalog_)
                if (entry.at("project_id") == parts[1].toStdString()) revisions.push_back(publicProject(entry));
            if (!revisions.empty()) return response(200, {{"revisions", revisions}});
        }
    }
    if (first == "leases" && parts.size() >= 2) {
        const auto it = leases_.find(parts[1].toStdString());
        if (it == leases_.end() || it->second.owner != client || it->second.expiry <= Clock::now())
            throw ApiError{404, "lease_not_found", "Lease expired or does not belong to this client"};
        if (parts.size() == 2 && method == Method::Delete) {
            leases_.erase(it);
            return response(204);
        }
        if (parts.size() == 3 && parts[2] == "renew" && method == Method::Post) {
            it->second.expiry = Clock::now() + leaseDuration;
            return response(200, {{"lease_id", it->first}, {"expires_in_ms", 12000}});
        }
    }
    if (first == "jobs" && parts.size() == 2 && method == Method::Get) {
        const auto it = jobs_.find(parts[1].toStdString());
        if(it!=jobs_.end()){
            if(it->second.at("account")==account)return response(200,it->second);
            const auto r=runs_.find(it->second.at("run_id").get<std::string>());
            if(r!=runs_.end() && r->second->visible(account) && it->second.value("operator",std::string{})==account &&
               !account.empty())return response(200,it->second);
        }
    }
    if (first == "runs" && parts.size() == 1 && method == Method::Get) {
        auto list = Json::array();
        for (const auto& [id, run] : runs_) if (run->visible(account)) list.push_back(run->forViewer(runStatus(*run),account));
        return response(200, {{"runs", list}});
    }
    if(first=="lobby" && parts.size()==1 && method==Method::Get)
        return response(200,{{"node",qEnvironmentVariable("VSGRAYSIM_NODE_ID","local").toStdString()},
                             {"scenarios",lobbyRows(account)}});
    if(first=="lobby" && method==Method::Post &&
       (parts.size()==1 || (parts.size()==3 && (parts[2]=="rename" || parts[2]=="offline")))){
        if(stateRoot_.isEmpty())throw ApiError{409,"listing_storage","请连接启用持久化目录的仿真服务"};
        const auto data=bodyOf(request);
        if(parts.size()==1){
            if(!data.is_object()||data.size()!=4)throw ApiError{400,"listing_fields","仅接受名称、工程、版本和发布快照"};
            const auto project=data.at("project_id").get<std::string>();
            const auto revision=data.at("published_revision_id").get<std::string>();
            const auto snapshot=data.at("layout_snapshot_id").get<std::string>();
            const auto topic=findTopic(project,revision);
            const auto label=listing::name(data.at("name"),lobby_,account);
            const auto payload=workspace.publicationPayload(project,revision,snapshot);
            const auto stored=workspace.checkedPayload(topic,project,revision,snapshot,payload);
            const auto id="pub-"+uniqueId();
            Json entry={{"scenario_id",id},{"name",label},{"publisher",account},{"access","participants"},
                {"host_node",qEnvironmentVariable("VSGRAYSIM_NODE_ID","local").toStdString()},
                {"project_id",project},{"published_revision_id",revision},{"layout_snapshot_id",snapshot},
                {"layout_revision",stored.at("revision")},{"payload",payload},{"listing_revision",1},
                {"online_at",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString()}};
            listing::store(stateRoot_,entry);
            lobby_.emplace(id,entry);
            return response(201,listing::summary(entry));
        }
        const auto id=parts[1].toStdString();
        auto it=lobby_.find(id);
        if(it==lobby_.end())throw ApiError{404,"scenario_missing","场景已下线或不存在"};
        auto& entry=it->second;
        if(!entry.contains("publisher") || entry.at("publisher")!=account)
            throw ApiError{403,"listing_owner","仅发布者可管理本人上线的场景"};
        if(data.at("expected_revision")!=entry.at("listing_revision"))
            throw ApiError{409,"listing_changed","场景名称已更新，请刷新大厅后重试"};
        if(parts[2]=="offline"){
            if(!QFile::remove(listing::path(stateRoot_,id)))
                throw ApiError{503,"listing_storage","无法从后台目录下线场景"};
            lobby_.erase(it);
            return response(200,{{"scenario_id",id},{"online",false}});
        }
        auto changed=entry;
        changed["name"]=listing::name(data.at("name"),lobby_,account,id);
        changed["listing_revision"]=entry.at("listing_revision").get<uint64_t>()+1;
        listing::store(stateRoot_,changed);
        entry=std::move(changed);
        return response(200,listing::summary(entry));
    }
    const bool lobbyJoin=first=="lobby" && parts.size()==3 && parts[2]=="join";
    if(lobbyJoin && !lobby_.contains(parts[1].toStdString()))throw ApiError{404,"scenario_missing","场景已下线或不存在"};
    if (((first == "runs" && parts.size() == 1) || lobbyJoin) && method == Method::Post) {
        auto data = bodyOf(request);
        const auto key = request.value("Idempotency-Key").toStdString();
        auto& submissions = session->second.submissions;
        if (!key.empty()) {
            if (key.size() > 96) throw ApiError{400, "invalid_key", "Idempotency key is too long"};
            if (const auto it = submissions.find(key); it != submissions.end()) {
                if (it->second.path != path.toStdString() || it->second.body != request.body())
                    throw ApiError{409, "idempotency_conflict", "Key already used with another request"};
                if(lobbyJoin){
                    auto* current=activeWorld(parts[1].toStdString());
                    if(!current || current->generation!=it->second.response.at("generation_id") || !current->visible(account))
                        throw ApiError{409,"membership_changed","共享世界或席位已变化，请刷新大厅"};
                }
                return response(202, it->second.response);
            }
            if (submissions.size() >= 128) throw ApiError{429, "submission_limit", "Too many keys in this session"};
        }
        const auto scenario=lobbyJoin?parts[1].toStdString():std::string{};
        if(lobbyJoin) {
            if(!data.is_object() || !data.empty())throw ApiError{400,"sealed_scenario","共享场景由发布版本决定，不能覆盖参数"};
            if(auto* current=activeWorld(scenario)){
                if(current->excluded.contains(account))throw ApiError{403,"seat_removed","主控已移除该账号"};
                if(!current->visible(account)) {
                    if(current->seats.size()>=16)throw ApiError{409,"seat_limit","协作席位已满"};
                    current->seats.emplace(account,0);
                    ++current->seatRevision;
                    persist(*current);
                    current->history.append(current->status,"seat","加入观察席",account);
                }
                Json result={{"run_id",current->id},{"generation_id",current->generation},
                    {"scenario_id",scenario},{"created",false},{"role",current->controlStatus(account).at("role")}};
                if(!key.empty())submissions.emplace(key,Submission{path.toStdString(),request.body(),result});
                return response(202,result);
            }
            data=lobby_.at(scenario);
            data.erase("layout_revision"); // Display metadata. Always launch the sealed snapshot.
        }
        if (accounts_.size()>1 && size_t(std::count_if(runs_.begin(),runs_.end(),[&](const auto& item) {
                return item.second->creator==account;
            })) >= maxRunRecords_-1)
            throw ApiError{429,"account_run_limit","请先关闭本账号已停止的实例"};
        if (runs_.size() >= maxRunRecords_) throw ApiError{409, "run_limit", "Close a stopped run first"};
        const auto project = data.at("project_id").get<std::string>();
        const auto found = std::find_if(catalog_.begin(), catalog_.end(), [&](const Json& p) {
            return p.at("project_id") == project && p.at("published_revision_id") == data.at("published_revision_id");
        });
        if (found == catalog_.end()) throw ApiError{404, "revision_not_found", "Published scene not found"};
        if (data.contains("checkpoint_id")) throw ApiError{400, "unsupported_checkpoint_id", "Use recover on an existing run"};
        auto run = std::make_unique<Run>();
        run->id = "r" + std::to_string(++nextRun_);
        run->account = run->creator = account;
        run->coastalPreview = found->value("coastal_radar_preview",false);
        run->startOwner = client;
        run->project = project;
        if(lobbyJoin){
            run->scenario=scenario;
            run->scenarioName=data.at("name").get<std::string>();
            if(!data.contains("payload"))run->initialLayout={{"positions",Json::object()},{"model_bindings",Json::object()},
                {"deployment",{{"catalog",QDir(root_).filePath("config/deployment/catalog.json").toStdString()},
                    {"plan",data.at("plan")},{"world_environment",data.at("environment")}}}};
        }
        run->publishedRevision = found->at("published_revision_id").get<std::string>();
        run->topic = QDir(root_).filePath(QString::fromStdString(found->at("topic").get<std::string>()));
        if (!QFileInfo::exists(run->topic)) throw ApiError{503, "scene_missing", "Published scene file is unavailable"};
        if (data.contains("layout_revision") && data.contains("layout_snapshot_id"))
            throw ApiError{400, "layout_source", "Choose either a draft revision or a published layout ID"};
        if (data.contains("layout_revision") || data.contains("layout_snapshot_id")) {
            const bool published = data.contains("layout_snapshot_id");
            if (published) run->layoutSnapshotId = data.at("layout_snapshot_id").get<std::string>();
            const auto layout = lobbyJoin
                ? workspace.checkedPayload(run->topic,project,run->publishedRevision,run->layoutSnapshotId,data.at("payload"))
                : published ? workspace.publishedLayout(run->topic, project, run->publishedRevision, run->layoutSnapshotId)
                : workspace.layout(run->topic, project, run->publishedRevision);
            if (!published && data.at("layout_revision") != layout.at("revision"))
                throw ApiError{409, "layout_conflict", "启动前请重新打开最新草稿"};
            if (!layout.at("positions").empty() || !layout.at("model_bindings").empty() || !layout.at("deployments").empty())
                run->initialLayout = {{"positions",layout.at("positions")},{"model_bindings",layout.at("model_bindings")},
                                      {"deployment",workspace.deployment(layout)}};
        }
        QString branch;
        if(data.contains("archive_id")){
            if(data.contains("layout_snapshot_id")||data.contains("layout_revision"))
                throw ApiError{400,"ambiguous_branch","分支不能混用其他草稿或发布版本"};
            run->parentArchive=data.at("archive_id").get<std::string>();
            const auto path=RunArchives::path(account,run->parentArchive);
            const auto meta=RunArchives::read(path);
            if(!meta.is_object()||meta.at("project_id")!=project||meta.at("published_revision_id")!=run->publishedRevision||
               !QFileInfo::exists(path+"/recovery.json")||!QFileInfo::exists(path+"/measurement-policy.json")||
               (meta.value("deployment_equipment",false)&&!QFileInfo::exists(path+"/deployment-equipment.json")))
                throw ApiError{409,"archive_unavailable","实验记录不完整或工程版本不一致"};
            run->layoutSnapshotId=meta.value("layout_snapshot_id","");
            branch=path+"/recovery.json";
        }
        launch(*run,branch);
        run->pendingJob = newJob(*run, "initialize");
        Json result = {{"job_id", run->pendingJob}, {"run_id", run->id}, {"generation_id", run->generation}};
        if(lobbyJoin)result.update({{"created",true},{"scenario_id",scenario},{"role","owner"}});
        runs_.emplace(run->id, std::move(run));
        admitStarts();
        if (!key.empty()) submissions.emplace(key, Submission{path.toStdString(), request.body(), result});
        return response(202, result);
    }
    if (first == "runs" && parts.size() >= 2) {
        const auto it = runs_.find(parts[1].toStdString());
        if (it != runs_.end() && it->second->visible(account)) {
            if (parts.size() == 2 && method == Method::Delete) {
                if(it->second->account!=account)throw ApiError{403,"host_only","仅实例所有者可关闭实例"};
                auto& run = *it->second;
                const auto state = run.status.value("state", std::string{});
                const bool waiting = !run.startArguments.isEmpty();
                if (state != "stopped" && state != "fault" && !waiting)
                    throw ApiError{409, "run_active", "Stop the run before closing"};
                if (waiting) {
                    if (account.empty() && run.startOwner != client)
                        throw ApiError{403, "queued_run_owner", "Only the requesting session can cancel a queued start"};
                    std::erase(startupQueue_, run.id);
                    jobs_.at(run.pendingJob).update({{"state", "failed"}, {"phase", "cancelled"},
                                                    {"error", "Queued world start was cancelled"}});
                    run.pendingJob.clear();
                    for (const auto& command : run.queued)
                        jobs_.at(command.job).update({{"state", "failed"}, {"error", "Run was cancelled"}});
                    run.queued.clear();
                }
                run.process.closeInput();
                if (!run.pendingJob.empty() || !run.queued.empty() ||
                    run.process.running())
                    throw ApiError{409, "run_closing", "Worker is exiting, retry shortly"};
                const auto runDirectory = QDir(cache_.path()).filePath(parts[1]);
                if(!stateRoot_.isEmpty()){
                    QDir folder(stateRoot_+"/"+parts[1]);
                    if(folder.exists()&&!folder.removeRecursively())throw ApiError{503,"storage_unavailable","无法清理实例检查点"};
                }
                runs_.erase(it);
                QDir(runDirectory).removeRecursively();
                return response(204);
            }
            return runRequest(request, *it->second, parts);
        }
    }
    throw ApiError{404, "not_found", "API resource not found"};
}

void SimulationService::pruneControls(const Run& run) {
        std::erase_if(leases_,[&](const auto& entry){
            const auto& lease=entry.second;
            if(lease.run!=run.id)return false;
            const auto s=sessions_.find(lease.owner);
            return s==sessions_.end()||!run.visible(s->second.account)||
                (lease.kind=="run_control" && s->second.account!=run.account)||
                (lease.kind=="platform_control"&&!run.canDrive(s->second.account,lease.target))||
                (lease.kind=="equipment_control"&&!run.canOperate(s->second.account,lease.target));
        });
}

bool SimulationService::online(const std::string& account) const {
    const auto now=Clock::now();
    return std::any_of(sessions_.begin(),sessions_.end(),[&](const auto& item){
        return item.second.account==account && item.second.expiry>now;
    });
}

QHttpServerResponse SimulationService::coordinate(Run& r,const std::string& user,const Json& data) {
    if(data.at("expected_generation_id")!=r.generation)
        throw ApiError{409,"generation_mismatch","实例已更新"};
    if(data.at("expected_revision")!=r.seatRevision)
        throw ApiError{409,"seat_conflict","席位已更新，请重新确认"};
    const auto action=data.at("action").get<std::string>();
    const auto member=data.value("account",std::string{});
    const bool host=r.account==user;
    const auto forbidden=[] {throw ApiError{403,"seat_forbidden","当前账号没有该操作权限"};};
    const auto idle=[&] {
        if(!r.pendingJob.empty() || !r.queued.empty())
            throw ApiError{409,"busy","请等待在途命令完成后再交接"};
    };
    const auto checkPlatform=[&](uint32_t id) {
        if(!id || !r.status.value("initialized",false) || !r.status.contains("prescribed_controls") ||
           !r.status.at("prescribed_controls").contains(std::to_string(id)) || !r.process.running())
            throw ApiError{409,"platform_unavailable","平台尚未就绪或不可操纵"};
    };
    std::string note;
    if(action=="assign_equipment"||action=="return_equipment"){
        idle();
        const auto id=number<uint32_t>(data.at("equipment_id"));
        if(!r.status.contains("equipment"))throw ApiError{409,"equipment_unavailable","装备尚未就绪"};
        const auto* unit=findId(r.status.at("equipment"),"id",id);
        if(!unit||!unit->contains("acquisition"))throw ApiError{409,"equipment_unavailable","装备不可独立操作"};
        if(action=="assign_equipment"){
            if(!host)forbidden();
            if(!r.seats.contains(member)||!online(member))throw ApiError{409,"member_offline","请选择在线协作成员"};
            r.operators[id]=member;
            note=member+" · 接管装备 #"+std::to_string(id);
        }else{
            const auto it=r.operators.find(id);
            if(it==r.operators.end()||(!host&&it->second!=user))forbidden();
            note=it->second+" · 交还装备 #"+std::to_string(id);
            r.operators.erase(it);
        }
    }else if(action=="request"){
        if(host)forbidden();
        const auto platform=number<uint32_t>(data.at("platform_id"));
        checkPlatform(platform);
        if(r.seats.at(user)==platform)throw ApiError{409,"already_assigned","已持有该席位"};
        r.applications[user]=platform;
        note="申请操纵平台 #"+std::to_string(platform);
    }else if(action=="cancel" || action=="deny" || action=="approve"){
        if((action=="cancel")==host)forbidden();
        const auto& applicant=host?member:user;
        auto it=r.applications.find(applicant);
        if(it==r.applications.end())throw ApiError{409,"request_missing","申请已失效"};
        const auto target=it->second;
        if(action=="approve"){
            idle();
            checkPlatform(target);
            if(!online(applicant))throw ApiError{409,"member_offline","申请人已离线"};
            for(auto& [_,pid]:r.seats)if(pid==target)pid=0;
            r.seats.at(applicant)=target;
        }
        note=applicant+(action=="approve"?" · 批准":action=="deny"?" · 驳回":" · 撤回")+"平台申请 #"+std::to_string(target);
        r.applications.erase(it);
    }else if(action=="release" || action=="recall"){
        if((action=="release")==host)forbidden();
        idle();
        const auto& pilot=host?member:user;
        if(!r.seats.contains(pilot) || !r.seats.at(pilot))throw ApiError{409,"seat_missing","席位已释放"};
        note=pilot+" · 归还平台 #"+std::to_string(r.seats.at(pilot));
        r.seats.at(pilot)=0;
    }else if(action=="offer"){
        if(!host)forbidden();
        if(!r.seats.contains(member)||!online(member))throw ApiError{409,"member_offline","请选择在线协作成员"};
        if(!r.successor.empty())throw ApiError{409,"handoff_pending","请先撤回已有交接"};
        r.successor=member;
        note="邀请 "+member+" 接任主控";
    }else if(action=="withdraw" || action=="accept"){
        if(r.successor.empty() || (!host && r.successor!=user))forbidden();
        if(action=="accept"){
            if(host)forbidden();
            idle();
            const auto previous=r.account;
            r.seats.erase(user);
            std::erase_if(r.operators,[&](const auto& e){return e.second==user;});
            r.seats[previous]=0;
            r.account=user;
            r.applications.erase(user);
            note=previous+" → "+user+" · 主控已交接";
        }else note="取消主控交接";
        r.successor.clear();
    }else throw ApiError{400,"unknown_action","未知席位操作"};
    ++r.seatRevision;
    persist(r);
    pruneControls(r);
    r.history.append(r.status,"seat",note,user);
    for(auto& [id,stream]:monitors_)if(sessions_.contains(id)&&r.visible(sessions_.at(id).account))stream->urgent=true;
    return response(200,r.controlStatus(user));
}

SimulationService::Json SimulationService::roster(const Run& r,const std::string& user) const {
    const bool host=user==r.account;
    Json result={{"revision",r.seatRevision},{"owner",r.account},{"successor",r.successor},
                 {"people",Json::array()},{"stations",Json::array()}};
    auto add=[&](const std::string& who,uint32_t id){
        Json person={{"account",who},{"online",online(who)},{"platform_id",id}};
        person["operator"]=r.operates(who);
        if((host||user==who)&&r.applications.contains(who))person["request"]=r.applications.at(who);
        result["people"].push_back(std::move(person));
    };
    add(r.account,0);
    for(const auto& [who,id]:r.seats)add(who,id);
    if(r.status.contains("platforms"))for(const auto& p:r.status.at("platforms")){
        const auto id=p.value("platform_id",0u);
        const bool operable=r.status.contains("prescribed_controls")&&r.status.at("prescribed_controls").contains(std::to_string(id));
        auto pilot=r.account;
        for(const auto& [who,pid]:r.seats)if(pid && pid==id)pilot=who;
        Json station={{"id",id},{"name",p.value("name",std::to_string(id))},{"pilot",pilot},
                      {"operable",operable},{"equipment",Json::array()}};
        if(r.status.contains("equipment"))for(const auto& e:r.status.at("equipment"))
            if(e.value("platform_id",0u)==id){
                const auto eid=e.at("id").get<uint32_t>();
                station["equipment"].push_back(e.value("name",std::to_string(eid)));
                if(e.contains("acquisition"))station["devices"].push_back({{"id",eid},{"name",e.at("name")},
                    {"assigned",r.operators.contains(eid)},{"owner",r.operators.contains(eid)?r.operators.at(eid):pilot}});
            }
        result["stations"].push_back(std::move(station));
    }
    return result;
}

QHttpServerResponse SimulationService::runRequest(const QHttpServerRequest& request, Run& run,
                                                  const QStringList& parts) {
    const auto method = request.method();
    const auto owner = request.value("X-Client-Id").toStdString();
    const auto& user=sessions_.at(owner).account;
    const bool host=user==run.account;
    if(parts.size()==3 && method==Method::Post && parts[2]=="coordination" && !run.scenario.empty())
        return coordinate(run,user,bodyOf(request));
    if(!host && parts.size()>=3 && (parts[2]=="native-preview"||parts[2]=="commands"))
        throw ApiError{403,"host_only","该操作仅限实例所有者"};
    if(parts.size()==3 && parts[2]=="events" && method==Method::Get)
        return response(200,{{"generation_id",run.generation},{"events",run.history.events}});
    const bool leave=parts.size()==3 && parts[2]=="leave" && !run.scenario.empty() && !host;
    if(parts.size()==3 && method==Method::Post && (parts[2]=="seats"||parts[2]=="events"||parts[2]=="archives"||leave)){
        const auto data=bodyOf(request);
        if(data.at("expected_generation_id")!=run.generation)throw ApiError{409,"generation_mismatch","实例已更新"};
        if(parts[2]=="events"){
            const auto text=QString::fromStdString(data.at("text").get<std::string>()).simplified();
            if(text.isEmpty()||text.size()>120)throw ApiError{400,"invalid_note","备注长度应为 1 至 120 字"};
            run.history.append(run.status,"note",text.toStdString(),user);
            return response(201,run.history.events.back());
        }
        if(!host&&!leave)throw ApiError{403,"host_only","该操作仅限实例所有者"};
        if(parts[2]=="archives"){
            const auto phase=run.status.value("state","");
            if(run.checkpointDirty||!run.pendingJob.empty()||!run.queued.empty()||(phase!="paused"&&phase!="stopped")||
               !run.status.contains("recovery_tick")||run.status.at("recovery_tick")!=run.status.at("tick"))
                throw ApiError{409,"checkpoint_needed","请先暂停并保存当前步检查点"};
            if(RunArchives::list(user).size()>=32)throw ApiError{409,"archive_limit","已达到每账号 32 份实验归档上限"};
            const auto name=QString::fromStdString(data.at("name").get<std::string>()).simplified();
            if(name.isEmpty()||name.size()>64)throw ApiError{400,"invalid_name","归档名称应为 1 至 64 字"};
            const Json meta={{"format","vsim-experiment-1"},{"id",uniqueId()},{"name",name.toStdString()},
                {"project_id",run.project},{"published_revision_id",run.publishedRevision},{"layout_snapshot_id",run.layoutSnapshotId},
                {"source_run",run.id},{"generation_id",run.generation},{"parent",run.parentArchive},
                {"deployment_equipment",QFileInfo::exists(run.directory+"/deployment-equipment.json")},
                {"tick",std::to_string(run.status.at("tick").get<uint64_t>())},{"seconds",run.status.value("sim_time",0.)},
                {"utc_ms",QDateTime::currentMSecsSinceEpoch()}};
            if(!RunArchives::save(user,run.directory,meta,run.history))
                throw ApiError{503,"archive_failed","保存失败，请检查空间及检查点与数据目录是否在同一文件系统"};
            run.history.append(run.status,"archive",name.toStdString(),user);
            return response(201,meta);
        }
        const auto guest=leave?user:data.at("account").get<std::string>();
        if(!leave && (guest==user||!accounts_.contains(guest)))throw ApiError{400,"unknown_account","请选择同一服务上的其他账号"};
        if(!leave && data.at("expected_revision")!=run.seatRevision)throw ApiError{409,"seat_conflict","席位已更新，请重新确认"};
        const bool revoke=leave||data.at("platform_id").is_null();
        const auto target=revoke?0u:number<uint32_t>(data.at("platform_id"));
        if(target && !run.status.value("prescribed_controls",Json::object()).contains(std::to_string(target)))
            throw ApiError{400,"unknown_platform","该平台不可操纵"};
        if(!run.pendingJob.empty()||!run.queued.empty())throw ApiError{409,"busy","请等待在途命令完成后再交接"};
        if(!revoke&&!run.seats.contains(guest)&&run.seats.size()>=16)throw ApiError{409,"seat_limit","已达到 16 个协作席位"};
        if(revoke){
            run.seats.erase(guest);
            std::erase_if(run.operators,[&](const auto& e){return e.second==guest;});
            if(!leave && !run.scenario.empty())run.excluded.insert(guest);
        }else{
            run.excluded.erase(guest);
            if(target)for(auto& [name,id]:run.seats)if(id==target)id=0;
            run.seats[guest]=target;
        }
        run.applications.erase(guest);
        if(revoke && run.successor==guest)run.successor.clear();
        ++run.seatRevision;
        persist(run);
        pruneControls(run);
        if(revoke)for(auto& [client,s]:sessions_)if(s.account==guest&&s.sharedView==run.id){
            workspaceFor(guest).close(client);
            s.sharedView.clear();
        }
        run.history.append(run.status,"seat",guest+(revoke?" · 已移出":target?" · 接管平台 #"+std::to_string(target):" · 观察席"),user);
        if(leave)return response(200,{{"left",true}});
        return response(200,run.controlStatus(user));
    }
    const auto& pin=sessions_.at(owner);
    if(pin.instrumentId&&method==Method::Get&&parts.size()<=3){
        auto unit=*findId(run.status.at("equipment"),"id",pin.instrumentId);
        unit["can_operate"]=run.canOperate(user,pin.instrumentId);
        Json result={{"run_id",run.id},{"generation_id",run.generation},{"equipment",Json::array({unit})}};
        if(parts.size()==2){
            const auto status=runStatus(run);
            for(auto key:{"clock","project_id","scenario_name","state","initialized","error"})
                if(status.contains(key))result[key]=status.at(key);
            result["platforms"]=Json::array();
            for(const auto& p:status.at("platforms"))if(p.at("platform_id")==pin.instrumentPlatform)
                result["platforms"].push_back({{"platform_id",pin.instrumentPlatform},{"name",p.at("name")}});
        }
        return response(200,result);
    }
    const auto world = run.status.value("platforms", Json::array());
    const auto devices = run.status.value("equipment", Json::array());
    if (method==Method::Get && parts.size()==5 && parts[2]=="local-cloud") {
        if(parts[3].toStdString()!=run.generation) throw ApiError{409,"generation_mismatch","云场已换代"};
        bool valid=false;
        const auto revision=parts[4].toULongLong(&valid);
        if(!valid || parts[4]!=QString::number(revision)) throw ApiError{400,"invalid_revision","云场版本无效"};
        QFile file((run.cloudStorage?run.cloudStorage->path():run.directory)+"/cloud-"+parts[3]+"-"+parts[4]+".bin");
        if(!file.open(QIODevice::ReadOnly)) throw ApiError{404,"cloud_revision_unavailable","云场版本未发布或已回收"};
        return QHttpServerResponse("application/octet-stream",file.readAll());
    }
    if (method==Method::Post && parts.size()==5 && parts[2]=="earth" && parts[4]=="pick") {
        if (parts[3].toStdString()!=run.generation) throw ApiError{409,"generation_mismatch","会话版本已更新"};
        const auto data=bodyOf(request);
        const auto& latest=run.browserSurface;
        if (!latest.is_object() || latest.at("surface_revision")!=data.at("surface_revision"))
            throw ApiError{409,"earth_revision","地表已更新，请重新拾取"};
        const auto vector=[&](const char* name) {
            const auto& values=data.at(name);
            if (!values.is_array() || values.size()!=3) throw ApiError{400,"invalid_ray","拾取射线格式错误"};
            glm::dvec3 result;
            for (int i=0;i<3;++i) {
                const auto n=values.at(i).get<double>();
                if (!std::isfinite(n) || std::abs(n)>2e6) throw ApiError{400,"invalid_ray","拾取射线超出范围"};
                result[i]=n;
            }
            return result;
        };
        const auto origin=vector("origin_m"),ray=vector("direction");
        if (std::abs(glm::length(ray)-1.)>.001) throw ApiError{400,"invalid_ray","拾取方向必须归一化"};
        const auto hit=BrowserEarthSurface::intersect((run.directory+"/browser-earth").toStdString(),latest,origin,ray,300000.);
        if (!hit) return response(204);
        return response(200,{{"position_m",{hit->x,hit->y,hit->z}},{"surface_revision",latest.at("surface_revision")}});
    }
    if (method == Method::Get) {
        if (parts.size() == 2) return response(200,run.forViewer(runStatus(run),user));
        if (parts.size()>=4 && parts[2]=="earth") {
            if (parts[3].toStdString()!=run.generation) throw ApiError{409,"generation_mismatch","会话版本已更新"};
            if (parts.size()==4) return surface(run,request.value("X-After-Surface"));
            if (parts.size()==5) return earthChunk(run.directory+"/browser-earth",parts[4],u".vxm",32*1024*1024);
        }
        if(parts.size()==6 && parts[2]=="display"){
            if(parts[3].toStdString()!=run.generation)throw ApiError{409,"generation_mismatch","会话版本已更新"};
            const auto tick=number<uint64_t>(parts[4].toStdString());
            const auto id=number<uint32_t>(parts[5].toStdString());
            const auto* device=id?findId(devices,"id",id):nullptr;
            if(id&&!device)throw ApiError{404,"equipment_not_found","Equipment is outside this run"};
            if(id)requireLease(run,owner,request.value("X-Lease-Id").toStdString(),"equipment_data",id);
            const auto base=run.directory+"/display-"+QString::number(tick)+"/";
            auto snapshot=readJson(base+"world.json");
            if(!snapshot.is_object()||snapshot.value("generation_id","")!=run.generation||
               snapshot.value("tick","")!=std::to_string(tick))
                throw ApiError{404,"snapshot_expired","等待新的三维快照"};
            snapshot["run_id"]=run.id;
            const auto& pins=snapshot.at("pinned");
            if(id&&device->value("powered",false)&&device->value("sample_available",true)&&std::find(pins.begin(),pins.end(),id)!=pins.end()){
                auto data=readJson(base+"frame-"+QString::number(id)+".json");
                if(data.is_object()&&data.value("equipment_id",0u)==id&&
                   data.value("platform_id",0u)==device->value("platform_id",0u)&&
                   data.at("content_revision")==snapshot.at("content_revision")&&
                   data.at("sim_time_s").get<double>()<=snapshot.at("sim_time_s").get<double>()+1e-9){
                    if(data.value("kind","")=="infrared")data["measurement_model"]="vulkan_spectral";
                    else if(run.status.value("coastal_radar_preview",false)&&(data.contains("image")||data.value("kind","")==std::string("radar"))){
                        data["measurement_model"]="coastal_surface_preview";
                    }
                    data.update({{"run_id",run.id},{"generation_id",run.generation},{"through_tick",std::to_string(tick)}});
                    snapshot["product"]=std::move(data);
                }
            }
            if(pin.instrumentId){
                Json output=Json::object();
                for(auto key:{"run_id","generation_id","tick","content_revision","sim_time_s","product"})
                    if(snapshot.contains(key))output[key]=std::move(snapshot[key]);
                return response(200,output);
            }
            snapshot.erase("pinned");
            return response(200,snapshot);
        }
        if (parts.size()==3 && parts[2]=="director")return response(200,directorStatus(run,user));
        if (parts.size() == 3 && parts[2] == "native-preview") return response(200,run.forViewer(runStatus(run,true),user));
        if (parts.size() == 3 && parts[2] == "platforms")
            return response(200, {{"run_id", run.id}, {"generation_id", run.generation}, {"platforms", world},
                                  {"prescribed_controls",run.forViewer({{"prescribed_controls",run.status.value("prescribed_controls",Json::object())}},user).at("prescribed_controls")}});
        if (parts.size() == 3 && parts[2] == "equipment")
            return response(200, {{"run_id", run.id}, {"generation_id", run.generation},
                {"equipment",run.forViewer({{"equipment",devices}},user).at("equipment")}});
        if (parts.size() == 4 && parts[2] == "platforms") {
            const auto id = number<uint32_t>(parts[3].toStdString());
            if (const auto* platform = findId(world, "platform_id", id)) return response(200, *platform);
        }
        if (parts.size() == 5 && parts[2] == "equipment" && parts[4] == "preview") {
            const auto id = number<uint32_t>(parts[3].toStdString());
            const auto* device = findId(devices, "id", id);
            if (!device) throw ApiError{404, "equipment_not_found", "Equipment is outside this run"};
            requireLease(run, owner, request.value("X-Lease-Id").toStdString(), "equipment_data", id);
            if(!device->value("sample_available",true))throw ApiError{404,"product_pending","Measurement stopped or awaiting fresh sample"};
            auto data = readJson(run.directory + "/frame-" + QString::number(id) + ".json");
            if (!data.is_object() || data.value("equipment_id", 0u) != id ||
                data.value("platform_id", 0u) != device->value("platform_id", 0u))
                throw ApiError{404, "product_pending", "No preview has been published yet"};
            const auto through = request.value("X-Through-Tick");
            const auto latest = run.status.value("tick", uint64_t(0));
            const auto tick = through.isEmpty() ? latest : std::min(latest, number<uint64_t>(through.toStdString()));
            const double time = tick * run.status.value("fixed_step_seconds", 0.);
            if (data.at("sim_time_s").get<double>() > time + 1e-9)
                throw ApiError{404, "product_pending", "No preview published through the requested tick"};
            if(data.value("kind","")=="infrared")data["measurement_model"]="vulkan_spectral";
            else if(run.status.value("coastal_radar_preview",false) && data.value("kind","")==std::string("radar")){
                data["measurement_model"]="coastal_surface_preview";
            }
            data.update({{"run_id", run.id}, {"generation_id", run.generation}, {"through_tick", std::to_string(tick)}});
            return response(200, data);
        }
    }
    if (method == Method::Post) {
        const auto data = bodyOf(request);
        if (parts.size() == 3 && parts[2] == "leases") {
            if (data.at("expected_generation_id") != run.generation)
                throw ApiError{409, "generation_mismatch", "Refresh the run after a generation change"};
            return response(201, createLease(run, owner, data));
        }

        const bool clock = parts.size() == 3 && parts[2] == "commands";
        const bool platform = parts.size() == 5 && parts[2] == "platforms" && parts[4] == "commands";
        const bool sensor = parts.size()==5 && parts[2]=="equipment" && parts[4]=="commands";
        if (!clock && !platform && !sensor) throw ApiError{404, "not_found", "Run operation not found"};
        const auto key = request.value("Idempotency-Key").toStdString();
        auto& submissions = sessions_.at(owner).submissions;
        if (!key.empty()) {
            if (key.size() > 96) throw ApiError{400, "invalid_key", "Idempotency key is too long"};
            if (const auto it = submissions.find(key); it != submissions.end()) {
                if (it->second.path != request.url().path().toStdString() || it->second.body != request.body())
                    throw ApiError{409, "idempotency_conflict", "Key already used with another request"};
                return response(202, it->second.response);
            }
            if (submissions.size() >= 128) throw ApiError{429, "submission_limit", "Too many keys in this session"};
        }
        if (data.at("expected_generation_id") != run.generation)
            throw ApiError{409, "generation_mismatch", "Refresh the run after a generation change"};
        Json command;
        std::string operation;
        const auto leaseId = data.at("control_lease_id").get<std::string>();
        auto validateSettings=[&](const Json& target){
            if(!target.contains("station")||!data.contains("arguments"))
                throw ApiError{400,"unsupported_station","当前设备没有可用的参数接口"};
            try{return vsgraysim::stations::settings(target.at("station").at("fields"),data.at("arguments"));}
            catch(const std::invalid_argument& e){throw ApiError{400,"invalid_settings",e.what()};}
        };
        if(sensor){
            const auto id=number<uint32_t>(parts[3].toStdString());
            requireLease(run,owner,leaseId,"equipment_control",id);
            if(!run.canOperate(user,id))throw ApiError{403,"seat_required","当前席位未获该装备控制权"};
            const auto* unit=findId(devices,"id",id);
            if(!unit||!unit->value("powered",false)||unit->value("task_policy","")=="stopped")
                throw ApiError{409,"unavailable","设备已关机或任务已停用"};
            operation=data.at("command_id").get<std::string>();
            if(operation=="set_receiver"){
                command={{"command",operation},{"equipment_id",id},{"arguments",validateSettings(*unit)}};
            }else{
            const auto mode=data.at("mode").get<std::string>();
            if(operation!="set_acquisition"||(mode!="standby"&&mode!="single"&&mode!="continuous"))
                throw ApiError{400,"unsupported_mode","不支持该采集模式"};
            command={{"command",operation},{"equipment_id",id},{"mode",mode}};
            }
        } else if (clock) {
            requireLease(run, owner, leaseId, "run_control", 0);
            operation = data.at("command").get<std::string>();
            if (operation == "recover") {
                if (!run.canRecover())
                    throw ApiError{409, "recovery_unavailable", "Worker must be offline with a recovery checkpoint"};
                if(!run.scenario.empty())for(const auto& [_,other]:runs_)
                    if(other.get()!=&run && other->scenario==run.scenario && other->status.value("state","")!="stopped")
                        throw ApiError{409,"world_active","场景已有活动世界"};
                launch(run, run.checkpoint);
                run.startOwner = owner;
                run.pendingJob = newJob(run, "initialize");
                const Json result = {{"job_id", run.pendingJob}, {"run_id", run.id}, {"generation_id", run.generation}};
                admitStarts();
                if (!key.empty()) submissions.emplace(key, Submission{request.url().path().toStdString(), request.body(), result});
                return response(202, result);
            }
            if (operation != "play" && operation != "pause" && operation != "step" &&
                operation != "checkpoint" && operation != "stop" && operation != "radio_validation" && operation != "equipment_task" && operation!="set_weather")
                throw ApiError{400, "unsupported_command", "Unknown run command"};
            command = {{"command", operation}};
            if(operation=="set_weather"){
                const auto revision=number<uint64_t>(data.at("expected_weather_revision"));
                if(!run.status.contains("world_weather")||run.status.at("world_weather").at("revision")!=std::to_string(revision))
                    throw ApiError{409,"weather_conflict","环境已更新，请刷新后重试"};
                try {weather::validate(data.at("arguments"));}
                catch(const std::invalid_argument& e){throw ApiError{400,"invalid_weather",e.what()};}
                command["expected_weather_revision"]=revision;
                command["arguments"]=data.at("arguments");
            }
            if(operation=="equipment_task"){
                const auto id=number<uint32_t>(data.at("equipment_id"));
                const auto action=data.at("action").get<std::string>();
                const auto consumer=data.value("consumer",std::string{});
                if(!id||!findId(devices,"id",id))throw ApiError{404,"equipment_not_found","Equipment is outside this run"};
                if(!run.status.contains("tasks")||std::none_of(run.status.at("tasks").begin(),run.status.at("tasks").end(),
                    [&](const auto& task){return task.value("equipment_id",0u)==id&&task.contains("policy");}))
                    throw ApiError{409,"unmanaged_task","Equipment has no independent measurement task"};
                if(action!="auto"&&action!="stop"&&action!="start"&&action!="restart"&&action!="require"&&action!="release")
                    throw ApiError{400,"unknown_task_action","Invalid task action"};
                if(consumer.size()>80)throw ApiError{400,"invalid_consumer","Consumer id is too long"};
                command.update({{"equipment_id",id},{"action",action},{"consumer",consumer}});
            }
            if (operation == "step") command["expected_tick"] = number<uint64_t>(data.at("expected_tick"));
            if (operation == "radio_validation") {
                const auto mode=data.at("mode").get<std::string>();
                if (!run.status.contains("radio_validation"))
                    throw ApiError{409,"radio_validation_unavailable","当前会话没有传播校验链路"};
                const auto& options=run.status.at("radio_validation").at("options");
                if (std::none_of(options.begin(),options.end(),[&](const auto& option){return option.at("id")==mode;}))
                    throw ApiError{400,"unknown_radio_validation_mode","未知传播校验模式"};
                command["mode"]=mode;
            }
        } else {
            const auto id = number<uint32_t>(parts[3].toStdString());
            requireLease(run, owner, leaseId, "platform_control", id);
            const auto capabilities = run.status.value("prescribed_controls", Json::object());
            const auto found = capabilities.find(std::to_string(id));
            operation = data.at("command_id").get<std::string>();
            if (found == capabilities.end() || (operation != "set_prescribed_course" && operation!="set_drive"))
                throw ApiError{400, "unsupported_command", "Platform does not expose this command"};
            if(operation=="set_drive"){
                command={{"command",operation},{"platform_id",id},{"arguments",validateSettings(*found)}};
            }else{
            const auto& args = data.at("arguments");
            const auto heading = args.at("heading_deg").get<double>();
            const auto speed = args.at("speed_mps").get<double>();
            if (!std::isfinite(heading) || !std::isfinite(speed) || heading < 0 || heading >= 360 ||
                speed < 0 || speed > found->at("max_speed_mps").get<double>())
                throw ApiError{400, "course_range", "Heading or speed exceeds the platform limit"};
            command = {{"command", operation}, {"platform_id", id}, {"heading_deg", heading}, {"speed_mps", speed}};
            if(args.contains("climb_mps")){
                if(!args.at("climb_mps").is_number()||!found->contains("max_climb_mps"))
                    throw ApiError{400,"unsupported_climb","该平台不支持升降率控制"};
                const auto climb=args.at("climb_mps").get<double>();
                if(!std::isfinite(climb)||std::abs(climb)>found->at("max_climb_mps").get<double>())
                    throw ApiError{400,"climb_range","升降率超出仿真允许范围"};
                command["climb_mps"]=climb;
            }
            }
        }
        if (!run.status.value("initialized", false) || !run.process.running())
            throw ApiError{409, "run_unavailable", "World is not ready"};
        publishDemand(run);
        const auto settings=command.value("arguments",Json(nullptr));
        auto result = queue(run, operation, std::move(command), leaseId);
        auto& job=jobs_.at(result.at("job_id").get<std::string>());
        job["operator"]=user;
        if(operation=="set_weather")job["setpoint"]=settings;
        if(platform){
            job["platform_id"]=parts[3].toStdString();
            if(!settings.is_null())job["setpoint"]=settings;
            else {
            const auto& args=data.at("arguments");
            job["setpoint"]={{"heading_deg",args.at("heading_deg")},{"speed_mps",args.at("speed_mps")}};
            if(args.contains("climb_mps"))job["setpoint"]["climb_mps"]=args.at("climb_mps");
            }
        }
        if(sensor){
            job["equipment_id"]=parts[3].toStdString();
            job["mode"]=settings.is_null()?data.at("mode").get<std::string>():settings.dump();
        }
        if (!key.empty()) submissions.emplace(key, Submission{request.url().path().toStdString(), request.body(), result});
        return response(202, result);
    }
    throw ApiError{404, "not_found", "Run resource not found"};
}

// One manifest is the commit point for the complete world and its seat map.
// Sessions, applications, jobs, leases and GPU handles never survive a restart.
void SimulationService::persist(Run& r) {
    if(stateRoot_.isEmpty()||r.checkpoint.isEmpty()||!r.status.contains("recovery_tick"))return;
    const auto path=stateRoot_+"/"+QString::fromStdString(r.id);
    const auto pin=QFileInfo(r.checkpoint).absoluteDir().dirName();
    const bool stopped=r.phase()=="stopped";
    if(pin==r.committedPin && r.committedSeats==r.seatRevision && stopped==r.committedStop)return;
    if(pin==r.committedPin&&r.committedStop&&!stopped)return;
    if(r.checkpoint!=path+"/"+pin+"/recovery.json")return;
    const Json manifest={{"version",1},{"id",r.id},{"owner",r.account},{"creator",r.creator},
        {"seats",r.seats},{"equipment_operators",r.operators},{"excluded",r.excluded},{"revision",r.seatRevision},
        {"scenario",r.scenario},{"scenario_name",r.scenarioName},
        {"deployed",QFileInfo::exists(path+"/"+pin+"/deployment-equipment.json")},{"project",r.project},{"publication",r.publishedRevision},
        {"layout",r.layoutSnapshotId},{"parent",r.parentArchive},{"pin",pin.toStdString()},
        {"tick",r.status.at("recovery_tick")},{"stopped",stopped}};
    QSaveFile file(path+"/manifest.json");
    const auto bytes=QByteArray::fromStdString(manifest.dump());
    if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit()){
        r.status["persistence_error"]="无法提交实例恢复记录";
        return;
    }
    r.status.erase("persistence_error");
    if(!r.committedPin.isEmpty() && pin!=r.committedPin)QDir(path+"/"+r.committedPin).removeRecursively();
    r.committedPin=pin;
    r.committedSeats=r.seatRevision;
    r.committedStop=stopped;
}

bool SimulationService::restoreRuns(const QString& catalog,const std::string& node) {
    auto base=qEnvironmentVariable("VSGRAYSIM_STATE_DIR",QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/live-v1");
    const auto key=QCryptographicHash::hash(catalog.toUtf8()+'\0'+QByteArray::fromStdString(node)+'\0'+
        QFileInfo(qEnvironmentVariable("VSGRAYSIM_ACCOUNTS_FILE")).canonicalFilePath().toUtf8(),QCryptographicHash::Sha256);
    stateRoot_=QDir(base).absoluteFilePath(QString::fromLatin1(key.toHex()));
    if(!QDir().mkpath(stateRoot_))return false;
    QFile::setPermissions(stateRoot_,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner);
    stateLock_=std::make_unique<QLockFile>(stateRoot_+"/service.lock");
    stateLock_->setStaleLockTime(0);
    if(!stateLock_->tryLock()){qCritical("Instance store already in use");return false;}
    // Restore shared snapshots before their worlds. Never merge a user's private draft on join.
    const QRegularExpression listingId("^pub-[a-f0-9-]{36}$");
    for(const auto& file:QDir(stateRoot_+"/listings").entryInfoList({"pub-*.json"},QDir::Files|QDir::NoSymLinks)){
        try{
            const auto entry=readJson(file.absoluteFilePath());
            const auto id=file.completeBaseName().toStdString();
            const auto publisher=entry.at("publisher").get<std::string>();
            if(!listingId.match(file.completeBaseName()).hasMatch()||entry.at("scenario_id")!=id||
               entry.at("host_node")!=node||entry.at("access")!="participants"||
               (accounts_.enabled()?!accounts_.contains(publisher):!publisher.empty())||
               !entry.at("listing_revision").is_number_unsigned()||!entry.at("payload").is_object()||
               !entry.at("layout_snapshot_id").is_string()||lobby_.contains(id))
                throw std::runtime_error("invalid identity");
            listing::name(entry.at("name"),lobby_,publisher);
            listing::summary(entry);
            lobby_.emplace(id,entry);
        }catch(...){qWarning("Skipping invalid lobby publication %s",qPrintable(file.fileName()));}
    }
    const QRegularExpression validPin("^[a-f0-9-]{36}-[0-9]+$");
    for(const auto& dir:QDir(stateRoot_).entryInfoList({"r*"},QDir::Dirs|QDir::NoSymLinks)){
        const auto id=dir.fileName();
        bool ok=false;
        const uint64_t n=id.mid(1).toULongLong(&ok);
        if(!ok||!n||id!="r"+QString::number(n))continue;
        nextRun_=std::max(nextRun_,n);
        const auto path=dir.absoluteFilePath();
        if(!QFileInfo::exists(path+"/manifest.json"))continue;
        try{
            const auto m=readJson(path+"/manifest.json");
            auto run=std::make_unique<Run>();
            auto& r=*run;
            r.id=id.toStdString();
            r.account=m.at("owner");
            r.creator=m.at("creator");
            r.scenario=m.at("scenario");
            r.project=m.at("project");
            r.publishedRevision=m.at("publication");
            r.parentArchive=m.at("parent");
            r.layoutSnapshotId=m.at("layout");
            r.committedPin=QString::fromStdString(m.at("pin").get<std::string>());
            const auto valid=[&](const std::string& user){return accounts_.enabled()?accounts_.contains(user):user.empty();};
            const auto project=std::find_if(catalog_.begin(),catalog_.end(),[&](const Json& item){
                return item.at("project_id")==r.project&&item.at("published_revision_id")==r.publishedRevision;
            });
            if(m.at("version")!=1||m.at("id")!=r.id||!valid(r.account)||!valid(r.creator)||
               !validPin.match(r.committedPin).hasMatch()||project==catalog_.end())throw std::runtime_error("identity or version");
            const auto folder=path+"/"+r.committedPin;
            r.checkpoint=folder+"/recovery.json";
            const auto policy=readJson(folder+"/measurement-policy.json");
            if(!QFileInfo::exists(r.checkpoint)||policy.at("tick")!=m.at("tick")||
               (policy.contains("cloud")&&!QFileInfo::exists(folder+"/cloud-state.bin")))
                throw std::runtime_error("incomplete checkpoint");
            r.topic=QDir(root_).filePath(QString::fromStdString(project->at("topic").get<std::string>()));
            r.coastalPreview=project->value("coastal_radar_preview",false);
            r.seats=m.at("seats").get<decltype(r.seats)>();
            std::erase_if(r.seats,[&](const auto& seat){return !valid(seat.first);});
            if(m.contains("equipment_operators")){
                r.operators=m.at("equipment_operators").get<decltype(r.operators)>();
                std::erase_if(r.operators,[&](const auto& e){return !r.seats.contains(e.second);});
            }
            r.excluded=m.at("excluded").get<decltype(r.excluded)>();
            r.committedSeats=m.at("revision");
            r.seatRevision=r.committedSeats+1;
            r.committedStop=m.at("stopped");
            if(!r.scenario.empty()){
                // Delisting stops admission, never invalidates an existing checkpoint.
                if((!r.committedStop&&activeWorld(r.scenario)) ||
                   (m.value("deployed",true)&&!QFileInfo::exists(folder+"/deployment-equipment.json")))
                    throw std::runtime_error("scenario mismatch");
                if(!r.layoutSnapshotId.empty()&&r.scenario.starts_with("pub-")){
                    r.scenarioName=m.at("scenario_name");
                }else{
                    const auto& s=lobby_.at(r.scenario);
                    if(s.at("project_id")!=r.project||s.at("published_revision_id")!=r.publishedRevision)
                        throw std::runtime_error("scenario version");
                    r.scenarioName=s.at("name");
                }
            }
            if(r.committedStop){
                r.generation=uniqueId();
                r.directory=folder;
                r.status={{"generation",r.generation},{"state","stopped"},{"initialized",false},
                    {"running",false},{"tick",m.at("tick")},{"recovery_tick",m.at("tick")}};
            }else{
                launch(r,r.checkpoint);
                r.pendingJob=newJob(r,"initialize");
            }
            runs_.emplace(id.toStdString(),std::move(run));
        }catch(...){qWarning("Skipped invalid or incompatible instance %s",qPrintable(id));}
    }
    return true;
}

void SimulationService::launch(Run& run, const QString& checkpoint) {
    const auto previous = run.generation;
    const auto generation = uniqueId();
    const auto directory = cache_.path() + "/" + QString::fromStdString(run.id + "/" + generation.substr(0, 12));
    const auto ipc = directory + "/ipc";
    if (!QDir().mkpath(ipc)) throw ApiError{503, "storage_unavailable", "Cannot allocate worker storage"};
    const auto oldCheckpoint = checkpoint;
    if (oldCheckpoint.isEmpty() && !run.initialLayout.empty()) {
        QSaveFile layout(directory + "/layout.json");
        const auto bytes = QByteArray::fromStdString(run.initialLayout.dump());
        if (!layout.open(QIODevice::WriteOnly) || layout.write(bytes) != bytes.size() || !layout.commit()) {
            QDir(directory).removeRecursively();
            throw ApiError{503, "storage_unavailable", "Cannot stage draft for the run"};
        }
    }
    run.directory = directory;
    run.generation = generation;
    if(!previous.empty()){
        run.applications.clear();
        run.successor.clear();
        ++run.seatRevision;
    }
    run.history={};
    run.checkpointDirty=false;
    run.history.append(Json::object(),!oldCheckpoint.isEmpty()?"recover":"launch",run.id,run.account);
    run.seq = 0;
    run.demand = nullptr;
    run.browserSurface = nullptr;
    run.lastAck = nullptr;
    run.browserSurfaceModified = {};
    run.browserSurfaceSize = -1;
    run.recovered = !oldCheckpoint.isEmpty();
    run.statusBytes=-1;
    run.status = {{"generation", run.generation}, {"state", "loading"}, {"stage", "awaiting_worker"},
                  {"initialized", false}, {"running", false}, {"voxel_source", true}};
    for (auto it = leases_.begin(); it != leases_.end();) {
        if (it->second.run == run.id && it->second.generation == previous) it = leases_.erase(it);
        else ++it;
    }
    run.ticket.reset();
    run.launch={};
    run.launch.workingDirectory=root_.toStdString();
    run.launch.executable=QCoreApplication::applicationFilePath().toStdString();
    auto& environment=run.launch.environment;
    if(!stateRoot_.isEmpty())environment["VSGRAYSIM_INSTANCE_ROOT"]=stateRoot_.toStdString()+"/"+run.id;
    environment["VSGRAYSIM_IPC_DIRECTORY"]=ipc.toStdString();
    // Keep frequently replaced volume pages off persistent storage where tmpfs is available.
    // The supervisor owns this generation's directory, including after a worker crash.
    run.cloudStorage.reset();
    if (QFileInfo("/dev/shm").isWritable()) {
        auto storage=std::make_unique<QTemporaryDir>("/dev/shm/vsgraysim-cloud-XXXXXX");
        if (storage->isValid()) run.cloudStorage=std::move(storage);
    }
    environment["VSGRAYSIM_CLOUD_PUBLICATION_DIR"]=(run.cloudStorage?run.cloudStorage->path():directory).toStdString();
    environment["VSGRAYSIM_COASTAL_PREVIEW"]=run.coastalPreview?"1":"0";
    environment["VSGRAYSIM_MANAGED_RUN"]="1";
    environment["VSGRAYSIM_ACCOUNT_RUN"]=run.account.empty()?"0":"1";
    run.startArguments = {"--engine-worker", run.topic, run.directory, QString::fromStdString(run.generation)};
    if (run.recovered) run.startArguments << oldCheckpoint;
    run.enqueued = Clock::now();
    run.queueMs = 0;
    startupQueue_.push_back(run.id);
}

void SimulationService::admitStarts() {
    if (startupQueue_.empty()) return;
    scheduler_.sample();
    while(!startupQueue_.empty()){
        if(accounts_.size()>1) {
            std::map<std::string,size_t> live;
            for(const auto& [id,run]:runs_) if(run->ticket) ++live[run->creator];
            const auto eligible=std::find_if(startupQueue_.begin(),startupQueue_.end(),[&](const auto& id) {
                const auto it=runs_.find(id);
                return it==runs_.end() || live[it->second->creator]<accountSlots_;
            });
            if(eligible==startupQueue_.end()) break;
            std::rotate(startupQueue_.begin(),eligible,std::next(eligible));
        }
        const auto found=runs_.find(startupQueue_.front());
        if(found==runs_.end()||found->second->startArguments.isEmpty()){startupQueue_.pop_front();continue;}
        auto& run=*found->second;
        auto ticket=scheduler_.request(scheduling::Role::World,{std::min(2u,scheduler_.limits().total.cpu),1536,256});
        if(!ticket) {
            const auto& limit=scheduler_.limits().total;
            if(limit.ramMiB>=1536&&limit.gpuMiB>=256&&Clock::now()-run.enqueued<3min)break;
            startupQueue_.pop_front();
            const std::string error="Worker admission failed: "+scheduler_.reason();
            jobs_.at(run.pendingJob).update({{"state","failed"},{"phase","capacity"},{"error",error}});
            run.status.update({{"state","fault"},{"stage","capacity"},{"error",error}});
            run.pendingJob.clear();
            run.startArguments.clear();
            continue;
        }
        startupQueue_.pop_front();
        const auto now = Clock::now();
        run.queueMs = std::chrono::duration_cast<std::chrono::milliseconds>(now-run.enqueued).count();
        if (!run.layoutSnapshotId.empty() && !run.recovered && run.queueMs > 0) {
            // A queued run can wait while a project is being republished.
            // Verify the exact publication again before the worker opens it.
            std::string error;
            try {
                workspaceFor(run.account).publishedLayout(run.topic, run.project, run.publishedRevision, run.layoutSnapshotId);
            } catch (const WorkspaceError& failure) {
                error = failure.message;
            } catch (const std::exception& failure) {
                error = failure.what();
            }
            if (!error.empty()) {
                jobs_.at(run.pendingJob).update({{"state","failed"},{"phase","publication_unavailable"},{"error",error}});
                run.status.update({{"state","fault"},{"stage","publication_unavailable"},{"error",error}});
                run.pendingJob.clear();
                run.startArguments.clear();
                continue;
            }
        }
        run.launch.environment["VSGRAYSIM_INSTANCE_HELPERS"]=std::to_string(ticket->cost.cpu>1?ticket->cost.cpu-1:0);
        run.deadline = now + 3min;
        run.status["stage"] = run.recovered ? "checkpoint_recovery" : "project";
        jobs_.at(run.pendingJob)["phase"] = "worker_loading";
        for(const auto& arg:run.startArguments)run.launch.arguments.push_back(arg.toStdString());
        run.startArguments.clear();
        try {
            run.process.start(run.launch);
            run.ticket=std::move(ticket);
            run.ticket->pid=run.process.pid();
        } catch(const std::exception& e){
            run.status.update({{"state","fault"},{"error",e.what()}});
            run.deadline=now;
        }
    }
}

SimulationService::Json SimulationService::clusterStatus() const {
    Json cluster={{"enabled",false}};
    const auto socket=qEnvironmentVariable("VSGRAYSIM_MEASUREMENT_HUB");
    if(!socket.isEmpty()){
        cluster={{"enabled",true},{"online",false},{"nodes",Json::array()}};
        const auto path=socket+".json";
        const QFileInfo info(path);
        if(info.isFile()&&info.size()<131072&&info.lastModified().msecsTo(QDateTime::currentDateTime())<4000){
            QFile file(path);
            if(file.open(QIODevice::ReadOnly)){
                auto report=Json::parse(file.read(131072).toStdString(),nullptr,false);
                if(report.is_object()&&report.contains("protocol")&&report["protocol"]==1&&report["nodes"].is_array())
                    cluster=std::move(report);
            }
        }
    }
    return cluster;
}

SimulationService::Json SimulationService::schedulerStatus(const std::string& account) const {
    Json workers = Json::array();
    Json waiting = Json::array();
    for (const auto& [id, run] : runs_) if (run->account==account && run->process.running())
        workers.push_back({{"run_id", id}, {"generation_id", run->generation}, {"pid", run->process.pid()},
                           {"state", run->status.value("state", "")}, {"queue_ms", run->queueMs},
                           {"rss_bytes",run->ticket?run->ticket->usage.rss:0},
                           {"cpu_percent",run->ticket?run->ticket->usage.cpuPercent:0.},
                           {"threads",run->ticket?run->ticket->usage.threads:0}});
    for (const auto& id : startupQueue_) {
        const auto it = runs_.find(id);
        if (it == runs_.end() || it->second->account!=account || it->second->startArguments.isEmpty()) continue;
        const auto& run = *it->second;
        waiting.push_back({{"run_id", id}, {"generation_id", run.generation},
                           {"queue_ms", std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-run.enqueued).count()}});
    }
    auto used=scheduler_.nodeUsage();
    auto limit=scheduler_.limits().total;
    const auto& load=scheduler_.pressure();
    const auto cluster=clusterStatus();
    return {{"cluster",cluster},{"node", qEnvironmentVariable("VSGRAYSIM_NODE_ID","local").toStdString()}, {"max_world_workers", maxWorldWorkers_},{"account_world_limit",accountSlots_},
            {"renderers",account.empty()?workspace_->workerStatus():spaces_.at(account).workspace->workerStatus()},
            {"resources",{{"cpu_slots",limit.cpu},{"cpu_reserved",used.cpu},{"cpu_busy_pct",load.cpuBusy},
              {"ram_mib",limit.ramMiB},{"ram_reserved_mib",used.ramMiB},{"ram_available_mib",load.availableMiB},
              {"gpu_mib",limit.gpuMiB==UINT64_MAX?Json(nullptr):Json(limit.gpuMiB)},{"gpu_reserved_mib",used.gpuMiB},
              {"gpu_free_mib",load.freeGpuMiB},{"gpu_busy_pct",load.gpuBusy},{"deferred_checks",scheduler_.deferred()},
              {"last_limit",scheduler_.reason()}}},
            {"max_concurrent_loads", maxConcurrentLoads_}, {"workers", std::move(workers)}, {"waiting", std::move(waiting)}};
}

// The service event loop owns world reservations, including loading and faulted worlds.
SimulationService::Run* SimulationService::activeWorld(const std::string& scenario) const {
    for(const auto& [_,r]:runs_)
        if(r->scenario==scenario && r->status.value("state","")!="stopped")return r.get();
    return nullptr;
}

SimulationService::Json SimulationService::lobbyRows(const std::string& account) const {
    auto rows=Json::array();
    for(const auto& [id,entry]:lobby_) {
        Json item=Json::object();
        for(const auto* field:{"scenario_id","name","project_id","published_revision_id","host_node","access","environment"})
            if(entry.contains(field))item[field]=entry.at(field);
        if(entry.contains("publisher")){
            item.update(listing::summary(entry));
            item["can_manage"]=entry.at("publisher")==account;
        }
        item["state"]="idle";
        if(auto* r=activeWorld(id)) {
            if(r->excluded.contains(account)){
                if(item.value("can_manage",false)){
                    item["restricted"]=true;
                    item["state"]="restricted";
                    rows.push_back(std::move(item));
                }
                continue;
            }
            item["state"]=r->phase();
            item["members"]=r->seats.size()+1;
            item["role"]=r->visible(account)?r->controlStatus(account).at("role"):Json("available");
            item["tick"]=std::to_string(r->status.value("tick",uint64_t{}));
            item["seconds"]=r->status.value("sim_time",0.);
            if(r->status.contains("world_weather"))item["sample"]=r->status.at("world_weather");
            if(r->visible(account)){
                item["roster"]=roster(*r,account);
                item["recovered"]=r->recovered;
                item["durable"]=r->durable();
                item["lifecycle"]=r->lifecycle();
                if(account==r->account){
                    item["recoverable"]=r->canRecover();
                    for(auto k:{"recovery_tick","simulation_cycle_p95_ms","wall_interval_p95_ms","error"})
                        if(r->status.contains(k))item[k]=r->status.at(k);
                    // Publish a bounded summary. Detailed process paths, PIDs and consumer IDs stay in the manager.
                    auto& compute=item["compute"]=Json::array();
                    size_t total=0;
                    if(r->status.contains("tasks"))for(const auto& task:r->status.at("tasks")){
                        const auto key=task.value("id","");
                        if(key!="world.time" && !key.starts_with("platform.") && !key.starts_with("equipment.") &&
                           !key.starts_with("worker."))continue;
                        if(++total>16)continue;
                        Json row;
                        for(auto k:{"id","name","backend","state","remote","node","published","published_per_s","p95_ms","type"})
                            if(task.contains(k))row[k]=task.at(k);
                        if(item["state"]=="fault"){row["state"]="fault";row["published_per_s"]=0.;}
                        compute.push_back(std::move(row));
                    }
                    item["task_count"]=total;
                }
                item["run_id"]=r->id;
                item["generation_id"]=r->generation;
                for(const auto* field:{"platforms","equipment"})
                    item[field]=r->status.contains(field)?r->status.at(field).size():0;
                if(account!=r->account && r->seats.at(account)!=0){
                    const auto seat=r->seats.at(account);
                    item["platform_id"]=seat;
                    if(r->status.contains("platforms"))
                        if(auto* p=findId(r->status.at("platforms"),"platform_id",seat))
                            item["platform_name"]=p->value("name","");
                }
            }
        }
        rows.push_back(std::move(item));
    }
    return rows;
}

SimulationService::Json SimulationService::monitorSnapshot(const std::string& account,bool brief) const {
    Json list=Json::array();
    for(const auto& [id,run]:runs_) if(run->account==account || (brief&&run->visible(account))) {
        const auto& status=run->status;
        Json summary={{"run_id",id},{"project_id",run->project},{"published_revision_id",run->publishedRevision},{"layout_snapshot_id",run->layoutSnapshotId},{"generation_id",run->generation},
            {"clock",{{"tick",std::to_string(status.value("tick",uint64_t(0)))},{"sim_time_s",status.value("sim_time",0.)}}},
            {"worker_admission",{{"state",run->startArguments.isEmpty()?"admitted":"queued"}}},
            {"fixed_step_s",status.value("fixed_step_seconds",0.)}};
        for(const auto* field:{"state","initialized","error","single_step_complete_ms","checkpoint_ms"})
            if(status.contains(field)) summary[field]=status.at(field);
        summary["role"]=run->controlStatus(account).at("role");
        run->labelWorld(summary);
        if(!brief)for(const auto* field:{"tasks","process_pool","measurement_pipeline","time_alignment","persistence_error","worker_tick_p95_ms","simulation_cycle_p95_ms",
                "wall_interval_p95_ms","telemetry_window_s","pacing_policy"})
            if(status.contains(field)) summary[field]=status.at(field);
        if(!brief&&run->lastAck.is_object())summary["last_ack"]=run->lastAck;
        if(account!=run->account){
            summary.erase("error");
            summary.erase("layout_snapshot_id");
        }
        summary["recoverable"]=account==run->account && run->canRecover();
        summary["state"]=run->phase();
        summary["lifecycle"]=run->lifecycle();
        if (summary.value("state","")==std::string("stopped") || summary.value("state","")==std::string("fault")) {
            if (summary.contains("tasks")) for(auto& task:summary["tasks"]) {
                task["state"]=summary["state"]; task["pid"]=0; task["published_per_s"]=0.;
                if(task.contains("rss_mib")){task["rss_mib"]=0;task["mode"]="已退出";}
            }
            if(summary.contains("process_pool")) for(auto& worker:summary["process_pool"]["workers"]){
                worker["pid"]=0;worker["state"]=summary["state"];
                for(auto key:{"rss_mib","reserved_ram_mib","reserved_gpu_mib","pending"})if(worker.contains(key))worker[key]=0;
            }
            if(summary.contains("measurement_pipeline"))
                summary["measurement_pipeline"].update({{"active_workers",0},{"pending",0},{"staged_ticks",0}});
        }
        list.push_back(std::move(summary));
    }
    auto scheduler=schedulerStatus(account);
    if(brief){
        for(auto key:{"workers","renderers","resources"})scheduler.erase(key);
        const auto& load=scheduler_.pressure();
        if(load.gpuBusy>=0)scheduler["gpu_busy_pct"]=load.gpuBusy;
        if(load.deviceMiB)scheduler["gpu_free_mib"]=load.freeGpuMiB;
        if(scheduler["cluster"].contains("nodes"))
            for(auto& node:scheduler["cluster"]["nodes"]){
                Json summary;
                for(auto k:{"id","active","slots","gpu_pct","gpu_free_mib","heartbeat_ms","draining"})
                    if(node.contains(k))summary[k]=node.at(k);
                node=std::move(summary);
            }
    }
    Json snapshot={{"account",account},{"runs",std::move(list)},{"scheduler",std::move(scheduler)}};
    if(brief)snapshot["scenarios"]=lobbyRows(account);
    return snapshot;
}

// Bounded, read-only projection shared by Qt and browser. Do not expose worker
// paths, other accounts' jobs, process IDs or scheduling controls to observers.
SimulationService::Json SimulationService::resourceSummary(const Run& r) const {
    const auto& status=r.status;
    const auto& load=scheduler_.pressure();
    Json out={{"node",qEnvironmentVariable("VSGRAYSIM_NODE_ID","local").toStdString()},
        {"tasks",status.contains("tasks")?status.at("tasks").size():0}};
    if(status.contains("process_pool")&&status.at("process_pool").contains("workers")){
        std::set<std::string> nodes;
        for(const auto& worker:status.at("process_pool").at("workers"))
            if(worker.value("remote",false)&&worker.value("pid",0)>0&&worker.contains("node"))nodes.insert(worker.at("node").get<std::string>());
        out["remote_nodes"]=nodes;
    }
    if(load.gpuBusy>=0)out["gpu_busy_pct"]=load.gpuBusy;
    if(load.cpuBusy>=0)out["cpu_busy_pct"]=load.cpuBusy;
    if(status.contains("simulation_cycle_p95_ms"))out["cycle_p95_ms"]=status.at("simulation_cycle_p95_ms");
    if(status.contains("measurement_pipeline")){
        const auto& p=status.at("measurement_pipeline");
        for(const auto* k:{"active_workers","pending"})if(p.contains(k))out[k]=p.at(k);
    }
    return out;
}

// Resource detail has the same authority boundary as the world. Work units
// stay separate: summing render submissions, world ticks and products would
// yield a rate that cannot be interpreted.
SimulationService::Json SimulationService::resourceDetails(const Run& r) const {
    const auto now=Clock::now();
    const auto& status=r.status;
    const auto state=status.value("state","");
    if(r.metricsGeneration==r.generation&&r.metricsState==state&&now<r.metricsDeadline)
        return r.metrics;
    const auto local=qEnvironmentVariable("VSGRAYSIM_NODE_ID","local").toStdString();
    const auto& load=scheduler_.pressure();
    Json rows=Json::array(),devices=Json::array(),nodes=Json::array();
    Json host={{"node",local},{"kind","node"},{"state","online"},{"local",true}};
    if(load.gpuBusy>=0)host["gpu_pct"]=load.gpuBusy;
    if(load.cpuBusy>=0)host["cpu_pct"]=load.cpuBusy;
    if(load.availableMiB)host["available_mib"]=load.availableMiB;
    if(load.deviceMiB)host["gpu_free_mib"]=load.freeGpuMiB;
    nodes.push_back(std::move(host));
    const auto cluster=clusterStatus();
    if(cluster.contains("nodes"))for(const auto& item:cluster.at("nodes")){
        if(!item.is_object()||!item.contains("id")||!item.at("id").is_string())continue;
        Json row={{"node",item.at("id")},{"kind","node"},{"local",false},
                  {"state",item.value("draining",false)?"draining":"online"}};
        for(auto k:{"cpu_pct","gpu_pct","heartbeat_ms","slots","active","available_mib","gpu_free_mib"})
            if(item.contains(k)&&item.at(k).is_number())row[k]=item.at(k);
        nodes.push_back(std::move(row));
    }
    std::set<int> owners;
    const auto path=r.directory+"/status.json";
    if(!r.directory.isEmpty()){
        workspace_->appendRunProcesses(path,rows,owners);
        for(const auto& [_,space]:spaces_)if(space.workspace)
            space.workspace->appendRunProcesses(path,rows,owners);
    }
    for(auto& row:rows){row["node"]=local;row["local"]=true;}
    if(r.process.pid()>0&&status.contains("tasks"))for(const auto& task:status.at("tasks")){
        const auto id=task.value("id","");
        const bool world=id=="world.time",worker=id.starts_with("worker.");
        if(!world&&!worker&&!id.starts_with("equipment."))continue;
        const bool remote=task.value("remote",false);
        const auto node=remote?task.value("node",""):local;
        const auto kind=world?"world":worker?"measurement":"equipment";
        Json row={{"id",id},{"node",node},{"kind",kind},{"local",!remote},
                  {"state",task.value("state","")},{"unit",world?"step":"product"}};
        if(task.value("pid",0)>0)row["pid"]=task.at("pid");
        for(auto k:{"name","published","rss_mib","shared_batches","compute_samples","worker_slot",
                    "device_uuid","active_queues_peak","graph_tasks","trace_strips","shared_refits","queue_submissions"})
            if(task.contains(k))row[k]=task.at(k);
        if(task.contains("published_per_s"))row["rate"]=task.at("published_per_s");
        if(world){
            if(status.contains("simulation_cycle_p95_ms"))row["p95_ms"]=status.at("simulation_cycle_p95_ms");
            if(r.ticket){
                row["cpu_pct"]=r.ticket->usage.cpuPercent;
                row["rss_mib"]=r.ticket->usage.rss/1048576;
            }
        }else{
            if(task.contains("compute_p95_ms"))row["p95_ms"]=task.at("compute_p95_ms");
            if(worker&&task.contains("p95_ms"))row["rpc_p95_ms"]=task.at("p95_ms");
        }
        if(world||worker)rows.push_back(std::move(row));
        else devices.push_back(std::move(row));
    }
    // Separate a remote agent from the host even when both have the same name.
    for(const auto& row:rows){
        if(row.at("node")==""||!row.contains("pid"))continue;
        auto it=std::find_if(nodes.begin(),nodes.end(),[&](const auto& n){
            return n.at("local")==row.at("local")&&n.at("node")==row.at("node");
        });
        if(it==nodes.end()){
            nodes.push_back({{"node",row.at("node")},{"local",false},{"kind","node"},{"state","offline"}});
            it=nodes.end()-1;
        }
        auto& n=*it;
        n["processes"]=n.value("processes",0)+1;
        if(row.at("kind")=="world"&&!n.contains("unit")){
            n["unit"]="step";
            for(auto key:{"p95_ms","rate"})if(row.contains(key))n[key]=row.at(key);
        }
        if(row.at("kind")!="measurement")continue;
        if(n.value("unit","")=="step"){n.erase("rate");n.erase("p95_ms");}
        n["unit"]="product";
        if(row.contains("rate"))n["rate"]=n.value("rate",0.)+row.at("rate").get<double>();
        if(row.contains("p95_ms"))n["p95_ms"]=std::max(n.value("p95_ms",0.),row.at("p95_ms").get<double>());
    }
    r.metricsGeneration=r.generation;
    r.metricsState=state;
    r.metricsDeadline=now+400ms;
    r.metrics={{"nodes",std::move(nodes)},{"processes",std::move(rows)},{"devices",std::move(devices)},
               {"cluster_enabled",cluster.value("enabled",false)},{"cluster_online",cluster.value("online",false)}};
    return r.metrics;
}

SimulationService::Json SimulationService::directorStatus(Run& r,const std::string& account) const {
    const auto& status=r.status;
    Json state={{"run_id",r.id},{"generation_id",r.generation},{"project_id",r.project},
        {"published_revision_id",r.publishedRevision},{"clock",{{"tick",std::to_string(status.value("tick",uint64_t{}))},
        {"sim_time_s",status.value("sim_time",0.)},{"content_revision",std::to_string(status.value("content_revision",uint64_t{}))}}}};
    r.labelWorld(state);
    state["recoverable"]=r.account==account&&r.canRecover();
    state["resource_summary"]=resourceSummary(r);
    if(account==r.account)state["resource_details"]=resourceDetails(r);
    state["clock"]["state_revision"]=std::to_string(status.value("state_revision",uint64_t{}));
    for(auto field:{"platforms","prescribed_controls","equipment","initialized","state","error","radio_validation","local_cloud","world_weather","fixed_step_seconds"})
        if(status.contains(field))state[field]=status.at(field);
    if(status.contains("earth")&&status.at("earth").contains("geo_anchor"))
        state["geo_anchor"]=status.at("earth").at("geo_anchor");
    if(!r.startArguments.isEmpty())state["state"]="queued";
    return r.forViewer(std::move(state),account);
}

void SimulationService::pushMonitors(){
    const auto now=Clock::now();
    if(monitors_.empty())return;
    const bool regular=now>=nextMonitor_;
    if(regular)nextMonitor_=now+240ms;
    // A snapshot supersedes its predecessor. Serialize once per account and view,
    // with no per-subscriber history or unbounded write queue.
    std::map<std::pair<std::string,int>,QByteArray> packets;
    const auto seq=++monitorSequence_;
    for(auto it=monitors_.begin();it!=monitors_.end();){
        auto& stream=*it->second;
        auto session=sessions_.find(it->first);
        if(stream.responder.isResponseCanceled()||session==sessions_.end()||
           session->second.expiry<=now||now>=stream.deadline||stream.bytes>=2*1024*1024){
            stream.finish();
            it=monitors_.erase(it);
            continue;
        }
        if(!regular&&!stream.urgent){++it;continue;}
        stream.urgent=false;
        const auto& account=session->second.account;
        auto& packet=packets[{account,stream.control?2:int(stream.brief)}];
        if(packet.isEmpty()){
            Json snapshot;
            if(stream.control){
                auto list=Json::array();
                for(const auto& [_,r]:runs_)if(r->visible(account)){
                    list.push_back(directorStatus(*r,account));
                }
                snapshot={{"account",account},{"runs",std::move(list)}};
            }else snapshot=monitorSnapshot(account,stream.brief);
            snapshot["sequence"]=seq;
            snapshot["server_ms"]=QDateTime::currentMSecsSinceEpoch();
            packet="event: monitor\ndata: "+QByteArray::fromStdString(snapshot.dump())+"\n\n";
        }
        stream.responder.writeChunk(packet);
        stream.bytes+=size_t(packet.size());
        ++it;
    }
}

void SimulationService::poll() {
    scheduler_.sample();
    workspace_->sweep();
    for (auto& [name,space]:spaces_) if(space.workspace) space.workspace->sweep();
    const auto now = Clock::now();
    std::erase_if(sessions_, [&](const auto& entry) { return entry.second.expiry <= now; });
    std::erase_if(leases_, [&](const auto& entry) {
        return entry.second.expiry <= now || !sessions_.contains(entry.second.owner) || !runs_.contains(entry.second.run);
    });
    for (auto& [id, run] : runs_) {
        refresh(*run);
        publishDemand(*run);
        dispatchNext(*run);
    }
    admitStarts();
    flushFrameWaiters();
    flushSurfaceWaiters();
    pushMonitors();
}

QHttpServerResponse SimulationService::surface(const Run& run, const QByteArray& after) const {
    const auto& latest=run.browserSurface;
    if (!latest.is_object() || latest.value("generation_id",std::string{})!=run.generation ||
        latest.value("surface_revision",std::string{})==after.toStdString()) return response(204);
    return response(200,latest);
}

void SimulationService::flushSurfaceWaiters() {
    const auto now=Clock::now();
    for (auto it=surfaceWaiters_.begin();it!=surfaceWaiters_.end();) {
        auto& waiting=*it->second;
        const auto run=runs_.find(waiting.run);
        auto result=[&]() -> QHttpServerResponse {
            if (!sessions_.contains(it->first)) return response(401,{{"code","session_required"},{"message","Open a client session"}});
            if (run==runs_.end() || !run->second->visible(sessions_.at(it->first).account) || run->second->generation!=waiting.generation)
                return response(409,{{"code","generation_mismatch"},{"message","会话版本已更新"}});
            return surface(*run->second,waiting.after);
        }();
        if (result.statusCode()==Status::NoContent && now<waiting.deadline) {++it;continue;}
        waiting.responder.sendResponse(noCache(std::move(result)));
        it=surfaceWaiters_.erase(it);
    }
}

void SimulationService::flushFrameWaiters() {
    const auto now = Clock::now();
    for (auto it = frameWaiters_.begin(); it != frameWaiters_.end();) {
        auto& waiting = *it->second;
        auto result = [&]() -> QHttpServerResponse {
            try {
                const auto session = sessions_.find(it->first.first);
                if (session == sessions_.end() || session->second.expiry <= now)
                    return response(401, {{"code","session_required"},{"message","Open a client session"}});
                return frameResponse(workspaceFor(session->second.account).frame(it->first.first,it->first.second,waiting.after));
            } catch (const WorkspaceError& error) {
                return response(error.status, {{"code",error.code},{"message",error.message}});
            } catch (const std::exception&) {
                return response(500, {{"code","view_frame"},{"message","无法读取三维视口"}});
            }
        }();
        if (result.statusCode() == Status::NoContent && now < waiting.deadline) { ++it; continue; }
        if(!waiting.deliver(std::move(result))) { ++it; continue; }
        it = frameWaiters_.erase(it);
    }
}

void SimulationService::refresh(Run& run) {
    if (!run.startArguments.isEmpty()) return;
    const QFileInfo publication(run.directory+"/status.json");
    if(publication.isFile()&&(!run.pendingJob.empty()||publication.lastModified()!=run.statusModified||publication.size()!=run.statusBytes)){
        auto status=readJson(publication.filePath());
        if(status.is_object()&&status.value("generation","")==run.generation){
            run.status=std::move(status);
            run.statusModified=publication.lastModified();
            run.statusBytes=publication.size();
        }
    }
    if (!qEnvironmentVariableIsEmpty("VSGRAYSIM_WEB_EARTH_ROOT")) {
        const QFileInfo publication(run.directory+"/browser-earth.json");
        if (publication.isFile() && (publication.lastModified()!=run.browserSurfaceModified || publication.size()!=run.browserSurfaceSize)) {
            const auto current=readJson(publication.filePath());
            if (current.is_object() && current.value("generation_id",std::string{})==run.generation) {
                run.browserSurface=current;
                run.browserSurfaceModified=publication.lastModified();
                run.browserSurfaceSize=publication.size();
            }
        }
    }
    if (run.status.contains("recovery_checkpoint"))
        run.checkpoint = QString::fromStdString(run.status.at("recovery_checkpoint").get<std::string>());
    persist(run);
    const bool workerExited = !run.process.running();
    if(workerExited)run.ticket.reset();
    else if(run.ticket)run.ticket->loading=!run.status.value("initialized",false);
    const bool stopped = run.status.value("state", "") == std::string("stopped");
    if (workerExited && !stopped) {
        if (!run.status.contains("error")) run.status["error"] = "Engine process exited (code " + std::to_string(run.process.exitCode()) + ")";
        run.status.update({{"state", "fault"}, {"initialized", false}, {"running", false}});
    }
    run.history.observe(run.status);
    if (run.pendingJob.empty()) return;
    auto& job = jobs_.at(run.pendingJob);
    const bool startup = job.at("kind") == "initialize";
    const bool acknowledged = startup ? run.status.value("initialized", false) :
        run.status.value("ack", uint64_t(0)) == run.seq;
    if (acknowledged) {
        const auto error = run.status.value("persistence_error",startup ? std::string{} : run.status.value("command_error", std::string{}));
        job["state"] = error.empty() ? "succeeded" : "failed";
        if (startup) job["phase"] = "worker_ready";
        job["applied_at"] = runStatus(run).at("clock");
        if (!startup && run.status.contains("ack_stamp")) job["applied_at"].update(run.status.at("ack_stamp"));
        if (error.empty()) {
            job["result"] = startup ? Json{{"run", runStatus(run)}} : Json{{"applied_at", job.at("applied_at")}};
        } else {
            job["error"] = error;
        }
    } else if (workerExited || Clock::now() > run.deadline) {
        job["state"] = "failed";
        if (startup) job["phase"] = "worker_failed";
        job["error"] = run.status.value("error", std::string("Worker acknowledgement timed out"));
        if (!workerExited) run.process.kill();
    } else {
        return;
    }
    // Publish the acknowledgement with the corresponding authoritative
    // clock. Multiple commands in one pump coalesce, jobs remain queryable.
    if(job.at("state")=="succeeded"){
        const auto& kind=job.at("kind");
        run.checkpointDirty=kind!="initialize" && kind!="step" && kind!="pause" && kind!="stop" && kind!="checkpoint";
    }
    auto event=job.at("kind").get<std::string>();
    if(job.contains("platform_id"))event+=" #"+job.at("platform_id").get<std::string>();
    if(job.contains("setpoint"))event+=" "+job.at("setpoint").dump();
    if(job.contains("equipment_id"))event+=" #"+job.at("equipment_id").get<std::string>()+" "+job.at("mode").get<std::string>();
    run.history.append(run.status,job.at("state")=="succeeded"?"command":"failed",event,
        job.value("operator",run.account),job.value("applied_at",Json(nullptr)));
    run.lastAck={{"job_id",run.pendingJob},{"state",job.at("state")}};
    if(job.contains("error"))run.lastAck["error"]=job.at("error");
    for(auto& [id,stream]:monitors_){
        auto client=sessions_.find(id);
        if(client!=sessions_.end()&&client->second.account==run.account)stream->urgent=true;
    }
    run.pendingJob.clear();
}

void SimulationService::publishDemand(Run& run) {
    if (!run.status.value("initialized", false)) return;
    const auto now = Clock::now();
    std::set<uint32_t> devices;
    bool world = false;
    for (const auto& [id, lease] : leases_) {
        if (lease.run != run.id || lease.generation != run.generation || lease.expiry <= now) continue;
        if (lease.kind == "world") world = true;
        if (lease.kind == "equipment_data") devices.insert(lease.target);
    }
    const Json demand = {{"generation", run.generation}, {"command", "subscriptions"}, {"world", world}, {"devices", devices}};
    if (run.demand != demand && run.send(demand)) run.demand = demand;
}

std::string SimulationService::newJob(const Run& run, const std::string& kind) {
    if (jobs_.size() >= 512) {
        const auto finished = std::find_if(jobs_.begin(), jobs_.end(), [](const auto& entry) { return entry.second.at("state") != "pending"; });
        if (finished != jobs_.end()) jobs_.erase(finished);
    }
    const auto id = uniqueId();
    jobs_.emplace(id, Json{{"account",run.account},{"job_id", id}, {"run_id", run.id}, {"generation_id", run.generation}, {"kind", kind}, {"state", "pending"}});
    if (kind == "initialize") jobs_.at(id)["phase"] = "queued";
    return id;
}

SimulationService::Json SimulationService::queue(Run& run, const std::string& operation, Json command,
                                                  const std::string& lease) {
    if (run.queued.size() >= 16) throw ApiError{429, "run_queue_full", "The run command queue is full"};
    const auto job = newJob(run, operation);
    run.queued.push_back({job, lease, std::move(command)});
    dispatchNext(run);
    return {{"job_id", job}, {"run_id", run.id}, {"generation_id", run.generation}};
}

void SimulationService::dispatchNext(Run& run) {
    while (run.pendingJob.empty() && !run.queued.empty()) {
        auto command = std::move(run.queued.front());
        run.queued.pop_front();
        const auto lease = leases_.find(command.lease);
        auto& job = jobs_.at(command.job);
        if (lease == leases_.end() || lease->second.expiry <= Clock::now() ||
            !sessions_.contains(lease->second.owner)) {
            job.update({{"state", "failed"}, {"error", "Control lease expired or was released"}});
            continue;
        }
        const auto expiration = std::chrono::duration_cast<std::chrono::milliseconds>(lease->second.expiry.time_since_epoch());
        command.message.update({{"generation", run.generation}, {"seq", run.seq + 1}, {"valid_until_ms", expiration.count()}});
        if (!run.send(command.message)) {
            job.update({{"state", "failed"}, {"error", "Engine worker unavailable"}});
            continue;
        }
        ++run.seq;
        run.pendingJob = std::move(command.job);
        auto budget = std::chrono::duration_cast<std::chrono::milliseconds>(commandTimeout);
        const auto operation = command.message.at("command").get<std::string>();
        if (operation == "pause" || operation == "step" || operation == "checkpoint" || operation == "stop") {
            const auto saveMs = std::clamp(run.status.value("checkpoint_ms",0.),0.,42000.);
            budget = std::max(budget,std::chrono::milliseconds(static_cast<int64_t>(saveMs * 2 + 5000)));
            // The initial checkpoint may be a hard link. Its latency doesn't
            // predict a full re-encode after the first motion or edit.
            if (!run.checkpoint.isEmpty() && QFileInfo(run.checkpoint).size() >= 64LL*1024*1024)
                budget = std::max(budget, std::chrono::milliseconds(75000));
        }
        run.deadline = Clock::now() + budget;
    }
}

SimulationService::Json SimulationService::createLease(Run& run, const std::string& owner, const Json& data) {
    const auto kind = data.at("kind").get<std::string>();
    const auto& user=sessions_.at(owner).account;
    if(kind=="run_control"&&user!=run.account)throw ApiError{403,"host_only","时钟只由实例所有者操控"};
    const auto now = Clock::now();
    uint32_t target = 0;
    if (kind == "equipment_data") {
        target = number<uint32_t>(data.at("equipment_id"));
        const auto equipment = run.status.value("equipment", Json::array());
        const auto* unit = findId(equipment, "id", target);
        if (!unit) throw ApiError{404, "equipment_not_found", "Equipment is outside this run"};
        if (!unit->value("preview_supported", false))
            throw ApiError{400, "preview_unavailable", "This equipment does not yet have a service preview"};
    } else if (kind == "equipment_control") {
        target=number<uint32_t>(data.at("equipment_id"));
        if(!target||!run.canOperate(user,target))throw ApiError{403,"seat_required","当前席位无权操作此装备"};
    } else if (kind == "platform_control") {
        target = number<uint32_t>(data.at("platform_id"));
        if(!target||!run.canDrive(user,target))throw ApiError{403,"seat_required","该平台未分配给当前席位"};
        if (!run.status.value("prescribed_controls", Json::object()).contains(std::to_string(target)))
            throw ApiError{404, "platform_not_controllable", "Platform has no course control"};
    } else if (kind != "run_control" && kind != "world") {
        throw ApiError{400, "unsupported_lease", "Unknown lease type"};
    }
    const auto result = [&](const std::string& id) {
        return Json{{"lease_id", id}, {"client_id", owner}, {"run_id", run.id}, {"generation_id", run.generation},
                    {"expires_in_ms", 12000}, {"kind", kind}};
    };
    for (auto& [id, existing] : leases_) {
        if (existing.run != run.id || existing.generation != run.generation || existing.kind != kind ||
            existing.target != target || existing.expiry <= now || !sessions_.contains(existing.owner)) continue;
        if (existing.owner == owner) {
            existing.expiry = now + leaseDuration;
            return result(id);
        }
        if (kind == "platform_control" || kind == "equipment_control" || kind == "run_control")
            throw ApiError{409, "already_controlled", "Another client holds control of this resource"};
    }
    const auto id = uniqueId();
    leases_.emplace(id, Lease{owner, run.id, run.generation, kind, target, now + leaseDuration});
    return result(id);
}

const SimulationService::Lease& SimulationService::requireLease(const Run& run, const std::string& owner,
    const std::string& id, const std::string& kind, uint32_t target) const {
    const auto it = leases_.find(id);
    if (it == leases_.end() || it->second.owner != owner || it->second.expiry <= Clock::now() ||
        it->second.kind != kind || it->second.target != target || it->second.run != run.id ||
        it->second.generation != run.generation)
        throw ApiError{403, "lease_required", "A valid lease for this run and resource is required"};
    return it->second;
}

SimulationService::Json SimulationService::runStatus(const Run& run, bool native) const {
    auto out = run.status;
    out["lifecycle"]=run.lifecycle();
    out["resource_summary"]=resourceSummary(run);
    run.labelWorld(out);
    out.update({{"node",qEnvironmentVariable("VSGRAYSIM_NODE_ID","local").toStdString()},{"account",run.account},{"run_id", run.id}, {"generation_id", run.generation}, {"project_id", run.project},
        {"published_revision_id", run.publishedRevision}, {"recovered", run.recovered},
        {"play_requested", out.value("run_requested", false)},
        {"clock", {{"run_id", run.id}, {"generation_id", run.generation},
                   {"tick", std::to_string(out.value("tick", uint64_t(0)))},
                   {"state_revision", std::to_string(out.value("state_revision", uint64_t(0)))},
                   {"content_revision", std::to_string(out.value("content_revision", uint64_t(0)))},
                   {"sim_time_ns", std::to_string(std::llround(out.value("sim_time", 0.) * 1e9))},
                   {"sim_time_s", out.value("sim_time", 0.)}}},
        {"fixed_step_s", out.value("fixed_step_seconds", 0.)}});
    const bool waiting = !run.startArguments.isEmpty();
    out["worker_admission"] = {{"state", waiting ? "queued" : "admitted"},
        {"queue_ms", waiting ? std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-run.enqueued).count() : run.queueMs}};
    if (!run.layoutSnapshotId.empty()) out["layout_snapshot_id"] = run.layoutSnapshotId;
    if (native) {
        out["project"] = run.topic.toStdString();
        out["ipc_directory"] = (run.directory + "/ipc").toStdString();
        return out;
    }
    if (out.contains("earth") && out.at("earth").is_object() && out.at("earth").contains("geo_anchor"))
        out["geo_anchor"]=out.at("earth").at("geo_anchor");
    out.erase("earth");
    out["durable"]=run.durable();
    out.erase("recovery_checkpoint");
    out.erase("source");
    out.erase("subscription_leases");
    return out;
}
}
