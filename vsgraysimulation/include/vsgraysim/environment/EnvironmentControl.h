#pragma once
// Frontend-neutral environment commands. No window, renderer, GPU or clock owner.
#include <vsgraysim/earth/SceneWeather.h>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>

namespace vsgraysim::environment {
using Json = nlohmann::json;

struct Snapshot {
    std::string sceneId, instanceId;
    uint64_t revision=0, tick=0;
    double fixedStepSeconds=.02;
    bool paused=true;
    // Existing vscene fields only; no second persistent environment format.
    Json utcOrigin={{"year",2026},{"month",9},{"day",10},{"hours_utc",4.},{"time_scale",1.}};
    Json weather=nullptr, ocean=nullptr;
};

// Both callbacks execute on the authoritative scene owner thread. commit must
// atomically verify revision/tick/paused state and apply the whole transaction.
struct Host {
    std::function<Snapshot()> read;
    std::function<Snapshot(const Json&,uint64_t,uint64_t)> commit;
};

class Error : public std::invalid_argument {
public:
    std::string code;
    Error(std::string c,std::string message):std::invalid_argument(std::move(message)),code(std::move(c)){}
};

namespace detail {
inline void keys(const Json& j,std::initializer_list<const char*> allowed) {
    if(!j.is_object())throw Error("invalid_request","Expected an object");
    for(const auto& item:j.items()) {
        bool valid=false;for(const char* name:allowed)valid|=item.key()==name;
        if(!valid)throw Error("unsupported_field","Unsupported field: "+item.key());
    }
}
inline double number(const Json& j,double lo,double hi,const char* field) {
    if(!j.is_number())throw Error("invalid_request",std::string("Expected number: ")+field);
    const double v=j.get<double>();
    if(!std::isfinite(v)||v<lo||v>hi)throw Error("invalid_request",std::string("Out of range: ")+field);
    return v;
}
inline uint64_t revision(const Json& j) {
    // Decimal strings avoid JS's loss of integer precision above 2^53.
    if(!j.is_string())throw Error("invalid_request","expected_revision must be a decimal string");
    const auto& s=j.get_ref<const std::string&>();uint64_t value=0;
    const auto p=std::from_chars(s.data(),s.data()+s.size(),value);
    if(s.empty()||(s.size()>1&&s[0]=='0')||p.ec!=std::errc{}||p.ptr!=s.data()+s.size())
        throw Error("invalid_request","Invalid revision string");
    return value;
}
inline std::string identity(const Json& j,const char* field) {
    if(!j.is_string())throw Error("invalid_request",std::string("Expected string: ")+field);
    auto s=j.get<std::string>();
    if(s.empty()||s.size()>128||s.find_first_of("\r\n\t")!=s.npos)
        throw Error("invalid_request",std::string("Invalid identity: ")+field);
    return s;
}
inline Json utc(Json value) {
    keys(value,{"year","month","day","hours_utc","time_scale"});
    for(const char* f:{"year","month","day"})
        if(!value.at(f).is_number_integer())throw Error("invalid_request","UTC calendar values must be integers");
    const int y=int(number(value.at("year"),1900,2200,"year"));
    const int m=int(number(value.at("month"),1,12,"month"));
    const int lengths[]={31,(y%4==0&&(y%100!=0||y%400==0))?29:28,31,30,31,30,31,31,30,31,30,31};
    number(value.at("day"),1,lengths[m-1],"day");
    number(value.at("hours_utc"),0,std::nextafter(24.,0.),"hours_utc");
    value["time_scale"]=number(value.value("time_scale",Json(1.)),0,3600,"time_scale");
    return value;
}
inline Json normalizedWeather(const Json& value) {
    return earth::SceneWeather::load(value).encode();
}
inline double seconds(const Snapshot& s) {
    if(!std::isfinite(s.fixedStepSeconds)||s.fixedStepSeconds<=0.)throw Error("invalid_host_state","Invalid fixed step");
    const double t=double(s.tick)*s.fixedStepSeconds;
    if(!std::isfinite(t)||t>1e12)throw Error("invalid_host_state","Scene time exceeds supported sampling range");
    return t;
}
}

inline Json capabilities() {
    return {{"schema","vsgraysim.environment.capabilities"},{"version",1},
        {"commands",{"read","apply"}},{"apply_boundary","paused_current_tick"},
        {"utc_mode","existing_ephemeris"},{"manual_celestial_direction",false},
        {"weather_timeline",true},{"cloud_controls","weather.initial and weather.transitions"},
        {"sea_wind_force_range",{0,8}},{"physics_time_scale_control",false},
        {"revision_encoding","uint64_decimal_string"},{"replay_cache_entries",64},
        {"replay_cache_durable",false},{"request_size_limit_bytes",65536}};
}

inline Json describe(const Snapshot& s) {
    const double t=detail::seconds(s);const auto origin=detail::utc(s.utcOrigin);
    const auto utc=earth::sceneUtc(origin,t);
    const auto weather=earth::SceneWeather::load(s.weather);
    const auto sampled=weather.sample(t);const auto surface=weather.surface(t);
    return {{"schema","vsgraysim.environment.state"},{"version",1},
        {"scene_id",s.sceneId},{"instance_id",s.instanceId},{"revision",std::to_string(s.revision)},
        {"tick",std::to_string(s.tick)},{"fixed_step_seconds",s.fixedStepSeconds},{"scene_seconds",t},{"paused",s.paused},
        {"utc",{{"year",utc.year},{"month",utc.month},{"day",utc.day},{"hours_utc",utc.hours}}},
        {"authored",{{"utc_origin",origin},{"weather",weather.encode()},{"ocean",s.ocean}}},
        {"sampled_weather",{{"enabled",weather.enabled},{"state",earth::SceneWeather::encodeState(sampled)},
            {"surface",{{"wetness",surface.wetness},{"snow_cover",surface.snowCover}}}}}};
}

// Produces the exact command format already accepted by VoxelScene::edit.
// Geometry, texture, density-grid and collision-resolution fields are not editable here.
inline Json prepare(const Snapshot& current,const Json& patch) {
    detail::keys(patch,{"utc_origin","weather","ocean","sea_state"});
    if(patch.empty())throw Error("invalid_request","Empty environment edit");
    Json command={{"kind","environment"}},commands=Json::array();
    auto weather=earth::SceneWeather::load(patch.contains("weather")?patch.at("weather"):current.weather);
    if(patch.contains("utc_origin")) {
        auto origin=current.utcOrigin;
        detail::keys(patch.at("utc_origin"),{"year","month","day","hours_utc","time_scale"});
        origin.update(patch.at("utc_origin"));command["utc_origin"]=detail::utc(origin);
    }
    bool weatherChanged=patch.contains("weather");
    const bool sea=patch.contains("sea_state"),oceanEdit=patch.contains("ocean");
    if(sea&&oceanEdit)throw Error("invalid_request","Use either sea_state or ocean in one command");
    if(sea||oceanEdit) {
        if(!current.ocean.is_object()||!current.ocean.value("enabled",true))
            throw Error("ocean_unavailable","This scene has no enabled ocean");
        Json ocean=current.ocean;
        if(sea) {
            const auto& p=patch.at("sea_state");detail::keys(p,{"beaufort_force","wind_azimuth_deg"});
            if(!p.at("beaufort_force").is_number_integer())throw Error("invalid_request","beaufort_force must be an integer");
            const int force=int(detail::number(p.at("beaufort_force"),0,8,"beaufort_force"));
            const double azimuth=detail::number(p.at("wind_azimuth_deg"),0,360,"wind_azimuth_deg");
            earth::applySeaWindPreset(ocean,force,azimuth);
            weather.initial.windSpeed=earth::seaWindPreset(force).windSpeed;
            weather.initial.windAzimuth=azimuth;weatherChanged=true;
        } else {
            const auto& p=patch.at("ocean");
            detail::keys(p,{"wind_speed_mps","wind_azimuth_deg","wave_height_m","wave_length_m",
                "swell_height_m","swell_length_m","temperature_k","sea_fog"});
            if(p.empty())throw Error("invalid_request","Empty ocean edit");
            struct Range{const char* name;double lo,hi;};
            const Range ranges[]={{"wind_speed_mps",0,50},{"wind_azimuth_deg",0,360},{"wave_height_m",0,12},
                {"wave_length_m",2,1000},{"swell_height_m",0,10},{"swell_length_m",10,1500},{"temperature_k",250,330}};
            bool waves=false;
            for(const auto& range:ranges)if(p.contains(range.name)) {
                ocean[range.name]=detail::number(p.at(range.name),range.lo,range.hi,range.name);
                waves|=std::string(range.name)!="temperature_k";
            }
            if(p.contains("sea_fog")) {
                const auto& f=p.at("sea_fog");detail::keys(f,{"visibility_m","height_m"});
                auto fog=ocean.value("sea_fog",Json{{"visibility_m",0.},{"height_m",45.}});fog.update(f);
                const auto v=detail::number(fog.at("visibility_m"),0,200000,"visibility_m");
                if(v>0&&v<50)throw Error("invalid_request","Marine visibility must be zero or >=50m");
                detail::number(fog.at("height_m"),1,1000,"height_m");ocean["sea_fog"]=std::move(fog);
            }
            if(waves)ocean.erase("harmonics");
        }
        commands.push_back({{"kind","ocean"},{"ocean",std::move(ocean)}});
    }
    if(weatherChanged)command["weather"]=weather.encode();
    if(command.size()>1)commands.push_back(std::move(command));
    if(commands.empty())throw Error("invalid_request","No editable parameters supplied");
    return commands;
}

class Controller {
public:
    explicit Controller(Host host):host_(std::move(host)),owner_(std::this_thread::get_id()) {
        if(!host_.read||!host_.commit)throw std::invalid_argument("Environment host callbacks are required");
    }
    Controller(const Controller&)=delete;
    Controller& operator=(const Controller&)=delete;

