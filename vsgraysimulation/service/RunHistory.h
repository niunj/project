#pragma once
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <nlohmann/json.hpp>
#include <deque>
#include <map>
#include <vector>
#include <algorithm>
#include <filesystem>

namespace vsgraysim::service {
// Account-local operator history. These samples do not replace solver checkpoints.
struct RunHistory {
    using Json=nlohmann::json;
    std::deque<Json> events,frames;
    uint64_t sequence=0;
    std::string lastState;
    std::map<std::string,std::string> faults;
    double lastTime=-1;
    void append(const Json& status,const std::string& kind,const std::string& note={},
                const std::string& actor={},const Json& stamp=nullptr){
        const auto tick=std::to_string(status.value("tick",uint64_t{}));
        events.push_back({{"seq",++sequence},{"kind",kind},{"text",note},{"actor",actor},
            {"tick",stamp.is_object()?stamp.value("tick",tick):tick},
            {"seconds",stamp.is_object()?stamp.value("sim_time_s",0.):status.value("sim_time",0.)},{"utc_ms",QDateTime::currentMSecsSinceEpoch()}});
        if(events.size()>256)events.pop_front();
    }
    void observe(const Json& status){
        auto state=status.value("state",std::string{});
        const bool changed=state!=lastState;
        if(changed){
            append(status,"state",state);
            lastState=state;
        }
        if(status.contains("tasks"))for(const auto& task:status.at("tasks")){
            auto id=task.value("id",std::string{});
            auto error=task.value("last_error",std::string{});
            if(!error.empty() && faults[id]!=error)append(status,"fault",id+" · "+QString::fromStdString(error).left(160).toStdString());
            faults[id]=error;
        }
        if(!status.contains("platforms"))return;
        const auto seconds=status.value("sim_time",0.);
        if(!changed && seconds<lastTime+.5 && (state!="paused" || seconds==lastTime))return;
        lastTime=seconds;
        auto positions=Json::array();
        for(const auto& p:status.at("platforms")){
            Json reduced=Json::object();
            for(auto field:{"platform_id","name","model_id","scene_object","position","latitude","longitude","altitude_m","heading_deg","speed","route_state"})
                if(p.contains(field))reduced[field]=p.at(field);
            positions.push_back(std::move(reduced));
        }
        frames.push_back({{"tick",std::to_string(status.value("tick",uint64_t{}))},{"seconds",seconds},
            {"state",state},{"platforms",std::move(positions)}});
        if(frames.size()>600)frames.pop_front();
    }
    Json tail(size_t n)const{
        return std::vector<Json>(events.end()-std::min(n,events.size()),events.end());
    }
};

// The worker commits each checkpoint by atomic rename. Pin the immutable inode
// before publishing the directory so the next step cannot change a saved branch.
struct RunArchives {
    using Json=nlohmann::json;
    static QString folder(const std::string& account){
        return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/experiments/"+
            (account.empty()?QStringLiteral("_local"):QString::fromStdString(account));
    }
    static QString path(const std::string& account,const std::string& id){
        const auto uuid=QUuid::fromString(QString::fromStdString(id));
        if(uuid.isNull()||uuid.toString(QUuid::WithoutBraces).toStdString()!=id)return {};
        return folder(account)+"/"+QString::fromStdString(id);
    }
    static Json read(const QString& dir,const QString& name="manifest"){
        if(dir.isEmpty())return nullptr;
        QFile file(dir+"/"+name+".json");
        if(!file.open(QIODevice::ReadOnly)||file.size()>32*1024*1024)return nullptr;
        return Json::parse(file.readAll().toStdString(),nullptr,false);
    }
    static Json list(const std::string& account){
        const QDir root(folder(account));
        Json list=Json::array();
        for(const auto& id:root.entryList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Time)){
            auto metadata=read(path(account,id.toStdString()));
            if(metadata.is_object())list.push_back(std::move(metadata));
        }
        return list;
    }
    static bool save(const std::string& account,const QString& source,const Json& meta,const RunHistory& history){
        const auto destination=path(account,meta.at("id").get<std::string>());
        const QString tmp=destination+".staging";
        if(destination.isEmpty()||!QDir().mkpath(tmp))return false;
        auto write=[&](const QString& key,const Json& json){
            const auto data=QByteArray::fromStdString(json.dump());
            QSaveFile file(tmp+"/"+key+".json");
            return data.size()<=32*1024*1024 && file.open(QIODevice::WriteOnly) &&
                file.write(data)==data.size() && file.commit();
        };
        bool ok=true;
        for(const QString name:{"recovery.json","measurement-policy.json","deployment-equipment.json","cloud-state.bin"}){
            const QString src=source+"/"+name;
            if((name=="deployment-equipment.json"||name=="cloud-state.bin")&&!QFileInfo::exists(src))continue;
            std::error_code ec;
            std::filesystem::create_hard_link(src.toStdString(),(tmp+"/"+name).toStdString(),ec);
            if(ec){ok=false;break;}
        }
        if(ok && write("timeline",{{"events",history.events},{"frames",history.frames}}) &&
            write("manifest",meta) && QDir().rename(tmp,destination))return true;
        QDir(tmp).removeRecursively();
        return false;
    }
};
}
