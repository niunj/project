#include "EarthSourcePaths.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <cstdlib>
#include <mutex>
#include <stdexcept>

namespace vsgraysim::earth::tiles {
namespace fs = std::filesystem;
void configureLocalSources(const nlohmann::json& options) {
    static std::mutex setup;
    const std::lock_guard lock(setup);
    const auto setDirectory=[](const char* name,const std::string& path) {
        std::error_code error;
        if(!path.empty()&&fs::is_directory(path,error))::setenv(name,path.c_str(),0);
    };
    setDirectory("VSGRAYSIM_EARTH_DATA_ROOT",
        options.value("earth_data_root",std::string("/home/mte/EarthData/World.earth.tms_repo")));
    setDirectory("VSGRAYSIM_TAIPEI_DATA_ROOT",
        options.value("taipei_data_root",std::string("/home/mte/EarthData/Taipei80km")));
#ifdef VSGRAYSIM_PROJ_DATA_PATH
    const auto proj=options.value("proj_data",std::string(VSGRAYSIM_PROJ_DATA_PATH));
#else
    const auto proj=options.value("proj_data",std::string{});
#endif
#ifdef VSGRAYSIM_GDAL_DATA_PATH
    const auto gdal=options.value("gdal_data",std::string(VSGRAYSIM_GDAL_DATA_PATH));
#else
    const auto gdal=options.value("gdal_data",std::string{});
#endif
    setDirectory("PROJ_DATA",proj);
    setDirectory("PROJ_LIB",proj);
    setDirectory("GDAL_DATA",gdal);
}

std::string resolveUri(const std::string& ref,const std::string& document) {
    if(ref.empty())return {};
    if(ref.find("://")!=std::string::npos)throw std::invalid_argument("Earth P1 preload requires local data: "+ref);
    std::string resolved=ref;
    if(resolved.rfind("${",0)==0) {
        const auto end=resolved.find('}');const auto name=end==std::string::npos?std::string():resolved.substr(2,end-2);
        if(name!="VSGRAYSIM_EARTH_DATA_ROOT"&&name!="VSGRAYSIM_TAIPEI_DATA_ROOT")throw std::invalid_argument("unsupported Earth data environment reference");
        const auto* value=std::getenv(name.c_str());if(!value||!*value||!fs::path(value).is_absolute())throw std::runtime_error(name+" must name an existing absolute data directory");
        resolved=std::string(value)+resolved.substr(end+1);
    }
    fs::path path(resolved);if(path.is_relative())path=fs::absolute(fs::path(document)).parent_path()/path;
    return path.lexically_normal().string();
}
}