    // Browser/IPC JSON and local Qt calls use the same implementation. The
    // authenticated transport/owner queue stays outside this module.
    Json handle(const Json& request) {
        if(std::this_thread::get_id()!=owner_)throw std::logic_error("Dispatch environment requests on the scene owner thread");
        std::string requestId;
        try {
            if(request.dump().size()>65536)throw Error("invalid_request","Environment request exceeds 64 KiB");
            detail::keys(request,{"schema","version","operation","scene_id","instance_id","request_id","expected_revision","patch"});
            if(request.at("schema")!="vsgraysim.environment.command"||!request.at("version").is_number_integer()||request.at("version")!=1)
                throw Error("unsupported_version","Unsupported environment protocol");
            requestId=detail::identity(request.at("request_id"),"request_id");
            auto current=host_.read();
            if(detail::identity(request.at("scene_id"),"scene_id")!=current.sceneId)throw Error("wrong_scene","Scene identity changed");
            if(detail::identity(request.at("instance_id"),"instance_id")!=current.instanceId)throw Error("wrong_instance","Scene instance changed; refresh state");
            if(request.at("operation")=="read") {
                if(request.contains("patch")||request.contains("expected_revision"))throw Error("invalid_request","Read does not accept editing fields");
                return reply(requestId,"ok",describe(current));
            }
            if(request.at("operation")!="apply")throw Error("unsupported_operation","Unsupported environment operation");
            for(const auto& item:replies_)if(item.request.at("request_id")==requestId&&
                    item.request.at("scene_id")==current.sceneId&&item.request.at("instance_id")==current.instanceId) {
                if(item.request!=request)throw Error("request_id_conflict","Request ID was reused with different content");
                auto response=item.response;response["replayed"]=true;return response;
            }
            const auto expected=detail::revision(request.at("expected_revision"));
            if(expected!=current.revision)throw Error("revision_conflict","Scene changed; refresh before editing");
            if(current.revision==std::numeric_limits<uint64_t>::max())throw Error("revision_exhausted","Scene revision cannot advance");
            if(!current.paused)throw Error("pause_required","Pause the scene before editing its environment");
            const auto commands=prepare(current,request.at("patch"));
            Snapshot committed;
            try {committed=host_.commit(commands,expected,current.tick);}
            catch(const std::exception& e) {
                // A host may fail after committing. Do not falsely claim rollback.
                Snapshot actual;
                try {actual=host_.read();}catch(...){return failure(requestId,"commit_outcome_unknown","Cannot confirm publication; refresh authoritative state");}
                if(actual.revision!=current.revision||actual.instanceId!=current.instanceId)
                    return failure(requestId,"commit_outcome_unknown","Refresh authoritative state before retrying");
                return failure(requestId,"backend_rejected",e.what());
            }
            if(committed.sceneId!=current.sceneId||committed.instanceId!=current.instanceId||
               committed.tick!=current.tick||committed.revision<=current.revision||!committed.paused||
               committed.fixedStepSeconds!=current.fixedStepSeconds)
                return failure(requestId,"commit_outcome_unknown","Host returned an unexpected publication boundary");
            Json response;
            try {response=reply(requestId,"applied",describe(committed));}
            catch(...){return failure(requestId,"commit_outcome_unknown","Published state could not be encoded; refresh before retrying");}
            replies_.push_back({request,response});if(replies_.size()>64)replies_.pop_front();return response;
        } catch(const Error& e) {return failure(requestId,e.code,e.what());}
          catch(const std::exception& e) {return failure(requestId,"invalid_request",e.what());}
    }
private:
    struct Saved {Json request,response;};
    Host host_;std::thread::id owner_;std::deque<Saved> replies_;
    static Json reply(const std::string& id,const char* status,Json state) {
        return {{"schema","vsgraysim.environment.reply"},{"version",1},{"request_id",id},
                {"status",status},{"replayed",false},{"state",std::move(state)}};
    }
    static Json failure(const std::string& id,const std::string& code,const std::string& message) {
        return {{"schema","vsgraysim.environment.reply"},{"version",1},{"request_id",id},
                {"status",code=="commit_outcome_unknown"?"indeterminate":"rejected"},
                {"error",{{"code",code},{"message",message}}}};
    }
};
}
