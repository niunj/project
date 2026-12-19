#include <vsgraysim/earth/RadioStudy.h>

#include <rocky_env/RadarDiffraction.h>
#include <vsgraysim/radio/Propagation.h>
#include <vsgraysim/radio/Products.h>
#include <vsgraysim/earth/VoxelScene.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>

namespace vsgraysim::tools {
namespace {

using json=nlohmann::json;
using rockyenv::sensor::RadarKnifeEdgeLoss;
using radio::lightSpeedMetresPerSecond;

void allowedFields(const json& value,std::initializer_list<std::string_view> fields)
{
    if (!value.is_object()) throw std::invalid_argument("expected a radio-study object");
    for (const auto& field:value.items())
        if (std::find(fields.begin(),fields.end(),field.key())==fields.end())
            throw std::invalid_argument("unknown radio-study field: "+field.key());
}

json vectorJson(const glm::dvec3& value) {return {value.x,value.y,value.z};}

glm::dvec3 point(const json& link,const char* key)
{
    const auto& values=link.at(key);
    if (!values.is_array() || values.size()!=3) throw std::invalid_argument("radio link point requires three coordinates");
    const auto p=values.get<std::array<double,3>>();
    if (!std::all_of(p.begin(),p.end(),[](double x){return std::isfinite(x)&&std::abs(x)<=100000.;}))
        throw std::invalid_argument("radio link points must be finite and within the local chart");
    return {p[0],p[1],p[2]};
}

struct Profile {
    glm::dvec3 from,to;
    double horizontal,slant,step;
    unsigned valid=0,intervals;
    bool direct=false;
    std::optional<RadarKnifeEdgeLoss> dominant;
    glm::dvec3 crest;
    double perpendicular=0.,projected=0.;
    unsigned dominantIndex=0;
    json samples=json::array();

