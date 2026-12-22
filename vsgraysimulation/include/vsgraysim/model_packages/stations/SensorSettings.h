#pragma once
#include "StationFields.h"
#include <vsgraysim/earth/VoxelEquipmentRuntime.h>
#include <glm/gtc/quaternion.hpp>
#include <random>

namespace vsgraysim::stations {
using Spec=earth::VoxelEquipmentSpec;
inline Json sensorFields(const Spec& spec,const earth::VoxelEquipmentConfig& config){
    const auto& s=spec.sensor;
    const auto& p=s.profile;
    if(s.radar && (!s.echo_only||spec.equipment.type!=SensorType::RADAR))return Json::array();
    auto fields=Json::array({field("azimuth_deg","方位偏置 °",0,-180,180),
                             field("tilt_deg","仰角偏置 °",0,-90,90)});
    if(s.radar){
        const auto& r=*s.radar;
        Json options={{"authored","场景扫描"},{"fixed","定向"},{"sector","扇区搜索"},{"circle","周扫"},{"echo_range","回波跟踪 · 固定波束测距"}};
        for(const auto& platform:config.platforms)
            if(platform.id!=spec.equipment.platform_id && platform.object!=spec.mountObject)
                options["track/"+std::to_string(platform.id)]="真值随动 · "+platform.name;
        fields.push_back(choices("scan","指向模式","authored",options));
        fields.push_back(field("extent_deg","扇区宽度 °",spec.scan?spec.scan->extentDegrees:60.,.1,360));
        fields.push_back(field("period_s","扫描周期 s",spec.scan?spec.scan->periodSeconds:6.,.1,3600));
        if(r.n_fast>=32&&r.sample_rate_hz/r.prf>=32){
            fields.push_back(choices("waveform","发射波形","authored",{{"authored","场景波形"},{"impulse","单采样脉冲"},
                {"lfm","线性调频 · 32 点"},{"phase_code","相位编码 · Barker 13"}}));
            fields.push_back(field("sweep_mhz","调频带宽 MHz",r.bandwidth_hz/1e6,1e-6,r.sample_rate_hz/1e6,.001));
        }
    }else{
        const double width=p.width*p.detector.pixel_pitch_um*.001;
        const double focal=.5*width/std::tan(glm::radians(p.fov_deg*.5));
        fields.push_back(field("focal_mm","等效焦距 mm",focal,std::max(.01,width*.135),std::max(focal*8.,width*4.),.001));
        if(s.output!=rockyenv::sensor::ProductStage::Scene)
            fields.push_back(field("integration_ms",spec.equipment.type==SensorType::VIS?"曝光 ms":"积分 ms",
                p.detector.integration_ms,.001,1000.*s.period_seconds,.001));
    }
    return fields;
}
inline Spec tune(const Spec& authored,const earth::VoxelEquipmentConfig& config,const Json& input){
    const auto args=settings(sensorFields(authored,config),input);
    auto spec=authored;
    auto& p=spec.sensor.profile;
    auto& a=spec.aperture;
    const auto forward=glm::normalize(a.forward);
    const auto right=glm::normalize(glm::cross(forward,a.up));
    const auto q=glm::angleAxis(-glm::radians(args.at("azimuth_deg").get<double>()),glm::dvec3(0,1,0))*
                 glm::angleAxis(glm::radians(args.at("tilt_deg").get<double>()),right);
    a.forward=q*forward;
    a.up=q*glm::normalize(glm::cross(right,forward));
    if(!spec.sensor.radar){
        const double width=p.width*p.detector.pixel_pitch_um*.001;
        p.fov_deg=glm::degrees(2.*std::atan(.5*width/args.at("focal_mm").get<double>()));
        if(args.contains("integration_ms"))p.detector.integration_ms=args.at("integration_ms").get<double>();
        if(spec.visual){spec.visual->horizontalDegrees.reset();spec.visual->verticalDegrees.reset();}
        return spec;
    }
    const auto mode=args.at("scan").get<std::string>();
    if(mode!="authored")spec.scan.reset();
    if(mode=="sector"||mode=="circle"){
        using Scan=Spec::Scan;
        spec.scan=Scan{mode=="sector"?Scan::Mode::Sector:Scan::Mode::Circular,args.at("period_s"),0.,
                       mode=="circle"?360.:args.at("extent_deg").get<double>(),{0,1,0}};
    }
    for(const auto& platform:config.platforms)if(mode=="track/"+std::to_string(platform.id))
        spec.referenceObject=platform.object;
    auto& r=*spec.sensor.radar;
    const auto wave=args.value("waveform","authored");
    if(wave!="authored"){
        using Wave=model_packages::PreviewWaveform;
        spec.previewWaveform={};
        r.bandwidth_hz=r.sample_rate_hz;
        if(wave=="lfm"){
            r.bandwidth_hz=args.at("sweep_mhz").get<double>()*1e6;
            spec.previewWaveform=Wave::chirp(32,r.bandwidth_hz/r.sample_rate_hz);
        }else if(wave=="phase_code"){
            r.bandwidth_hz=r.sample_rate_hz*.5;
            spec.previewWaveform=Wave::binary({1,1,1,1,1,-1,-1,1,1,-1,1,-1,1},2);
        }
        r.pulse_width_s=std::max<size_t>(1,spec.previewWaveform.samples.size())/r.sample_rate_hz;
    }
    return spec;
}

// Raw GPU echoes are impulse responses. Shape before adding receiver noise,
// with independent zero padding at each receive gate (no circular wrap).
inline void shapeEcho(rockyenv::sensor::GpuMeasurementProduct& product,const Spec& spec){
    if(spec.previewWaveform.samples.empty())return;
    const auto& r=*spec.sensor.radar;
    if(product.iq.size()!=size_t(r.n_fast)*r.cpi_pulses)throw std::runtime_error("invalid impulse response");
    std::vector<std::complex<float>> gate(r.n_fast);
    std::mt19937 gen(uint32_t(product.frame_id*2654435761u)^spec.sensor.id);
    std::normal_distribution<float> noise;
    const float sigma=float(r.receiver_noise_iq_rms/std::sqrt(2.));
    for(size_t i=0;i<product.iq.size();i+=r.n_fast){
        std::fill(gate.begin(),gate.end(),std::complex<float>{});
        for(size_t j=0;j<r.n_fast;++j)if(product.iq[i+j]!=std::complex<float>{})
            spec.previewWaveform.add(gate.data()+j,r.n_fast-j,product.iq[i+j]);
        for(size_t j=0;j<r.n_fast;++j)
            product.iq[i+j]=gate[j]+sigma*std::complex<float>{noise(gen),noise(gen)};
    }
}
}
