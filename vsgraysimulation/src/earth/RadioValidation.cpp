#include <vsgraysim/earth/RadioValidation.h>
#include <vsgraysim/earth/RadioStudy.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/earth/VoxelScene.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace vsgraysim::earth {
namespace {
using json=nlohmann::json;
struct Mode {
    const char* id;
    const char* label;
    const char* link;
    const char* response;
};
constexpr Mode modes[]={
    {"free","晴空自由空间基准","ridge","p525_free"},
    {"ridge","山脊单刀刃近似","ridge","p526_edge"},
    {"air-ridge","空地山坡 · 单刀刃近似","air-ridge","p526_edge"},
    {"rain-blocked","同端点 · 直达天气被挡","ridge-wet","direct_weather"},
    {"weather","通视高度 · 云雨与气体","cloud","direct_weather"},
    {"air-ground","P.528-5 · 空地平滑地球","air-ground","p528_air_ground"},
    {"terrestrial","P.1812-8 · 地面剖面","terrestrial","p1812_terrestrial"},
    {"sea-reflection","空地海面 · 平面镜面几何参考","sea-reference","p525_free"}
};

bool hasLink(const json& links,std::string_view id)
{
    return std::any_of(links.begin(),links.end(),[&](const json& link){return link.at("id").get_ref<const std::string&>()==id;});
}

bool available(const json& links,const Mode& mode)
{
    return hasLink(links,mode.link);
}

const json& record(const json& rows,const char* key,const char* id)
{
    const auto found=std::find_if(rows.begin(),rows.end(),[&](const json& row){return row.at(key)==id;});
    if (found==rows.end()) throw std::invalid_argument(std::string("radio validation entry missing: ")+id);
    return *found;
}

glm::dvec3 point(const json& row)
{
    const auto a=row.get<std::array<double,3>>();
    return {a[0],a[1],a[2]};
}

json coordinates(const glm::dvec3& p) {return {p.x,p.y,p.z};}

// A flat mean-water reference for the dedicated display scenario.
// This supplies geometric guides only. The scene waves remain independent.
std::optional<glm::dvec3> seaMirrorPoint(const VoxelSceneSnapshot& state,
    const glm::dvec3& from,const glm::dvec3& to)
{
    if (!state.ocean || !state.ocean->contains(from.x,from.z) || !state.ocean->contains(to.x,to.z))
        return std::nullopt;
    const auto midpoint=(from+to)*.5;
    const double level=state.ocean->meanSurface(midpoint.x,midpoint.z).x;
    const double a=from.y-level,b=to.y-level;
    if (!(a>0.&&b>0.)) return std::nullopt;
    auto contact=from+(to-from)*(a/(a+b));
    contact.y=level;
    if (!state.ocean->contains(contact.x,contact.z)) return std::nullopt;
    // Raycast the actual scene, including any intervening dry land.
    const auto blocked=[&](const glm::dvec3& endpoint) {
        const auto direction=contact-endpoint;
        return raycastVoxelScene(state,endpoint,direction,glm::length(direction)*(1.-1e-8),true).has_value();
    };
    if (blocked(from)||blocked(to) ||
        raycastVoxelScene(state,contact+glm::dvec3(0,.5,0),{0,-1,0},.5,true))
        return std::nullopt;
    return contact;
}

json overlay(const VoxelSceneSnapshot& state,const Mode& mode,const json& link,const json& response)
{
    const auto from=point(link.at("from_m")),to=point(link.at("to_m")),direction=to-from;
    auto out=json::array();
    const auto line=[&](const char* kind,const glm::dvec3& a,const glm::dvec3& b, const json& loss=nullptr) {
        out.push_back({{"kind",kind},{"from",coordinates(a)},{"to",coordinates(b)},{"loss_db",loss}});
    };
    const std::string_view model=mode.response;
    if (std::string_view(mode.id)=="sea-reflection") {
        if (link.at("terrain_line_of_sight")!=false) line("sea_direct_reference",from,to);
        if (const auto contact=seaMirrorPoint(state,from,to)) {
            line("sea_reflection_incident",from,*contact);
            line("sea_reflection_outgoing",*contact,to);
            line("sea_reflection_point",*contact,*contact);
        }
        return out;
    }
    if (model=="p528_air_ground") {
        if (response.at("path_loss_db").is_number()) line("air_ground_reference",from,to);
        return out;
    }
    if (std::string_view(mode.id)=="free") line("reference",from,to);
    else if (link.at("terrain_line_of_sight")==false) {
        if (const auto hit=raycastVoxelScene(state,from,direction,link.at("slant_distance_m"),true)) {
            line("blocked",from,hit->position);
            line("marker",hit->position,hit->position);
        }
    } else if (link.at("terrain_line_of_sight")==true) {
        line("clear",from,to);
        if (model=="direct_weather" && response.at("status")=="ok") {
            const auto horizontal=link.at("horizontal_distance_m").get<double>();
            for (const auto id:{"p676_gas","p840_liquid","p838_rain"}) {
                const auto& component=record(link.at("responses"),"model_code",id);
                for (const auto& layer:component.at("intersections")) {
                    const auto a=from+direction*(layer.at("start_distance_m").get<double>()/horizontal);
                    const auto b=from+direction*(layer.at("end_distance_m").get<double>()/horizontal);
                    line(id,a,b,layer.at("loss_db"));
                }
            }
        }
    }
    if (model=="p1812_terrestrial" && response.at("path_loss_db").is_number()) {
        const auto& terms=response.at("diagnostics");
        const auto range=response.at("great_circle_km").get<double>();
        const auto& rows=link.at("profile");
        size_t previousIndex=rows.size();
        for (const auto fraction:{terms.at("tx_horizon_km").get<double>()/range,1.-terms.at("rx_horizon_km").get<double>()/range}) {
            const auto index=size_t(std::llround(std::clamp(fraction,0.,1.)*(rows.size()-1)));
            if (index==previousIndex) continue;
            previousIndex=index;
            const auto& row=rows.at(index);
            auto point=from+direction*(row.at("distance_m").get<double>()/link.at("horizontal_distance_m").get<double>());
            point.y=row.at("terrain_y_m");
            line("terrestrial_horizon",point,point+glm::dvec3(0,58,0));
        }
    }
    if (response.contains("dominant_sample_index")) {
        const auto& sample=link.at("profile").at(response.at("dominant_sample_index").get<size_t>());
        auto crest=from+direction*(sample.at("distance_m").get<double>()/link.at("horizontal_distance_m").get<double>());
        crest.y=sample.at("terrain_y_m");
        line("crest",crest,crest,response.at("excess_db"));
    }
    return out;
}
}

