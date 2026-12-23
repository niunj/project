#pragma once
#include "WebWorkspace.h"
#include <QDir>
#include <QRegularExpression>
#include <QSaveFile>

namespace vsgraysim::service::listing {
using Json=nlohmann::json;
using Catalog=std::map<std::string,Json>;

// A listing lives in the locked service namespace. Names are labels, never paths.
inline QString path(const QString& root,const std::string& id){
    return root+"/listings/"+QString::fromStdString(id)+".json";
}
inline std::string name(const Json& raw,const Catalog& catalog,const std::string& publisher,
                        const std::string& except={}){
    const auto value=QString::fromStdString(raw.get<std::string>()).trimmed().normalized(QString::NormalizationForm_C);
    static const QRegularExpression invalid(R"([\p{Cc}\p{Cf}<>])");
    if(value.isEmpty()||value.size()>64||value.contains(invalid))
        throw WorkspaceError{400,"invalid_listing_name","名称需为 1 至 64 个字符，不能包含控制符或尖括号"};
    for(const auto& [id,entry]:catalog)
        if(id!=except && entry.contains("publisher") && entry.at("publisher")==publisher &&
           QString::fromStdString(entry.at("name").get<std::string>()).compare(value,Qt::CaseInsensitive)==0)
            throw WorkspaceError{409,"listing_name_taken","你已上线同名场景，请更换名称"};
    return value.toStdString();
}
inline void store(const QString& root,const Json& entry){
    const auto bytes=QByteArray::fromStdString(entry.dump());
    if(bytes.size()>1024*1024)throw WorkspaceError{413,"listing_size","上线快照超过 1 MiB"};
    QSaveFile file(path(root,entry.at("scenario_id").get<std::string>()));
    if(!QDir().mkpath(root+"/listings")||!file.open(QIODevice::WriteOnly)||
       file.write(bytes)!=bytes.size()||!file.commit())
        throw WorkspaceError{503,"listing_storage","无法写入后台场景目录"};
}
inline Json summary(const Json& entry){
    Json row;
    for(auto key:{"scenario_id","name","publisher","host_node","project_id","published_revision_id",
                  "listing_revision","online_at","layout_revision"})
        row[key]=entry.at(key);
    return row;
}
}