    const char* status() const {
        if (valid!=intervals+1) return "incomplete_terrain_profile";
        if (!dominant) return "no_usable_profile_samples";
        if (!direct && dominant->fresnelParameter<=0.) return "obstruction_not_resolved_by_profile";
        return "ok";
    }
    json lineOfSight() const {
        return !direct || valid==intervals+1 ? json(direct) : json(nullptr);
    }
};

// Scope reuse to a single prepared scene snapshot. Equal ray origins and bounds
// produce equal terrain geometry even when the propagation frequency differs.
struct TerrainRayCache {
    std::map<std::array<double,4>,std::optional<glm::dvec3>> ground;
    std::map<std::array<double,6>,bool> direct;
};

Profile terrainProfile(const earth::VoxelSceneSnapshot& scene,const json& link,double wavelength,bool recordSamples,
    TerrainRayCache* cache=nullptr)
{
    const auto from=point(link,"from_m"),to=point(link,"to_m"),delta=to-from;
    const double horizontal=std::hypot(delta.x,delta.z),range=glm::length(delta);
    const double requestedStep=link.value("step_m",30.);
    if (!(requestedStep>=1. && requestedStep<=500. && horizontal>0. && horizontal/requestedStep<=4096.))
        throw std::invalid_argument("unsupported radio profile range or sampling spacing");
    const auto intervals=std::max(2u,unsigned(std::ceil(horizontal/requestedStep)));
    Profile result{from,to,horizontal,range,horizontal/intervals,0,intervals};
    const double top=std::max(from.y,to.y)+20000.;
    const double rayLength=40000.+std::abs(delta.y);
    for (unsigned i=0;i<=intervals;++i) {
        const double u=double(i)/intervals;
        const auto onLine=from+delta*u;
        const auto cast=[&]() -> std::optional<glm::dvec3> {
            const auto hit=earth::raycastVoxelScene(scene,{onLine.x,top,onLine.z},{0,-1,0},rayLength,true);
            return hit?std::optional<glm::dvec3>(hit->position):std::nullopt;
        };
        std::optional<glm::dvec3> ground;
        if (cache) {
            const auto [entry,inserted]=cache->ground.try_emplace({onLine.x,onLine.z,top,rayLength});
            if (inserted) entry->second=cast();
            ground=entry->second;
        } else ground=cast();
        if (recordSamples) result.samples.push_back({{"distance_m",horizontal*u},{"axis_y_m",onLine.y},
            {"terrain_y_m",ground?json(ground->y):json(nullptr)}});
        if (!ground) continue;
        ++result.valid;
        const double vertical=ground->y-onLine.y;
        if (i==0 || i==intervals) {
            if (vertical>=-1e-6) throw std::invalid_argument("radio profile endpoints must be above the terrain");
            continue;
        }
        const double before=glm::dot(*ground-from,delta)/range;
        if (before<=0. || before>=range) continue;
        const double perpendicular=vertical*horizontal/range;
        const auto estimate=RadarKnifeEdgeLoss::estimate(perpendicular,before,range-before,wavelength);
        if (!result.dominant || estimate.fresnelParameter>result.dominant->fresnelParameter) {
            result.dominant=estimate;
            result.crest=*ground;
            result.perpendicular=perpendicular;
            result.projected=before;
            result.dominantIndex=i;
        }
    }
    const auto direct=[&]{return !earth::raycastVoxelScene(scene,from,delta,range*(1.-1e-9),true);};
    if (cache) {
        const auto [entry,inserted]=cache->direct.try_emplace({from.x,from.y,from.z,to.x,to.y,to.z});
        if (inserted) entry->second=direct();
        result.direct=entry->second;
    } else result.direct=direct();
    return result;
}

json response(std::string_view code,std::string_view recommendation,std::string_view section,std::string_view status,
    std::optional<double> baseline={},std::optional<double> excess={})
{
    const auto total=baseline && excess ? std::optional<double>(*baseline+*excess):std::nullopt;
    return {{"model_code",code},{"recommendation",recommendation},{"section",section},{"status",status},
        {"free_space_db",baseline?json(*baseline):json(nullptr)},
        {"excess_db",excess?json(*excess):json(nullptr)},{"path_loss_db",total?json(*total):json(nullptr)},
        {"isotropic_power_ratio",total?json(std::pow(10.,-*total/10.)):json(nullptr)}};
}

json mediumResponse(const json& link,const Profile& profile,double frequencyHz,double baseline,
    const char* code,const char* layerKey)
{
    const auto& model=*radio::findModel(code);
    const auto pack=[&](const char* status,std::optional<double> excess={}) {
        return response(code,model.recommendation.data(),model.section.data(),status,baseline,excess);
    };
    if (!link.contains(layerKey)) return pack("missing_weather_inputs");
    const auto& layers=link.at(layerKey);
    if (!layers.is_array() || layers.size()>32) throw std::invalid_argument("expected up to 32 layers per medium");
    const auto source=link.at("weather_source").get<std::string>();
    if (source.empty() || source.size()>240) throw std::invalid_argument("weather_source is required for medium layers");
    const auto f=frequencyHz/1e9;
    const auto frequency=model.inputs.front();
    const bool supported=f>=frequency.minimum && f<=frequency.maximum;
    const bool gas=std::string_view(code)=="p676_gas";
    const bool rain=std::string_view(code)=="p838_rain";
    const double climb=profile.to.y-profile.from.y;
    const double elevation=std::atan2(climb,profile.horizontal)*180./3.14159265358979323846;
    auto intersections=json::array();
    double lastTop=-100001.,covered=0.,totalDb=0.;
    double dryDb=0.,wetDb=0.;
    std::string_view invalidFit;
    for (const auto& layer:layers) {
        const size_t expectedSize=model.inputs.size()+(rain?0:1);
        if (!layer.is_object() || layer.size()!=expectedSize)
            throw std::invalid_argument("invalid medium layer fields");
        const double base=layer.at("base_y_m"),top=layer.at("top_y_m");
        if (!(base>=-100000. && base>=lastTop && top>base && top<=100000.))
            throw std::invalid_argument("medium layers must be sorted, disjoint and within the study input limits");
        lastTop=top;
        radio::Values inputs{{"frequency_ghz",f}};
        for (const auto input:model.inputs) {
            if (input.key=="frequency_ghz") continue;
            const double x=input.key=="elevation_deg"?elevation:layer.at(std::string(input.key)).get<double>();
            if (!(x>=input.minimum && x<=input.maximum))
                throw std::invalid_argument("medium layer parameter out of range: "+std::string(input.key));
            inputs.emplace(input.key,x);
        }
        double start=0.,end=1.;
        if (climb==0.) {
            if (profile.from.y<base || profile.from.y>=top) end=0.;
        } else {
            const auto bounds=std::minmax({(base-profile.from.y)/climb,(top-profile.from.y)/climb});
            start=std::max(0.,bounds.first);
            end=std::min(1.,bounds.second);
        }
        if (end<=start) continue;
        const double lengthM=profile.slant*(end-start);
        covered+=end-start;
        auto hit=layer;
        hit["start_distance_m"]=profile.horizontal*start;
        hit["end_distance_m"]=profile.horizontal*end;
        hit["path_length_m"]=lengthM;
        if (supported) {
            const auto result=radio::evaluate(code,inputs);
            if (!result.value) invalidFit=result.status;
            else {
                hit["specific_loss_db_km"]=*result.value;
                const auto loss=*result.value*lengthM/1000.;
                hit["loss_db"]=loss;
                totalDb+=loss;
                if (gas) {
                    dryDb+=result.diagnostics.at("dry_db_km")*lengthM/1000.;
                    wetDb+=result.diagnostics.at("vapour_db_km")*lengthM/1000.;
                }
            }
        }
        intersections.push_back(std::move(hit));
    }
    const char* status="ok";
    if (!supported) status="outside_frequency_range";
    else if (!profile.direct) status="direct_path_blocked";
    else if (profile.valid!=profile.intervals+1) status="incomplete_terrain_profile";
    else if (gas && covered<1.-1e-8) status="incomplete_gas_profile";
    else if (!invalidFit.empty()) status=invalidFit.data();
    const bool ok=std::string_view(status)=="ok";
    auto out=pack(status,ok?std::optional<double>(totalDb):std::nullopt);
    out["weather_source"]=source;
    out["layers"]=layers;
    out["intersections"]=std::move(intersections);
    if (ok && gas) out["components_db"]={{"dry_air",dryDb},{"water_vapour",wetDb}};
    return out;
}

glm::dvec3 geographic(const earth::VoxelSceneSnapshot& scene,const glm::dvec3& point)
{
    const auto world=simcore::geo::nativegeo::localToECEF(scene.anchor,point);
    return simcore::geo::nativegeo::ecefToGeodetic(world.x,world.y,world.z);
}

double greatCircleKm(const glm::dvec3& a,const glm::dvec3& b)
{
    constexpr double radians=3.14159265358979323846/180.;
    const auto sineLatitude=std::sin(.5*radians*(a.x-b.x));
    const auto sineLongitude=std::sin(.5*radians*(a.y-b.y));
    const auto h=sineLatitude*sineLatitude+std::cos(a.x*radians)*std::cos(b.x*radians)*sineLongitude*sineLongitude;
    return 2.*6371.*std::asin(std::sqrt(std::clamp(h,0.,1.)));
}

json pathResponse(const char* id,double baseline,const radio::Evaluation& result)
{
    const auto& model=*radio::findModel(id);
    const auto free=result.diagnostics.find("free_space_db");
    if (free!=result.diagnostics.end()) baseline=free->second;
    auto row=response(id,model.recommendation,model.section,result.status,baseline,
        result.value?std::optional<double>(*result.value-baseline):std::nullopt);
    row["path_loss_db"]=result.value?json(*result.value):json(nullptr);
    row["diagnostics"]=result.diagnostics;
    return row;
}

json airGroundResponse(const earth::VoxelSceneSnapshot& scene,const json& config,const Profile& profile,double frequency,double baseline)
{
    allowedFields(config,{"geoid_separation_m","time_percent","polarization"});
    const auto geoid=config.at("geoid_separation_m").get<double>();
    if (!(std::abs(geoid)<=120.)) throw std::invalid_argument("invalid EGM2008 separation");
    const auto a=geographic(scene,profile.from),b=geographic(scene,profile.to);
    const auto loss=radio::evaluate("p528_air_ground",{{"distance_km",greatCircleKm(a,b)},
        {"lower_msl_m",std::min(a.z,b.z)-geoid},{"upper_msl_m",std::max(a.z,b.z)-geoid},
        {"frequency_hz",frequency},{"polarization",config.at("polarization")},{"time_percent",config.at("time_percent")}});
    return pathResponse("p528_air_ground",baseline,loss);
}

json terrestrialResponse(const earth::VoxelSceneSnapshot& scene,const json& config,const Profile& profile,double frequency,double baseline)
{
    allowedFields(config,{"geoid_separation_m","delta_n_per_km","sea_level_refractivity","uniform_climate_zone",
        "time_percent","location_percent","polarization","tx_coast_km","rx_coast_km","outdoor_sigma_db"});
    const auto geoid=config.at("geoid_separation_m").get<double>();
    const auto zone=config.at("uniform_climate_zone");
    if (!(std::abs(geoid)<=120.) || !zone.is_number_integer() || !(zone==1||zone==3||zone==4))
        throw std::invalid_argument("invalid geoid separation or uniform radio climate zone");
    if (profile.valid!=profile.intervals+1)
        return pathResponse("p1812_terrestrial",baseline,{"incomplete_terrain_profile",{},{}});
    const auto a=geographic(scene,profile.from),b=geographic(scene,profile.to);
    const auto center=geographic(scene,.5*(profile.from+profile.to));
    const auto range=greatCircleKm(a,b);
    const auto delta=profile.to-profile.from;
    std::vector<radio::TerrainProfileSample> samples;
    samples.reserve(profile.samples.size());
    for (const auto& row:profile.samples) {
        const double fraction=row.at("distance_m").get<double>()/profile.horizontal;
        auto ground=profile.from+delta*fraction;
        ground.y=row.at("terrain_y_m");
        samples.push_back({fraction*range,geographic(scene,ground).z-geoid,0.,
            static_cast<radio::RadioClimateZone>(zone.get<int>())});
    }
    const auto loss=radio::evaluate("p1812_terrestrial",{{"frequency_hz",frequency},{"time_percent",config.at("time_percent")},
        {"location_percent",config.at("location_percent")},{"polarization",config.at("polarization")},
        {"tx_agl_m",a.z-geoid-samples.front().elevationMslM},{"rx_agl_m",b.z-geoid-samples.back().elevationMslM},
        {"delta_n_per_km",config.at("delta_n_per_km")},{"sea_level_refractivity",config.at("sea_level_refractivity")},
        {"midpoint_lat_deg",center.x},{"tx_coast_km",config.at("tx_coast_km")},{"rx_coast_km",config.at("rx_coast_km")},
        {"outdoor_sigma_db",config.at("outdoor_sigma_db")}},samples);
    auto row=pathResponse("p1812_terrestrial",baseline,loss);
    if (loss.value) row["great_circle_km"]=range;
    return row;
}

json studyLink(const earth::VoxelSceneSnapshot& scene,const json& link,TerrainRayCache& cache)
{
    allowedFields(link,{"id","name","from_m","to_m","frequency_hz","step_m","weather_source","liquid_layers","rain_layers","gas_layers",
        "air_ground","terrestrial"});
    auto id=link.at("id").get<std::string>(),name=link.at("name").get<std::string>();
    if (id.empty() || id.size()>80 || name.empty() || name.size()>160)
        throw std::invalid_argument("invalid radio link identification");
    const double frequency=link.at("frequency_hz");
    if (!(frequency>=1e6 && frequency<=200e9)) throw std::invalid_argument("study frequency must be 1 MHz–200 GHz");
    auto profile=terrainProfile(scene,link,lightSpeedMetresPerSecond/frequency,true,&cache);
    const auto free=radio::evaluate("p525_free",{{"distance_m",profile.slant},{"frequency_hz",frequency}});
    if (!free.value) throw std::invalid_argument("link outside free-space model input limits");
    const double baseline=*free.value;
    const char* edgeStatus=profile.status();
    std::optional<double> edgeLoss;
    if (std::string_view(edgeStatus)=="ok") {
        const auto edge=radio::evaluate("p526_edge",{{"height_m",profile.perpendicular},{"before_m",profile.projected},
            {"after_m",profile.slant-profile.projected},{"frequency_hz",frequency}});
        edgeStatus=edge.status.data();
        edgeLoss=edge.value;
    }
    auto edge=response("p526_edge","ITU-R P.526-16","§4.1 (31) + P.525-5",edgeStatus,baseline,edgeLoss);
    if (profile.dominant && edgeLoss) {
        edge["dominant_sample_index"]=profile.dominantIndex;
        edge["fresnel_parameter"]=profile.dominant->fresnelParameter;
        edge["signed_perpendicular_m"]=profile.perpendicular;
    }
    auto cloud=mediumResponse(link,profile,frequency,baseline,"p840_liquid","liquid_layers");
    auto rain=mediumResponse(link,profile,frequency,baseline,"p838_rain","rain_layers");
    auto gas=mediumResponse(link,profile,frequency,baseline,"p676_gas","gas_layers");
    auto breakdown=json::object(),componentStatus=json::object();
    double weatherLoss=0.;
    bool allValid=true;
    for (const auto* component:{&cloud,&rain,&gas}) {
        const auto code=component->at("model_code").get<std::string>();
        componentStatus[code]=component->at("status");
        if (component->at("status")!="ok") allValid=false;
        else {
            breakdown[code]=component->at("excess_db");
            weatherLoss+=component->at("excess_db").get<double>();
        }
    }
    auto combined=response("direct_weather","ITU-R P.525-5 + P.676-13 + P.838-3 + P.840-9",
        "direct path component sum",allValid?"ok":"incomplete_weather_components",baseline,
        allValid?std::optional<double>(weatherLoss):std::nullopt);
    combined["component_status"]=std::move(componentStatus);
    if (allValid) combined["components_db"]=std::move(breakdown);
    auto responses=json::array({response("p525_free","ITU-R P.525-5","§2.3 (5)","reference_only",baseline,0.),
        std::move(edge),std::move(cloud),std::move(rain),std::move(gas),std::move(combined)});
    if (link.contains("air_ground")) responses.push_back(airGroundResponse(scene,link.at("air_ground"),profile,frequency,baseline));
    if (link.contains("terrestrial")) responses.push_back(terrestrialResponse(scene,link.at("terrestrial"),profile,frequency,baseline));
    return {{"id",id},{"name",name},{"from_m",vectorJson(profile.from)},{"to_m",vectorJson(profile.to)},
        {"frequency_hz",frequency},{"slant_distance_m",profile.slant},{"horizontal_distance_m",profile.horizontal},
        {"geometric_delay_ns",free.diagnostics.at("geometric_delay_ns")},
        {"terrain_line_of_sight",profile.lineOfSight()},{"profile_step_m",profile.step},
        {"valid_samples",profile.valid},{"total_samples",profile.intervals+1},{"profile",std::move(profile.samples)},
        {"responses",std::move(responses)}};
}

} // namespace

json radarProfile(const earth::VoxelSceneSnapshot& scene,const json& link)
{
    const double wavelength=link.at("lambda_m");
    if (!(wavelength>=.001 && wavelength<=10.)) throw std::invalid_argument("unsupported radar profile wavelength");
    const auto profile=terrainProfile(scene,link,wavelength,false);
    json out={{"model","dominant_terrain_sample_knife_edge_loss_only"},{"scene_tick",scene.tick},
        {"content_revision",scene.contentRevision},{"direct_terrain_line_of_sight",profile.lineOfSight()},
        {"range_m",profile.slant},{"lambda_m",wavelength},{"profile_step_m",profile.step},
        {"valid_samples",profile.valid},{"total_samples",profile.intervals+1}};
    if (std::string_view(profile.status())!="ok") out["status"]=profile.status();
    else {
        out["dominant_sample_m"]=vectorJson(profile.crest);
        out["signed_obstruction_m"]=profile.perpendicular;
        out["fresnel_parameter"]=profile.dominant->fresnelParameter;
        out["one_way_power_loss_db"]=profile.dominant->oneWayPowerDb;
        out["reciprocal_two_way_power_loss_db"]=profile.dominant->reciprocalRoundTripPowerDb();
        out["reciprocal_two_way_voltage_factor"]=profile.dominant->reciprocalRoundTripVoltage();
    }
    return out;
}

json radioStudy(const earth::VoxelSceneSnapshot& scene,const std::string& scenePath,const json& request,bool includeCurves)
{
    allowedFields(request,{"format","links"});
    const auto& links=request.at("links");
    if (request.at("format")!="radio-study-v1" || !links.is_array() || links.empty() || links.size()>8)
        throw std::invalid_argument("expected radio-study-v1 and 1–8 links");
    auto results=json::array();
    std::set<std::string> ids;
    TerrainRayCache cache;
    for (const auto& link:links) {
        auto result=studyLink(scene,link,cache);
        if (!ids.insert(result.at("id").get<std::string>()).second)
            throw std::invalid_argument("duplicate radio link id");
        results.push_back(std::move(result));
    }
    json report={{"format","radio-study-report-v1"},{"scene",scenePath},{"utc_origin",scene.utcOrigin},
        {"scene_tick",scene.tick},{"simulation_seconds",scene.timeSeconds()},{"content_revision",scene.contentRevision},
        {"height_reference","scene_local_y_m"},{"response_kind","one_way_scalar_path_loss"},
        {"links",std::move(results)}};
    if (includeCurves) {
        report["catalog"]=radio::modelCatalog();
        report["model_curves"]=radio::modelCurves();
    }
    return report;
}

} // namespace vsgraysim::tools
