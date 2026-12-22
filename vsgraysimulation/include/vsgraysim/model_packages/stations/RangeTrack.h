#pragma once
#include "StationFields.h"
#include <vsgraysim/broker/SensorFrames.h>
#include <vsgraysim/model_packages/equipment/maritime_radar/PreviewWaveform.h>
#include <algorithm>

namespace vsgraysim::stations {
// Single fixed-beam range gate. No target identity, angle estimate or ground
// truth input. A coherent surface return can also hold this gate.
struct RangeTrack {
    model_packages::PreviewWaveform pulse;
    std::optional<double> last;
    std::optional<uint64_t> previousFrame;
    uint32_t hits=0;
    Json report;
    void observe(const RadarFrame& frame) {
        if(frame.stage!=0||frame.empty()||!frame.receiver||frame.sample_rate_hz<=0||
           frame.rd_map.size()!=size_t(frame.range_bins)*frame.doppler_bins)return;
        if(previousFrame && frame.frame_id!=*previousFrame+1){
            last.reset();
            hits=0;
        }
        previousFrame=frame.frame_id;
        const auto taps=std::max<size_t>(1,pulse.samples.size());
        const double spacing=299792458./(2.*frame.sample_rate_hz);
        double peak=0,range=0;
        const double noise=frame.receiver->noise_iq_rms;
        for(uint32_t bin=0;bin+taps<=frame.range_bins;++bin){
            const auto distance=frame.rangeAtBin(bin);
            if(distance>frame.range_max)break;
            if(last && std::abs(distance-*last)>4*spacing)continue;
            double power=0;
            for(uint32_t p=0;p<frame.doppler_bins;++p){
                const auto* raw=frame.rd_map.data()+size_t(p)*frame.range_bins+bin;
                auto sample=*raw;
                if(!pulse.samples.empty()){
                    sample={};
                    for(size_t i=0;i<taps;++i)sample+=raw[i]*std::conj(pulse.samples[i]);
                }
                power+=std::norm(sample);
            }
            if(power>peak){peak=power;range=distance;}
        }
        const bool detected=peak>8.*noise*noise*taps*frame.doppler_bins;
        if(detected){last=range;hits=std::min(3u,hits+1);}
        else {last.reset();hits=0;}
        report={{"state",hits>=3?"tracking":hits?"candidate":"no_return"},
                {"frame_id",std::to_string(frame.frame_id)},{"sample_s",frame.sim_time}};
        if(hits>=3)report["slant_range_m"]=range;
    }
};
}
