#include <vsgraysim/radio/Products.h>
#include <vsgraysim/radio/Propagation.h>

#include <nlohmann/json.hpp>

#include <cmath>
#include <stdexcept>

namespace vsgraysim::radio {
namespace {

using json=nlohmann::json;

json encodeResult(const std::string& id,const Values& inputs,const Evaluation& result)
{
    const auto* model=findModel(id);
    json row={{"model_id",id},{"status",result.status},{"inputs",inputs}};
    if (!model) return row;
    row["recommendation"]=model->recommendation;
    row["section"]=model->section;
    row["primary"]={{"key",model->primary.key},{"unit",model->primary.unit},
        {"value",result.value?json(*result.value):json(nullptr)}};
    auto& diagnostics=row["diagnostics"]=json::object();
    for (const auto term:model->diagnostics) {
        const auto found=result.diagnostics.find(term.key);
        if (found!=result.diagnostics.end()) diagnostics[term.key]={{"value",found->second},{"unit",term.unit}};
    }
    return row;
}

struct Sweep {
    std::string_view id, key;
    double start,end;
    bool logarithmic=false;
};

constexpr Sweep sweeps[]={
    {"p525_free","distance_m",100.,10000.,true},
    {"p526_edge","height_m",-5.,12.},
    {"p840_liquid","frequency_ghz",1.,200.},
    {"p840_column","elevation_deg",5.,90.},
    {"p838_rain","frequency_ghz",1.,100.},
    {"p676_gas","frequency_ghz",1.,121.},
    {"p453_refractivity","temperature_k",245.,315.},
    {"p834_effective_radius","gradient_n_km",-120.,30.},
    {"p835_reference_air","geopotential_height_km",0.,84.852},
    {"p528_air_ground","distance_km",.1,1000.,true},
    {"p1812_terrestrial","frequency_hz",30e6,6e9,true}
};

} // namespace

json modelCatalog()
{
    auto catalog=json::array();
    for (const auto& model:models()) {
        auto inputs=json::array(),diagnostics=json::array();
        for (const auto input:model.inputs)
            inputs.push_back({{"key",input.key},{"unit",input.unit},{"min",input.minimum},{"max",input.maximum},{"example",input.example}});
        for (const auto term:model.diagnostics) diagnostics.push_back({{"key",term.key},{"unit",term.unit}});
        catalog.push_back({{"model_id",model.id},{"recommendation",model.recommendation},{"section",model.section},
            {"title",model.title},{"source",model.source},{"scope",model.scope},{"inputs",std::move(inputs)},
            {"primary",{{"key",model.primary.key},{"unit",model.primary.unit}}},{"diagnostics",std::move(diagnostics)}});
        if (model.terrainProfile) catalog.back()["profile_columns"]={"distance_km","elevation_msl_m","clutter_m","climate_zone"};
    }
    return {{"format","radio-model-catalog-v1"},{"models",std::move(catalog)}};
}

json evaluateProduct(const json& request)
{
    if (!request.is_object() || request.size()!=2 || request.at("format")!="radio-model-request-v1")
        throw std::invalid_argument("expected radio-model-request-v1");
    const auto& queries=request.at("queries");
    if (!queries.is_array() || queries.empty() || queries.size()>128)
        throw std::invalid_argument("expected 1–128 model queries");
    auto results=json::array();
    size_t totalProfileSamples=0;
    for (const auto& query:queries) {
        if (!query.is_object() || query.size()!=(query.contains("profile")?3u:2u))
            throw std::invalid_argument("expected a model_id, numeric inputs and optional terrain profile");
        const auto id=query.at("model_id").get<std::string>();
        const auto& args=query.at("inputs");
        if (id.empty() || id.size()>80 || !args.is_object() || args.size()>16)
            throw std::invalid_argument("invalid model query");
        Values inputs;
        for (const auto& entry:args.items()) {
            if (!entry.value().is_number() || entry.key().size()>80)
                throw std::invalid_argument("radio model inputs must be numeric");
            inputs.emplace(entry.key(),entry.value().get<double>());
        }
        std::vector<TerrainProfileSample> profile;
        if (const auto source=query.find("profile");source!=query.end()) {
            if (!source->is_array() || source->size()>8193 || (totalProfileSamples+=source->size())>32768)
                throw std::invalid_argument("terrain profile sample budget exceeded");
            profile.reserve(source->size());
            for (const auto& point:*source) {
                if (!point.is_array() || point.size()!=4 || !point[0].is_number() || !point[1].is_number() ||
                    !point[2].is_number() || !(point[3]==1 || point[3]==3 || point[3]==4) || !point[3].is_number_integer())
                    throw std::invalid_argument("invalid terrain profile point or radio climate zone");
                profile.push_back({point[0].get<double>(),point[1].get<double>(),point[2].get<double>(),
                    static_cast<RadioClimateZone>(point[3].get<int>())});
            }
        }
        results.push_back(encodeResult(id,inputs,evaluate(id,inputs,profile)));
    }
    return {{"format","radio-model-response-v1"},{"results",std::move(results)}};
}

json modelCurves()
{
    auto result=json::array();
    const std::vector<TerrainProfileSample> exampleProfile={{0.,50.,0.,RadioClimateZone::inland},
        {.5,74.,4.,RadioClimateZone::inland},{1.,128.,7.,RadioClimateZone::inland},
        {1.5,83.,4.,RadioClimateZone::inland},{2.,52.,0.,RadioClimateZone::inland}};
    const std::vector<TerrainProfileSample> emptyProfile;
    for (const auto& sweep:sweeps) {
        const auto& model=*findModel(sweep.id);
        const auto& profile=model.terrainProfile?exampleProfile:emptyProfile;
        Values inputs;
        std::string_view unit;
        for (const auto input:model.inputs) {
            inputs.emplace(input.key,input.example);
            if (input.key==sweep.key) unit=input.unit;
        }
        auto example=encodeResult(std::string(sweep.id),inputs,evaluate(sweep.id,inputs,profile));
        if (!profile.empty()) {
            example["profile"]=json::array();
            for (const auto& point:profile) example["profile"].push_back({point.distanceKm,point.elevationMslM,point.clutterHeightM,int(point.zone)});
        }
        auto points=json::array();
        constexpr int intervals=120;
        for (int i=0;i<=intervals;++i) {
            const auto t=double(i)/intervals;
            const auto x=sweep.logarithmic?sweep.start*std::pow(sweep.end/sweep.start,t):
                (1.-t)*sweep.start+t*sweep.end;
            inputs.at(std::string(sweep.key))=x;
            const auto sample=evaluate(sweep.id,inputs,profile);
            points.push_back({{"x",x},{"status",sample.status},{"value",sample.value?json(*sample.value):json(nullptr)}});
        }
        result.push_back({{"model_id",sweep.id},{"variable",sweep.key},{"unit",unit},
            {"axis",sweep.logarithmic?"log":"linear"},{"example",example},{"points",std::move(points)}});
    }
    return result;
}

} // namespace vsgraysim::radio
