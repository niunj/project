#pragma once
#include <cmath>
#include <complex>
#include <stdexcept>
#include <vector>

namespace vsgraysim::model_packages {
// Finite, unit peak complex envelope for the explicitly selected CPU preview.
// No matched filtering: the broker publishes receiver samples.
struct PreviewWaveform {
    enum class Kind { Impulse, LinearFm, PhaseCode };
    Kind kind=Kind::Impulse;
    std::vector<std::complex<float>> samples;
    const char* name() const {
        return kind==Kind::LinearFm?"lfm":kind==Kind::PhaseCode?"phase_code":"impulse";
    }
    static PreviewWaveform chirp(unsigned count,double sweepFraction) {
        if(count<2||count>4096||!(sweepFraction>0&&sweepFraction<=1))
            throw std::invalid_argument("invalid preview sweep");
        PreviewWaveform wave{Kind::LinearFm,{}};
        for(unsigned i=0;i<count;++i){
            const auto t=double(i)-.5*(count-1);
            wave.samples.push_back(std::polar(1.f,float(3.141592653589793*sweepFraction*t*t/count)));
        }
        return wave;
    }
    static PreviewWaveform binary(const std::vector<int>& code,unsigned samplesPerChip) {
        if(code.size()<2||code.size()>256||!samplesPerChip||samplesPerChip>4096/code.size())
            throw std::invalid_argument("invalid preview phase code length");
        PreviewWaveform wave{Kind::PhaseCode,{}};
        for(int sign:code){
            if(sign!=1&&sign!=-1)throw std::invalid_argument("binary phase chips must be -1 or +1");
            wave.samples.insert(wave.samples.end(),samplesPerChip,std::complex<float>(float(sign),0));
        }
        return wave;
    }
    void add(std::complex<float>* gate,size_t available,std::complex<float> amplitude)const {
        if(samples.empty()){if(available)gate[0]+=amplitude;return;}
        for(size_t i=0;i<available&&i<samples.size();++i)gate[i]+=amplitude*samples[i];
    }
};
}