RadioValidation::RadioValidation(json request):request_(std::move(request))
{
    auto& links=request_.at("links");
    if (hasLink(links,"ridge") && hasLink(links,"cloud") && !hasLink(links,"ridge-wet")) {
        const auto& weather=record(links,"id","cloud");
        auto blocked=record(links,"id","ridge");
        blocked["id"]="ridge-wet";
        for (const auto key:{"weather_source","liquid_layers","rain_layers","gas_layers"}) blocked[key]=weather.at(key);
        links.push_back(std::move(blocked));
    }
    const auto initial=std::find_if(std::begin(modes),std::end(modes),[&](const Mode& mode){return available(links,mode);});
    if (initial==std::end(modes)) throw std::invalid_argument("传播校验需要至少一条已知链路");
    mode_=initial->id;
}

void RadioValidation::select(std::string_view mode)
{
    const auto found=std::find_if(std::begin(modes),std::end(modes),[&](const Mode& m){return mode==m.id;});
    if (found==std::end(modes)||!available(request_.at("links"),*found)) throw std::invalid_argument("未知传播校验模式");
    if (mode_==mode) return;
    mode_=mode;
    ++revision_;
}

void RadioValidation::prepare(const VoxelSceneSnapshot& state)
{
    const auto start=std::chrono::steady_clock::now();
    const auto report=tools::radioStudy(state,"",request_,false);
    auto cases=json::object(),options=json::array();
    for (const auto& mode:modes) if (available(report.at("links"),mode)) options.push_back({{"id",mode.id},{"label",mode.label}});
    for (const auto& mode:modes) {
        if (!available(report.at("links"),mode)) continue;
        const auto& link=record(report.at("links"),"id",mode.link);
        const auto& response=record(link.at("responses"),"model_code",mode.response);
        const bool seaReference=std::string_view(mode.id)=="sea-reflection";
        auto stages=overlay(state,mode,link,response);
        const auto hasStage=[&](std::string_view kind) {
            return std::any_of(stages.begin(),stages.end(),[&](const json& stage) {
                return stage.at("kind").get_ref<const std::string&>()==kind;
            });
        };
        const bool hasReflection=hasStage("sea_reflection_point");
        const char* legend="青色：12° 示意主瓣 · 灰色虚线：端点参考";
        if (hasStage("blocked")) legend=hasStage("crest")?
            "青色：入射 · 橙色：地形首交 · 浅橙色：主导衍射障碍":"青色：入射 · 橙色：地形首交";
        if (hasStage("terrestrial_horizon")) legend="橙色：地形首交 · 紫色：模型地平线";
        if (hasStage("p676_gas")) legend="淡青色：气体 · 蓝色虚线：液态云 · 紫色虚线：降雨";
        if (seaReference) legend=hasReflection?"青色：入射 · 橙色虚线：平面镜面反射 · 灰色虚线：直达参考":
            "灰色虚线：直达参考 · 当前场景缺少有效海面反射参考";
        const auto excess=response.at("excess_db");
        auto iq=json::array();
        std::optional<double> ratio;
        if (!seaReference&&excess.is_number()) {
            ratio=std::pow(10.,-excess.get<double>()/20.);
            // Deterministic bench signal, referenced to the free-space control case.
            for (int i=0;i<24;++i) {
                const double phase=.35+6.2831853071795864769*2.*i/24.;
                iq.push_back({*ratio*std::cos(phase),*ratio*std::sin(phase)});
            }
        }
        auto status=mode.id==std::string_view("rain-blocked") &&
            link.at("terrain_line_of_sight")==false?json("direct_path_blocked"):response.at("status");
        if (seaReference) status=hasReflection?"reflection_geometry_only":"reflection_geometry_unavailable";
        cases[mode.id]={{"version",1},{"signal_kind",seaReference?"geometry_reference":"synthetic_iq_check"},{"mode",mode.id},{"label",mode.label},
            {"link_id",mode.link},{"from_m",link.at("from_m")},{"to_m",link.at("to_m")},
            {"recommendation",seaReference?json(nullptr):response.at("recommendation")},
            {"model_code",seaReference?json("flat_mean_water_reference"):response.at("model_code")},
            {"status",status},{"line_of_sight",link.at("terrain_line_of_sight")},
            {"frequency_hz",link.at("frequency_hz")},{"free_space_db",response.at("free_space_db")},
            {"loss_db",seaReference?json(nullptr):response.at("path_loss_db")},{"excess_db",seaReference?json(nullptr):excess},
            {"voltage_ratio",ratio?json(*ratio):json(nullptr)},{"iq",std::move(iq)},{"options",options},
            {"beam_kind","illustrative_cosine_power"},{"beam_hpbw_deg",12.},{"stage_legend",legend},
            {"overlay",std::move(stages)}};
        if (response.contains("diagnostics")) cases[mode.id]["diagnostics"]=response.at("diagnostics");
    }
    cases_=std::move(cases);
    content_=state.contentRevision;
    preparationMs_=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
}

json RadioValidation::sample(const VoxelSceneSnapshot& state)
{
    if (cases_.empty() || state.contentRevision!=content_) prepare(state);
    auto out=cases_.at(mode_);
    out["selection_revision"]=std::to_string(revision_);
    out["tick"]=std::to_string(state.tick);
    out["state_revision"]=std::to_string(state.revision);
    out["content_revision"]=std::to_string(state.contentRevision);
    out["sim_time_s"]=state.timeSeconds();
    out["geometry_prepare_ms"]=preparationMs_;
    return out;
}
}
