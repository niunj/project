#include "ServiceProducts.h"
#include <vsgraysim/broker/SimDataBroker.h>
#include <vsgraysim/broker/VisiblePreview.h>
#include <QByteArray>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <limits>

namespace vsgraysim::service {
namespace {
using json=nlohmann::json;
json image(const std::vector<float>& values,uint32_t width,uint32_t height,uint8_t stage,float adcMax=0) {
    if(!width||!height||values.size()!=size_t(width)*height||values.size()>2048u*2048u)return nullptr;
    // Bound the preview transport while retaining the original product's dimensions and stage.
    const uint32_t stride=std::max(1u,(std::max(width,height)+511)/512);
    const uint32_t outW=(width+stride-1)/stride,outH=(height+stride-1)/stride;
    float lo=0,hi=1;
    if(adcMax>0)hi=adcMax;
    else if(stage!=4){
        lo=std::numeric_limits<float>::infinity();hi=-lo;
        for(const float v:values)if(std::isfinite(v)){lo=std::min(lo,v);hi=std::max(hi,v);}
    }
    const double range=double(hi)-lo;
    QByteArray gray(int(outW*outH),0);
    if(std::isfinite(range)&&range>0)for(uint32_t y=0;y<outH;++y)for(uint32_t x=0;x<outW;++x){
        const auto value=values[size_t(y*stride)*width+x*stride];
        if(std::isfinite(value))gray[int(y*outW+x)]=char(std::lround(255*std::clamp((double(value)-lo)/range,0.,1.)));
    }
    return {{"pixel_format","gray8"},{"width",outW},{"height",outH},{"source_width",width},{"source_height",height},
        {"mapping",adcMax>0?"display_adc_scale":stage==4?"display_normalized":"display_minmax"},
        {"pixels_base64",gray.toBase64().toStdString()}};
}

template<class Frame>
json metadata(const Frame& frame,const char* kind) {
    return {{"kind",kind},{"frame_id",std::to_string(frame.frame_id)},{"platform_id",frame.platform_id},
        {"equipment_id",frame.sensor_id},{"sim_time_s",frame.sim_time},
        {"content_revision",std::to_string(frame.surface_revision)},{"stage",frame.stage}};
}

json preview(uint32_t id,const json& platforms,const json& navigation,
             uint64_t tick,uint64_t revision,double time) {
    auto& broker=SimDataBroker::instance();
    if(const auto frame=broker.sonarSnapshot(id)){
        auto out=metadata(*frame,"depth_sounder");
        out.update({{"water_depth_m",frame->water_depth_m},{"clearance_m",frame->clearance_m},
            {"bottom",unsigned(frame->bottom)},{"two_way_ms",frame->two_way_ms}});
        return out;
    }
    for(const auto& device:navigation)if(device.at("id")==id){
        for(const auto& platform:platforms)if(platform.at("platform_id")==device.at("platform_id")){
            const auto& nav=platform.at("navigation");
            return {{"kind","navigation"},{"frame_id",std::to_string(tick)},{"equipment_id",id},
                {"platform_id",platform.at("platform_id")},{"sim_time_s",time},
                {"content_revision",std::to_string(revision)},{"navigation",nav}};
        }
        return nullptr;
    }
    RadarFrame radar;
    if (broker.latestRadar(id, &radar) && !radar.empty() &&
        radar.rd_map.size() == size_t(radar.range_bins) * radar.doppler_bins) {
        auto out = metadata(radar, "radar");
        out["radar"] = {{"range_bins",radar.range_bins}, {"pulses",radar.doppler_bins},
                        {"sample_rate_hz",radar.sample_rate_hz}, {"beam_az_deg",radar.beam_az_deg},
                        {"bandwidth_hz",radar.bandwidth},{"prf_hz",radar.prf},{"pulse_width_s",radar.pulse_width}};
        auto& fields=out["radar"];
        if(radar.range_max>radar.range_min){
            fields["range_min_m"]=radar.range_min;
            fields["range_max_m"]=radar.range_max;
        }
        if(radar.receiver && radar.receiver->valid()) {
            fields["noise_iq_rms"]=radar.receiver->noise_iq_rms;
            fields["first_transmit_s"]=radar.receiver->first_transmit_s;
        }
        if (radar.stage == 0) {
            // First pulse, without interpolation or a display-side receiver model.
            const auto count = std::min(512u, radar.range_bins);
            json samples = json::array();
            for (uint32_t i=0; i<count; ++i) {
                const auto iq = radar.rd_map[i];
                if (!std::isfinite(iq.real()) || !std::isfinite(iq.imag())) return nullptr;
                samples.push_back({iq.real(), iq.imag()});
            }
            out["radar"]["first_pulse"] = std::move(samples);
        } else if (radar.stage == 2 && radar.rd_map.size() <= 2048u*2048u) {
            std::vector<float> db;
            db.reserve(radar.rd_map.size());
            for (const auto iq : radar.rd_map) db.push_back(20.f * std::log10(std::max(1e-12f,std::abs(iq))));
            out["image"] = image(db,radar.range_bins,radar.doppler_bins,radar.stage);
        } else return nullptr;
        return out;
    }
    VisFrame vis;
    if(broker.latestVis(id,&vis)&&!vis.empty()){
        auto out=metadata(vis,"visible");
        if(vis.fov>0.)out["fov_rad"]=vis.fov;
        if(vis.exposure_time>0.)out["exposure_s"]=vis.exposure_time;
        const auto* camera=vis.camera ? &*vis.camera : nullptr;
        if(camera)out["camera"]={{"profile_id",camera->profile_id},{"profile_revision",camera->profile_revision},
            {"exposure_start_ns",std::to_string(camera->exposure_start_ns)},{"exposure_end_ns",std::to_string(vis.timestamp_ns)},
            {"exposure_samples",camera->exposure_samples},{"adc_bits",camera->adc_bits},{"black_level_dn",camera->black_level_dn},
            {"analog_gain",camera->analog_gain},{"channels",camera->channels},{"focal_length_mm",camera->focal_length_mm},
            {"focus_distance_m",camera->focus_distance_m},{"raw_available",!camera->raw_dn.empty()},
            {"encoding",vis.stage==4?"srgb":vis.stage==3?"dn":vis.stage==2?"irradiance":"radiance"}};
        if(vis.hasLinearRgb()||(camera&&!camera->srgb.empty())){
            const auto stride=std::max(1u,(std::max(vis.width,vis.height)+511)/512);
            QByteArray bytes;
            const bool isp=camera&&!camera->srgb.empty();
            if(isp){
                bytes.reserve(qsizetype((vis.width+stride-1)/stride)*((vis.height+stride-1)/stride)*3);
                for(uint32_t y=0;y<vis.height;y+=stride)for(uint32_t x=0;x<vis.width;x+=stride)
                    bytes.append(reinterpret_cast<const char*>(camera->srgb.data()+3*(size_t(y)*vis.width+x)),3);
            }else{
                const auto pixels=visibleRgbPreview(vis.linear_rgb,vis.width,vis.height,stride);
                bytes=QByteArray(reinterpret_cast<const char*>(pixels.data()),qsizetype(pixels.size()));
            }
            out["image"]={{"pixel_format","rgb8"},{"width",(vis.width+stride-1)/stride},
                {"height",(vis.height+stride-1)/stride},{"source_width",vis.width},{"source_height",vis.height},
                {"mapping",isp?"camera_srgb":"display_rgb_srgb_p99"},{"pixels_base64",bytes.toBase64().toStdString()}};
        }else out["image"]=image(vis.intensity,vis.width,vis.height,vis.stage,
                                 camera&&vis.stage==3?float((1u<<camera->adc_bits)-1u):0.f);
        return out;
    }
    IrFrame ir;
    if(broker.latestIr(id,&ir)&&!ir.empty()){
        auto out=metadata(ir,"infrared");
        if(ir.fov_horizontal>0.)out["horizontal_fov_rad"]=ir.fov_horizontal;
        if(ir.integration_time>0.)out["exposure_s"]=ir.integration_time;
        if(ir.wavelength_min>0. && ir.wavelength_max>ir.wavelength_min)
            out["band_um"]={ir.wavelength_min,ir.wavelength_max};
        out["image"]=image(ir.radiance,ir.width,ir.height,ir.stage);
        return out;
    }
    return nullptr;
}
}

void refreshPreviewProducts(const std::filesystem::path& directory,const std::set<uint32_t>& desired,
                            const json& platforms,const json& navigation,const json& equipment,
                            uint64_t tick,uint64_t revision,double time) {
    for(const auto id:desired) {
        const auto info=EquipmentRegistry::instance().findById(id);
        if(info&&!info->powered)continue;
        auto product=preview(id,platforms,navigation,tick,revision,time);
        if(product.is_null())continue;
        // Pin tuning to this measured product. A historical request must not
        // inherit the most recently selected waveform or pointing settings.
        for(const auto& unit:equipment)if(unit.at("id")==id){
            if(unit.contains("sample_available")&&!unit.at("sample_available").get<bool>()){product=nullptr;break;}
            if(product.contains("radar")&&unit.contains("waveform"))product["radar"]["waveform"]=unit.at("waveform");
            if(unit.contains("range_track")&&unit.at("range_track").at("frame_id")==product.at("frame_id"))
                product["range_track"]=unit.at("range_track");
            if(unit.contains("station")&&unit.at("station").contains("input")){
                product["settings"]=unit.at("station").at("input");
                product["settings_tick"]=unit.at("station").at("tick");
            }
            break;
        }
        if(product.is_null())continue;
        QSaveFile file(QString::fromStdString((directory/("frame-"+std::to_string(id)+".json")).string()));
        const auto body=QByteArray::fromStdString(product.dump());
        if(file.open(QIODevice::WriteOnly)&&file.write(body)==body.size())file.commit();
    }
}
}
