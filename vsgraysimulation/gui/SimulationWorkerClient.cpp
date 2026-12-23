#include "ServiceSession.h"
#include "SimulationWorkerClient.h"
#include <vsgraysim/process/Process.h>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QDir>
#include <QTimer>
#include <QUuid>
#include <fstream>

namespace vsgraysim::gui {
struct SimulationWorkerClient::Local {
    process::Child worker;
    process::RestartPolicy recovery;
    process::Monitor monitor;
    bool launched=false;
};
SimulationWorkerClient::SimulationWorkerClient(QObject* parent):QObject(parent),local_(std::make_unique<Local>()) {}
SimulationWorkerClient::~SimulationWorkerClient(){changed={};shutdown();}
void SimulationWorkerClient::restart(){if(!serviceRun_.isEmpty()){command("recover");return;}local_->recovery.reset();
    closing_=false;
    local_->worker.stop(0);
    launch(!recovery_.isEmpty()&&QFileInfo::exists(recovery_));
}
void SimulationWorkerClient::shutdown(){
    if(closing_)return;
    closing_=true;
    if(!serviceClient_.isEmpty()) {
        request("DELETE", "/sessions/" + serviceClient_, nullptr, [](auto, bool){});
        return;
    }
    local_->recovery.cancel();
    if(local_->worker.running())command("shutdown");
    local_->worker.stop(1500);
    local_->launched=false;
}
void SimulationWorkerClient::start(const QString& project,bool recover){
    if(local_->worker.running())throw std::runtime_error("后台进程尚未退出，请先停止后再初始化");
    project_=QFileInfo(project).absoluteFilePath();if(!recover){recovery_.clear();local_->recovery.reset();}
    closing_=false;launch(recover);
}
void SimulationWorkerClient::launch(bool recover){
    if(!cache_.isValid())throw std::runtime_error("cannot create worker private cache");
    generation_=QUuid::createUuid().toString(QUuid::WithoutBraces);directory_=cache_.path()+"/"+generation_;QDir().mkdir(directory_);
    QStringList args{"--engine-worker",project_,directory_,generation_};if(recover&&!recovery_.isEmpty())args<<recovery_;
    seq_=0;stamp_=-1;changedAt_=std::chrono::steady_clock::now();
    status_={{"generation",generation_.toStdString()},{"project",project_.toStdString()},{"state","loading"},{"stage",recover?"checkpoint_recovery":"project"},{"initialized",false},{"running",false},{"voxel_source",true},{"restart_count",local_->recovery.attempts()},{"recovered",recover}};
    process::Launch spec;
    spec.cost={1,1536,256};
    spec.executable=QCoreApplication::applicationFilePath().toStdString();
    for(const auto& arg:args)spec.arguments.push_back(arg.toStdString());
    local_->recovery.cancel();
    try {local_->worker.start(spec);local_->launched=true;}
    catch(const std::exception& e){local_->launched=false;status_["state"]="fault";status_["error"]=e.what();}
    if(changed)changed(status_);
}
bool SimulationWorkerClient::command(const std::string& op){
    if(!serviceRun_.isEmpty()){
        if(serviceSubmitting_ || !serviceJob_.isEmpty() || serviceGeneration_.isEmpty())return false;
        Json body={{"command",op}};
        if(op=="step")body["expected_tick"]=std::to_string(status_.value("tick",uint64_t(0)));
        sendServiceCommand(runPath("/commands"), "run_control", 0, std::move(body));
        return true;
    }
    if(op!="shutdown"&&status_.contains("pending_seq"))return false;
    if(!local_->worker.running())return false;
    const auto line=nlohmann::json{{"generation",generation_.toStdString()},{"seq",++seq_},{"command",op}}.dump()+"\n";
    if(!local_->worker.send(line))return false;
    commandAt_=std::chrono::steady_clock::now();status_["pending_command"]=op;status_["pending_seq"]=seq_;if(changed)changed(status_);return true;
}
void SimulationWorkerClient::poll(){
    if(!serviceRun_.isEmpty()){pollService();return;}
    if(closing_)return;
    if(local_->recovery.due(process::Clock::now())){launch(true);return;}
    if(!local_->launched)return;
    const auto file=directory_+"/status.json";QFileInfo info(file);
    if(info.exists()&&info.size()<=1024*1024) {
        // 100 ms publications may share an mtime on coarse filesystems. Always
        // read this small descriptor; geometry remains outside the control plane.
        try {
            std::ifstream in(file.toStdString());auto next=nlohmann::json::parse(in);
            if(next.at("generation")==generation_.toStdString() && next.value("uptime_ms",-1.)!=status_.value("uptime_ms",-2.)) {
                const auto pending=status_.value("pending_seq",uint64_t(0));
                if(pending>next.value("ack",uint64_t(0))){next["pending_seq"]=pending;next["pending_command"]=status_.value("pending_command",std::string());}
                next["restart_count"]=local_->recovery.attempts();next["recovered"]=status_.value("recovered",false);next["project"]=project_.toStdString();
                status_=std::move(next);changedAt_=std::chrono::steady_clock::now();
                if(status_.contains("recovery_checkpoint"))recovery_=QString::fromStdString(status_.at("recovery_checkpoint").get<std::string>());
                if(changed)changed(status_);
            }
        } catch(const std::exception&) {/* An atomic rename race is retried at the next UI tick. */}
    }
    if(!local_->worker.running()) {
        local_->launched=false;
        const bool retry=local_->recovery.fail(process::Clock::now(),!recovery_.isEmpty()&&QFileInfo::exists(recovery_));
        status_.update({{"initialized",false},{"running",false},{"state","fault"},{"recovery_pending",retry},
                        {"error","后台仿真进程退出 (code="+std::to_string(local_->worker.exitCode())+")"}});
        if(changed)changed(status_);
        return;
    }
    const auto usage=local_->monitor.sample(local_->worker.pid());
    status_["worker_resources"]={{"pid",local_->worker.pid()},{"cpu_percent",usage.cpuPercent},{"rss_bytes",usage.rss},{"threads",usage.threads}};
    const double stale=std::chrono::duration<double>(std::chrono::steady_clock::now()-changedAt_).count();
    // Loading has its own stage and duration; a long first import is not a
    // crashed process. A running source that stops publishing is visibly stale.
    if(stale>10&&status_.value("initialized",false)&&!status_.value("unresponsive",false)){
        status_["unresponsive"]=true;status_["error"]="后台响应超时；当前画面为最后确认状态，可重启后台恢复检查点";if(changed)changed(status_);
    }
}

void SimulationWorkerClient::connectEquipmentControls(const QUrl& endpoint,const QString& run,const QString& generation,uint32_t id) {
    if(!id)return;
    equipmentStation_=id;
    connectPlatformControls(endpoint,run,generation);
}

void SimulationWorkerClient::sendStationSettings(bool equipment,uint32_t id,const nlohmann::json& args){
    const QString path=equipment?"/equipment/":"/platforms/";
    sendServiceCommand(runPath(path+QString::number(id)+"/commands"),
        equipment?"equipment_control":"platform_control",id,
        {{"command_id",equipment?"set_receiver":"set_drive"},{"arguments",args}});
}

void SimulationWorkerClient::setAcquisition(uint32_t id,const QString& mode) {
    sendServiceCommand(runPath("/equipment/"+QString::number(id)+"/commands"),"equipment_control",id,
                       {{"command_id","set_acquisition"},{"mode",mode.toStdString()}});
}

void SimulationWorkerClient::connectPlatformControls(const QUrl& endpoint, const QString& run, const QString& generation) {
    if (generation.isEmpty()) return;
    pinnedGeneration_ = generation;
    connectService(endpoint, run);
}

void SimulationWorkerClient::connectDirector(const QUrl& url,const QString& run,const QString& node) {
    director_=true;
    directorNode_=node;
    connectService(url,run);
}

void SimulationWorkerClient::setWeather(const std::string& revision,const Json& args) {
    sendServiceCommand(runPath("/commands"),"run_control",0,{{"command","set_weather"},
        {"expected_weather_revision",revision},{"arguments",args}});
}

void SimulationWorkerClient::connectService(const QUrl& endpoint, const QString& run) {
    network_.setProxy(QNetworkProxy::NoProxy);
    serviceUrl_ = endpoint;
    serviceRun_ = run;
    status_ = {{"state", "connecting"}, {"initialized", false}, {"voxel_source", true}};
    if (changed) changed(status_);
    pollService();
}

QString SimulationWorkerClient::runPath(const QString& tail) const {
    return "/runs/" + serviceRun_ + tail;
}

void SimulationWorkerClient::request(const QByteArray& method, const QString& path, Json body,
                                     Reply done, const QString& lease) {
    auto url = serviceUrl_;
    url.setPath("/api/v1" + path);
    QNetworkRequest request(url);
    ::vsgraysim::gui::authorizeServiceSession(request);
    if(path=="/sessions"&&!directorNode_.isEmpty())request.setRawHeader("X-World-Node",directorNode_.toUtf8());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(3500);
    request.setRawHeader("X-Client-Id", serviceClient_.toUtf8());
    if (!lease.isEmpty()) request.setRawHeader("X-Lease-Id", lease.toUtf8());
    if (method == "POST" || method=="PUT") {
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        request.setRawHeader("Idempotency-Key", QUuid::createUuid().toByteArray(QUuid::WithoutBraces));
    }
    auto* reply = network_.sendCustomRequest(request, method, body.is_null() ? QByteArray{} : QByteArray::fromStdString(body.dump()));
    connect(reply, &QNetworkReply::finished, this, [this, reply, done = std::move(done)] {
        auto bytes = reply->readAll();
        auto result = Json::parse(bytes.begin(), bytes.end(), nullptr, false);
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto networkError = reply->errorString();
        reply->deleteLater();
        if (closing_) return;
        if (status == 401) {
            serviceClient_.clear();
            serviceLeases_.clear();
            serviceJob_.clear();
        }
        if (status == 204) result = Json::object();
        if (!result.is_object()) result = {{"message", networkError.toStdString()}};
        done(std::move(result), status >= 200 && status < 300);
    });
}

void SimulationWorkerClient::acquire(const QString& kind, uint32_t target, std::function<void(QString)> done) {
    const auto identity = std::make_pair(kind, target);
    if (const auto it = serviceLeases_.find(identity); it != serviceLeases_.end()) {
        done(it->second);
        return;
    }
    const auto generation = serviceGeneration_;
    Json data={{"kind",kind.toStdString()},{"expected_generation_id",generation.toStdString()}};
    if(kind=="platform_control")data["platform_id"]=target;
    if(kind=="equipment_control")data["equipment_id"]=target;
    request("POST", runPath("/leases"), std::move(data), [this, generation, identity, done = std::move(done)](Json result, bool ok) {
        QString id;
        if (ok && generation == serviceGeneration_) {
            id = QString::fromStdString(result.at("lease_id").get<std::string>());
            serviceLeases_[identity] = id;
        } else if (identity.first != "world" && serviceNotice) {
            serviceNotice(QString::fromStdString(result.value("message", "租约申请失败")));
        }
        done(id);
    });
}

void SimulationWorkerClient::releaseClock() {
    if (!pinnedGeneration_.isEmpty()) {
        // A dedicated station holds its command lease only until the command completes.
        for (const auto& item : serviceLeases_)
            request("DELETE", "/leases/" + item.second, nullptr, [](Json, bool){});
        serviceLeases_.clear();
        return;
    }
    if (!director_ && status_.value("account", std::string{}).empty()) return;
    const auto it = serviceLeases_.find({"run_control", 0});
    if (it == serviceLeases_.end()) return;
    const auto lease = it->second;
    serviceLeases_.erase(it);
    request("DELETE", "/leases/" + lease, nullptr, [](Json, bool){});
}

void SimulationWorkerClient::sendServiceCommand(const QString& path, const QString& kind, uint32_t target, Json body) {
    if (serviceSubmitting_ || !serviceJob_.isEmpty() || serviceGeneration_.isEmpty()) return;
    serviceSubmitting_ = true;
    acquire(kind, target, [this, path, body = std::move(body)](QString lease) mutable {
        if (lease.isEmpty()) { serviceSubmitting_ = false; return; }
        body.update({{"control_lease_id",lease.toStdString()},{"expected_generation_id",serviceGeneration_.toStdString()}});
        request("POST", path, std::move(body), [this](Json reply, bool ok) {
            serviceSubmitting_ = false;
            if (!ok) releaseClock();
            if (ok) serviceJob_ = QString::fromStdString(reply.at("job_id").get<std::string>());
            if (serviceNotice) serviceNotice(ok ? tr("命令已提交，等待仿真确认") :
                QString::fromStdString(reply.value("message", "命令失败")));
        });
    });
}

void SimulationWorkerClient::postOperatorAction(const QString& action, Json body) {
    if(serviceGeneration_.isEmpty() || (action!="events" && action!="archives" && action!="seats"))return;
    const auto generation=serviceGeneration_;
    body["expected_generation_id"]=generation.toStdString();
    request("POST",runPath("/"+action),std::move(body),[this,generation,action](Json data,bool ok){
        if(!serviceNotice||serviceGeneration_!=generation)return;
        serviceNotice(!ok?QString::fromStdString(data.value("message","操作未完成")):
            action=="events"?tr("已添加事件备注"):action=="archives"?tr("实验已归档"):tr("协作席位已更新"));
    });
}

void SimulationWorkerClient::setCourse(uint32_t platform, double heading, double speed,std::optional<double> climb) {
    Json args={{"heading_deg",heading},{"speed_mps",speed}};
    if(climb)args["climb_mps"]=*climb;
    sendServiceCommand(runPath("/platforms/" + QString::number(platform) + "/commands"), "platform_control", platform,
        {{"command_id","set_prescribed_course"},{"arguments",std::move(args)}});
}
void SimulationWorkerClient::setRadioValidationMode(const QString& mode) {
    sendServiceCommand(runPath("/commands"),"run_control",0,{{"command","radio_validation"},{"mode",mode.toStdString()}});
}

void SimulationWorkerClient::pollService() {
    using namespace std::chrono_literals;
    const auto now = std::chrono::steady_clock::now();
    const auto interval = !pinnedGeneration_.isEmpty() && !commandPending() && !serviceGeneration_.isEmpty() ? (equipmentStation_?700ms:2000ms) : 350ms;
    if (closing_ || serviceReading_ || now - servicePolled_ < interval) return;
    servicePolled_ = now;
    if (serviceClient_.isEmpty()) {
        serviceReading_ = true;
        Json config={{"client_kind","qt"}};
        if(equipmentStation_)config["instrument"]={{"run_id",serviceRun_.toStdString()},
            {"generation_id",pinnedGeneration_.toStdString()},{"equipment_id",equipmentStation_}};
        request("POST", "/sessions", std::move(config), [this](Json reply, bool ok) {
            serviceReading_ = false;
            if (ok) serviceClient_ = QString::fromStdString(reply.at("client_id").get<std::string>());
            else if (serviceNotice) serviceNotice(QString::fromStdString(reply.value("message", "连接失败")));
        });
        return;
    }
    if (now - serviceRenewed_ > 4s) {
        serviceRenewed_ = now;
        for (const auto& [key, lease] : serviceLeases_) {
            request("POST", "/leases/" + lease + "/renew", Json::object(), [this, key, lease](Json, bool ok) {
                const auto it = serviceLeases_.find(key);
                if (!ok && it != serviceLeases_.end() && it->second == lease) serviceLeases_.erase(it);
            });
        }
    }

    serviceReading_ = true;
    request("GET", runPath(director_?"/director":pinnedGeneration_.isEmpty() ? "/native-preview" : equipmentStation_ ? "/equipment" : "/platforms"), nullptr, [this](Json reply, bool ok) {
        serviceReading_ = false;
        if (!ok) {
            status_ = {{"state","fault"},{"error",reply.value("message", "连接中断")},{"initialized",false}};
            if (changed) changed(status_);
            return;
        }
        const auto generation = QString::fromStdString(reply.at("generation_id").get<std::string>());
        if (!pinnedGeneration_.isEmpty() && pinnedGeneration_ != generation) {
            serviceGeneration_.clear();
            status_={{"state","fault"},{"error","仿真实例已更换，请重新打开平台操作台"}};
            if (changed) changed(status_);
            return;
        }
        if (generation != serviceGeneration_) {
            serviceJob_.clear();
            serviceGeneration_ = generation;
            serviceLeases_.clear();
        }
        if(reply.contains("prescribed_controls")){
            std::erase_if(serviceLeases_,[&](const auto& item){
                return item.first.first=="platform_control" &&
                    !reply.at("prescribed_controls").contains(std::to_string(item.first.second));
            });
        }
        if(director_){
            reply["tick"]=std::stoull(reply.at("clock").at("tick").get<std::string>());
            reply["running"]=reply.at("state")=="running";
        }
        status_ = std::move(reply);
        if (changed) changed(status_);
        if (!pinnedGeneration_.isEmpty() || !status_.value("initialized", false)) return;
        acquire("world", 0, [](QString){});
    });
    if (!serviceJob_.isEmpty()) {
        const auto job = serviceJob_;
        request("GET", "/jobs/" + job, nullptr, [this, job](Json reply, bool ok) {
            if (job != serviceJob_ || (ok && reply.value("state", "") == std::string("pending"))) return;
            serviceJob_.clear();
            releaseClock();
            if (serviceNotice) serviceNotice(ok && reply.value("state","") == std::string("succeeded") ? tr("仿真已确认命令") :
                QString::fromStdString(reply.value("error", reply.value("message", "命令查询失败"))));
        });
    }
}

}
