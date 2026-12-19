#include "NativeViewEnvironment.h"
#include "ViewportConfig.h"
#include <vsgraysim/adapters/NativeViewService.h>
#include <QCoreApplication>
#include <fstream>

namespace vsgraysim::viewport3d {
namespace {
std::filesystem::path resolve(const std::filesystem::path& file) {
    if(file.is_absolute()||std::filesystem::exists(file))return file;
    const std::filesystem::path exe=QCoreApplication::applicationDirPath().toStdString();
    for(const auto& root:{exe,exe.parent_path()})
        if(std::filesystem::exists(root/file))return root/file;
    return file;
}
}

void NativeViewEnvironment::apply(engine::IViewService& session,const ViewportConfig& config,bool globeOnly) {
    using Json=nlohmann::json;
    Json sky=Json::object(),clouds=Json::object(),ocean=Json::object(),local=Json::object();
    for(const auto& entry:config.entries()) {
        if(entry.id=="rocky_map")local=entry.params;
        else if(entry.id=="rocky_sky")sky=entry.params;
        else if(entry.id=="rocky_cloud"||entry.id=="rocky_ocean") {
            auto& out=entry.id=="rocky_cloud"?clouds:ocean;
            out=entry.params;
            out["enabled"]=entry.enabled&&entry.params.value("enabled",true);
        }
    }
    if(globeOnly&&local.contains("orbital_clouds"))clouds=local.at("orbital_clouds");
    const auto requested=local.value("map_json",std::string{});
    if(!catalog_||requested!=requested_) {
        auto catalog=resolve("config/earth/global-voxel.map.json");
        if(!requested.empty()) {
            const auto path=resolve(requested);
            std::error_code ec;
            if(std::filesystem::file_size(path,ec)<=32*1024*1024&&!ec) {
                std::ifstream stream(path);
                const auto map=Json::parse(stream,nullptr,false);
                const auto format=map.is_object()?map.value("format",std::string{}):std::string{};
                if(format=="voxel-geodetic-v1"||format=="voxel-geodetic-volume-v1")catalog=path;
            }
        }
        requested_=requested;
        catalog_=std::move(catalog);
    }
    session.configure(*catalog_,sky,clouds,ocean);
    local_=std::move(local);
}
}
