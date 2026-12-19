#include <vsgraysim/radio/Propagation.h>

#include "SpectralLines.h"
#include "PathModels.h"
#include <rocky_env/RadarDiffraction.h>
#include <rocky_env/RadioPropagation.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace vsgraysim::radio {
namespace {

constexpr double degrees=3.14159265358979323846/180.;
constexpr Input airTemperature{"temperature_k","K",180.,330.,288.15};
constexpr Input dryPressure{"dry_pressure_hpa","hPa",0.,1100.,1003.28};
constexpr Input vapourPressure{"vapour_pressure_hpa","hPa",0.,100.,9.97};
constexpr Input waterTemperature{"temperature_k","K",233.,330.,273.75};
constexpr Input frequency(std::string_view unit,double min,double max,double example)
{
    return {unit=="Hz"?"frequency_hz":"frequency_ghz",unit,min,max,example};
}

Evaluation value(double primary,Values diagnostics={})
{
    return {"ok",primary,std::move(diagnostics)};
}

using Evaluator=Evaluation (*)(const Values&);
struct Entry { Model model; Evaluator evaluate; };

Evaluation freeSpace(const Values& args)
{
    const auto distance=args.at("distance_m");
    const auto loss=rockyenv::radio::freeSpaceLossDb(distance,args.at("frequency_hz"));
    return value(loss,{{"isotropic_power_ratio",std::pow(10.,-loss/10.)},
        {"geometric_delay_ns",1e9*distance/lightSpeedMetresPerSecond}});
}

Evaluation knifeEdge(const Values& args)
{
    const auto height=args.at("height_m"),before=args.at("before_m"),after=args.at("after_m");
    const auto estimate=rockyenv::sensor::RadarKnifeEdgeLoss::estimate(height,before,after,
        lightSpeedMetresPerSecond/args.at("frequency_hz"));
    const auto angle=std::atan2(height,before)+std::atan2(height,after);
    if (estimate.oneWayPowerDb>0. && std::abs(angle)>=.2)
        return {"outside_knife_edge_geometry",{},{}};
    return value(estimate.oneWayPowerDb,{{"fresnel_parameter",estimate.fresnelParameter},
        {"diffraction_angle_rad",angle}});
}

Evaluation cloud(const Values& args)
{
    const auto coefficient=rockyenv::radio::cloudLiquidCoefficient(args.at("frequency_ghz"),args.at("temperature_k"));
    return value(coefficient*args.at("liquid_water_g_m3"),{{"liquid_coefficient",coefficient}});
}

Evaluation cloudColumn(const Values& args)
{
    const auto f=args.at("frequency_ghz");
    const auto x=f+23.9589,y=f-219.2096;
    const auto adjustment=.1522*std::exp(-x*x/3299.1)+11.51*std::exp(-y*y/2759500.)-10.4912;
    const auto coefficient=rockyenv::radio::cloudLiquidCoefficient(f,273.75)*adjustment;
    const auto zenith=coefficient*args.at("liquid_column_kg_m2");
    return value(zenith/std::sin(args.at("elevation_deg")*degrees),
        {{"column_coefficient",coefficient},{"zenith_loss_db",zenith}});
}

// Annex tables 1–4 of P.838-3.
struct Gaussian { double a,b,c; };
constexpr Gaussian rainKH[]={{-5.33980,-.10008,1.13098},{-.35351,1.26970,.45400},
    {-.23789,.86036,.15354},{-.94158,.64552,.16817}};
constexpr Gaussian rainKV[]={{-3.80595,.56934,.81061},{-3.44965,-.22911,.51059},
    {-.39902,.73042,.11899},{.50167,1.07319,.27195}};
constexpr Gaussian rainAH[]={{-.14318,1.82442,-.55187},{.29591,.77564,.19822},
    {.32177,.63773,.13164},{-5.37610,-.96230,1.47828},{16.1721,-3.29980,3.43990}};
constexpr Gaussian rainAV[]={{-.07771,2.33840,-.76284},{.56727,.95545,.54039},
    {-.20238,1.14520,.26809},{-48.2991,.791669,.116226},{48.5833,.791459,.116479}};

template<size_t N>
double rainFit(const Gaussian (&terms)[N],double x,double gradient,double intercept)
{
    double total=gradient*x+intercept;
    for (const auto term:terms) {
        const auto z=(x-term.b)/term.c;
        total+=term.a*std::exp(-z*z);
    }
    return total;
}

Evaluation rain(const Values& args)
{
    const auto x=std::log10(args.at("frequency_ghz"));
    const auto h=std::pow(10.,rainFit(rainKH,x,-.18961,.71147));
    const auto v=std::pow(10.,rainFit(rainKV,x,-.16398,.63297));
    const auto ah=rainFit(rainAH,x,.67849,-1.95537);
    const auto av=rainFit(rainAV,x,-.053739,.83433);
    const auto elevation=std::cos(args.at("elevation_deg")*degrees);
    const auto factor=elevation*elevation*std::cos(2.*args.at("tilt_deg")*degrees);
    const auto k=.5*(h+v+(h-v)*factor);
    const auto alpha=.5*(h*ah+v*av+(h*ah-v*av)*factor)/k;
    return value(k*std::pow(args.at("rain_rate_mm_h"),alpha),{{"k",k},{"alpha",alpha}});
}

double lineShape(double f,double centre,double width,double interference)
{
    const auto lower=centre-f,upper=centre+f;
    const auto wing=[&](double offset) {
        return (width-interference*offset)/(offset*offset+width*width);
    };
    return f/centre*(wing(lower)+wing(upper));
}

Evaluation gas(const Values& args)
{
    const auto f=args.at("frequency_ghz"),p=args.at("dry_pressure_hpa"),e=args.at("vapour_pressure_hpa");
    const auto theta=300./args.at("temperature_k");
    const auto theta08=std::pow(theta,.8);
    double dry=0.,wet=0.;
    for (const auto line:detail::oxygenLines) {
        const auto strength=line.strength*1e-7*p*theta*theta*theta*std::exp(line.decay*(1.-theta));
        const auto width=line.width*1e-4*(p*std::pow(theta,.8-line.broadening)+1.1*e*theta);
        const auto interference=(line.mixing+line.correction*theta)*1e-4*(p+e)*theta08;
        dry+=strength*lineShape(f,line.centreGHz,std::hypot(width,.0015),interference);
    }
    // At vacuum the dry continuum tends to zero.
    if (p>0.) {
        const auto d=5.6e-4*(p+e)*theta08;
        const auto f15=std::pow(f,1.5);
        dry+=f*p*theta*theta*(6.14e-5*d/(d*d+f*f)+
            1.4e-12*p*std::pow(theta,1.5)/(1.+1.9e-5*f15));
    }
    for (const auto line:detail::waterVapourLines) {
        const auto strength=line.strength*.1*e*std::pow(theta,3.5)*std::exp(line.decay*(1.-theta));
        const auto width=line.width*1e-4*(p*std::pow(theta,line.broadening)+
            line.mixing*e*std::pow(theta,line.correction));
        const auto effectiveWidth=.535*width+std::sqrt(.217*width*width+
            2.1316e-12*line.centreGHz*line.centreGHz/theta);
        wet+=strength*lineShape(f,line.centreGHz,effectiveWidth,0.);
    }
    const auto dryDb=.1820*f*dry,wetDb=.1820*f*wet;
    // The empirical mixing fit can produce a negative component at some extreme inputs.
    if (dryDb<0. || wetDb<0.) return {"outside_gas_fit",{},{}};
    return value(dryDb+wetDb,{{"dry_db_km",dryDb},{"vapour_db_km",wetDb}});
}

Evaluation refractivity(const Values& args)
{
    const auto t=args.at("temperature_k"),e=args.at("vapour_pressure_hpa");
    const auto dry=77.6*args.at("dry_pressure_hpa")/t;
    const auto wet=(72.+375000./t)*e/t;
    return value(dry+wet,{{"dry_n_units",dry},{"wet_n_units",wet},{"refractive_index",1.+(dry+wet)*1e-6}});
}

Evaluation earthRadius(const Values& args)
{
    const auto radius=args.at("earth_radius_km"),gradient=args.at("gradient_n_km");
    const auto factor=1.+radius*gradient*1e-6;
    if (factor<=1e-6) return {"outside_effective_radius_geometry",{},{}};
    return value(1./factor,{{"effective_radius_km",radius/factor}});
}

Evaluation referenceAtmosphere(const Values& args)
{
    struct Layer { double base,temperature,pressure,lapse; };
    constexpr Layer layers[]={{0.,288.15,1013.25,-6.5},{11.,216.65,226.3226,0.},
        {20.,216.65,54.74980,1.},{32.,228.65,8.680422,2.8},{47.,270.65,1.109106,0.},
        {51.,270.65,.6694167,-2.8},{71.,214.65,.03956649,-2.}};
    const auto h=args.at("geopotential_height_km");
    const auto upper=std::upper_bound(std::begin(layers),std::end(layers),h,
        [](double height,const Layer& candidate){return height<candidate.base;});
    const auto layer=*std::prev(upper);
    const auto dz=h-layer.base,t=layer.temperature+layer.lapse*dz;
    const auto pressure=layer.pressure*(layer.lapse==0.?std::exp(-34.1632*dz/layer.temperature):
        std::pow(layer.temperature/t,34.1632/layer.lapse));
    return value(t,{{"total_pressure_hpa",pressure}});
}

const Entry entries[]={
    {{"p525_free","ITU-R P.525-5","§2.3 eq. (5)","自由空间单程损耗",
      "https://www.itu.int/rec/R-REC-P.525-5-202411-I/en","各向同性点到点自由空间基准",
      {{"distance_m","m",1.,1e9,2800.},frequency("Hz",1e3,1e12,24e9)},
      {"free_space_db","dB"},{{"isotropic_power_ratio","1"},{"geometric_delay_ns","ns"}}},freeSpace},
    {{"p526_edge","ITU-R P.526-16","§4.1 eqs. (26), (31)","单刀刃附加衍射损耗",
      "https://www.itu.int/rec/R-REC-P.526-16-202511-I/en","单理想刀刃，正高度为侵入直达线，衍射角绝对值小于约 0.2 rad",
      {{"height_m","m",-100000.,100000.,2.},{"before_m","m",.001,1e7,300.},
       {"after_m","m",.001,1e7,300.},frequency("Hz",1e3,1e12,24e9)},
      {"diffraction_db","dB"},{{"fresnel_parameter","1"},{"diffraction_angle_rad","rad"}}},knifeEdge},
    {{"p840_liquid","ITU-R P.840-9","Annex 1 §§1–2","液态云雾比衰减",
      "https://www.itu.int/rec/R-REC-P.840-9-202308-I/en","小液态水滴，局部含水量与水滴温度",
      {frequency("GHz",1.,200.,24.),waterTemperature,{"liquid_water_g_m3","g/m³",0.,20.,1.2}},
      {"specific_loss_db_km","dB/km"},{{"liquid_coefficient","(dB/km)/(g/m³)"}}},cloud},
    {{"p840_column","ITU-R P.840-9","Annex 1 §3.1 eqs. (11)–(12)","液态云水柱斜程衰减",
      "https://www.itu.int/rec/R-REC-P.840-9-202308-I/en","提供整柱液态水含量，视线仰角 5°–90°",
      {frequency("GHz",1.,200.,24.),{"liquid_column_kg_m2","kg/m²",0.,100.,.8},{"elevation_deg","deg",5.,90.,30.}},
      {"cloud_column_loss_db","dB"},{{"column_coefficient","dB/(kg/m²)"},{"zenith_loss_db","dB"}}},cloudColumn},
    {{"p838_rain","ITU-R P.838-3","Annex eqs. (1)–(5)","雨的比衰减",
      "https://www.itu.int/rec/R-REC-P.838-3-200503-I/en","指定雨强、倾角及极化角，圆极化使用 45°",
      {frequency("GHz",1.,1000.,24.),{"rain_rate_mm_h","mm/h",0.,500.,30.},{"elevation_deg","deg",-90.,90.,0.},
       {"tilt_deg","deg",-180.,180.,0.}},{"specific_loss_db_km","dB/km"},{{"k","1"},{"alpha","1"}}},rain},
    {{"p676_gas","ITU-R P.676-13","Annex 1 §1, eqs. (1)–(9)","气体逐谱线比衰减",
      "https://www.itu.int/rec/R-REC-P.676-13-202208-I/en","已知局部温度、干气压和水汽分压，输出干和湿分量",
      {frequency("GHz",1.,1000.,60.),airTemperature,dryPressure,vapourPressure},
      {"specific_loss_db_km","dB/km"},{{"dry_db_km","dB/km"},{"vapour_db_km","dB/km"}}},gas},
    {{"p453_refractivity","ITU-R P.453-14","Annex 1 §1, eqs. (1)–(4)","空气无线电折射度",
      "https://www.itu.int/rec/R-REC-P.453-14-201908-I/en","局部大气状态，输出干湿折射度与折射率",
      {airTemperature,dryPressure,vapourPressure},{"refractivity","N-units"},
      {{"dry_n_units","N-units"},{"wet_n_units","N-units"},{"refractive_index","1"}}},refractivity},
    {{"p834_effective_radius","ITU-R P.834-9","§2 eq. (3)","等效地球半径系数",
      "https://www.itu.int/rec/R-REC-P.834-9-201712-I/en","近水平、近地、恒定折射度梯度，正等效半径适用区间",
      {{"earth_radius_km","km",6000.,7000.,6371.},{"gradient_n_km","N/km",-1000.,1000.,-39.}},
      {"effective_radius_factor","1"},{{"effective_radius_km","km"}}},earthRadius},
    {{"p835_reference_air","ITU-R P.835-7","Annex 1 §1 eqs. (2a)–(3g)","全球参考大气温压",
      "https://www.itu.int/rec/R-REC-P.835-7-202408-I/en","0–84.852 km 位势高度，全球年平均参考",
      {{"geopotential_height_km","geopotential km",0.,84.852,1.}},
      {"temperature_k","K"},{{"total_pressure_hpa","hPa"}}},referenceAtmosphere},
    {{"p528_air_ground","ITU-R P.528-5","Annex 2","平滑地球空地基本传输损耗",
      "https://www.itu.int/rec/R-REC-P.528-5-202109-I/en","大圆距离，平均海平面以上高度，极化 0 水平或 1 垂直",
      {{"distance_km","km",0.,2000.,15.},{"lower_msl_m","m",1.5,20000.,10.},
       {"upper_msl_m","m",1.5,20000.,1000.},frequency("Hz",100e6,30e9,500e6),
       {"polarization","code",0.,1.,0.},{"time_percent","%",1.,99.,50.}},
      {"basic_loss_db","dB"},{{"free_space_db","dB"},{"atmospheric_absorption_db","dB"},
       {"lower_terminal_elevation_rad","rad"},{"model_distance_km","km"},
       {"propagation_mode","code"},{"warning_flags","bitmask"}}},detail::aeronautical},
    {{"p1812_terrestrial","ITU-R P.1812-8","Annex 1 §§3–4 and Attachments 1–2",
      "地面剖面室外基本传输损耗","https://www.itu.int/rec/R-REC-P.1812-8-202509-I/en",
      "室外点到区预测；提供地形剖面、气候分区和路径中心折射参数，极化 0 水平或 1 垂直",
      {frequency("Hz",30e6,6e9,600e6),{"time_percent","%",1.,50.,50.},{"location_percent","%",1.,99.,50.},
       {"tx_agl_m","m",1.,3000.,30.},{"rx_agl_m","m",1.,3000.,10.},
       {"delta_n_per_km","N/km",0.,156.9,45.},{"sea_level_refractivity","N-units",0.,500.,325.},
       {"midpoint_lat_deg","deg",-90.,90.,25.},{"tx_coast_km","km",0.,500.,500.},
       {"rx_coast_km","km",0.,500.,500.},{"outdoor_sigma_db","dB",0.,40.,0.},{"polarization","code",0.,1.,0.}},
      {"basic_loss_db","dB"},{{"free_space_db","dB"},{"diffraction_db","dB"},{"troposcatter_db","dB"},
       {"ducting_db","dB"},{"field_strength_dbuv_m_at_1kw_erp","dBµV/m"},{"effective_radius_km","km"},
       {"sea_fraction","1"},{"beta0_percent","%"},{"tx_horizon_km","km"},{"rx_horizon_km","km"},
       {"transhorizon","flag"}},true},nullptr}
};

const Entry* entryFor(std::string_view id)
{
    const auto result=std::find_if(std::begin(entries),std::end(entries),
        [id](const Entry& entry){return entry.model.id==id;});
    return result==std::end(entries)?nullptr:result;
}

} // namespace

const std::vector<Model>& models()
{
    static const auto catalog=[] {
        std::vector<Model> result;
        result.reserve(std::size(entries));
        for (const auto& entry:entries) result.push_back(entry.model);
        return result;
    }();
    return catalog;
}

const Model* findModel(std::string_view id)
{
    const auto* entry=entryFor(id);
    return entry?&entry->model:nullptr;
}

Evaluation evaluate(std::string_view id,const Values& inputs,const std::vector<TerrainProfileSample>& profile)
{
    const auto* entry=entryFor(id);
    if (!entry) return {"unknown_model",{},{}};
    for (const auto input:entry->model.inputs) {
        const auto found=inputs.find(input.key);
        if (found==inputs.end()) return {"missing_input",{},{}};
        const auto number=found->second;
        if (!(number>=input.minimum && number<=input.maximum)) return {"input_out_of_range",{},{}};
    }
    if (inputs.size()!=entry->model.inputs.size()) return {"unexpected_input",{},{}};
    if (entry->model.terrainProfile) return detail::terrestrial(inputs,profile);
    if (!profile.empty()) return {"unexpected_profile",{},{}};
    return entry->evaluate(inputs);
}

} // namespace vsgraysim::radio
