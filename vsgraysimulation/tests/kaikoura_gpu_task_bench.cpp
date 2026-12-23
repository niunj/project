// Run from the project root. One immutable survey, one camera, one device.
// Rotate the starting policy every round to limit clock/thermal bias.
#include <vsgraysim/earth/VoxelSceneSensors.h>
#include <rocky_env/GpuSensorRuntime.h>
#include <tasks/GpuTaskRuntime.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace vsgraysim::earth;
using namespace rockyenv::sensor;
using json=nlohmann::json;
using Clock=std::chrono::steady_clock;
namespace {
VoxelSceneSensorData sector(){
    auto path=std::filesystem::absolute("models/Terrain/Regions/kaikoura/semantic/detail.vscene.json");
    auto doc=json::parse(std::ifstream(path));
    doc.erase("ocean");
    auto& objects=doc.at("objects").get_ref<json::array_t&>();
    std::erase_if(objects,[](const json& o){
        if(o.at("role")=="terrain"){
            const auto& b=o.at("source").at("earth").at("coverage");
            return b.at("max_x")!=-400||b.at("min_z")!=200;
        }
        auto& pos=o.at("position_m");
        return pos[0]>=-400||pos[2]<200||pos[2]>=400;
    });
    return makeVoxelSceneSensorData(VoxelScene::load(doc,path.string())->snapshot(),true);
}
struct Mode {std::string name; uint32_t strips,queues;};
json summarize(const json& samples){
    json stats;
    for(auto& [key,value]:samples.at(0).items()){
        std::vector<double> v;
        for(auto& s:samples)v.push_back(s.at(key).get<double>());
        std::sort(v.begin(),v.end());
        auto percentile=[&](double p){return v.at(size_t(std::ceil(p*v.size()))-1);};
        stats[key]={percentile(.50),percentile(.95),percentile(.99)};
    }
    return stats;
}
}
int main(int argc,char** argv)try{
    if(argc!=5&&!(argc==6&&std::string(argv[5])=="return"))throw std::invalid_argument("usage: sim_gpu_task_bench width height rounds report.json [return]");
    int width=std::stoi(argv[1]),height=std::stoi(argv[2]),rounds=std::stoi(argv[3]);
    if(width<64||height<64||rounds<1||rounds>10000)throw std::invalid_argument("invalid benchmark range");
    auto data=sector();
    auto device=SensorDevice::create();
    const auto lanes=device->taskRuntime()->lanes();
    std::vector<Mode> modes{{"whole",1,1},{"four_serial",4,1}};
    if(lanes>=2)modes.push_back({"two_parallel",2,2});
    if(lanes>=4)modes.push_back({"four_parallel",4,4});
    GpuSensorSpec spec;
    spec.id=1;
    spec.profile.width=width;spec.profile.height=height;
    spec.profile.fov_deg=60;spec.period_seconds=.04;
    spec.profile.detector.integration_ms=5;
    spec.profile.band=BandSpec::make(BandType::TV);
    spec.output=ProductStage::Scene;
    GpuSensorRuntime runtime;
    runtime.initialize(data.instances,data.materials,{spec},false,device,&data.textures);
    auto truth=[&](uint32_t,double,GpuAperture& eye,auto& poses,auto& masks){
        eye.position={-456,85,320};
        eye.forward=glm::normalize(glm::dvec3(-500,70,295)-eye.position);
        for(auto& instance:data.instances){
            poses.push_back(instance.transform);
            masks.push_back(instance.visible);
        }
    };
    constexpr int warmup=6;
    json report={{"device",runtime.deviceName()},{"hardware_rt",runtime.hardwareRayTracing()},
        {"width",width},{"height",height},{"instances",data.instances.size()},{"lanes",lanes},
        {"warmup_per_mode",warmup},{"samples_per_mode",rounds},{"percentiles",{"P50","P95","P99"}}};
    std::cerr<<report.dump()<<std::endl;
    const bool giveBack=argc==6;
    report["return_previous_rgba"]=giveBack;
    std::vector<float> reference,pixels;
    int frame=0;
    for(int r=-warmup;r<rounds;++r){
        for(size_t i=0;i<modes.size();++i){
            const auto& m=modes[(i+r+warmup)%modes.size()];
            runtime.setTaskPolicy({m.strips,m.queues,true});
            if(!giveBack)std::vector<float>().swap(pixels);
            auto start=Clock::now();
            runtime.advanceTo(++frame*spec.period_seconds,truth,{},[&](GpuMeasurementProduct&& p){
                pixels.swap(p.rgba);
            });
            double elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            auto sample=runtime.lastTaskSample();
            if(!sample||sample->strips!=m.strips||sample->queues!=m.queues||
               runtime.statistics().lastProducts!=1||pixels.size()!=size_t(width)*height*4)
                throw std::runtime_error("wrong measurement or policy "+m.name);
            if(reference.empty()){
                double lo=INFINITY,hi=-INFINITY;
                for(size_t j=0;j<pixels.size();++j){
                    if(!std::isfinite(pixels[j]))throw std::runtime_error("non-finite output");
                    if(j%4==0){lo=std::min(lo,double(pixels[j]));hi=std::max(hi,double(pixels[j]));}
                }
                if(!(hi>lo))throw std::runtime_error("empty reference");
                report["red_range"]={lo,hi};
                reference=pixels;
            }else if(std::memcmp(reference.data(),pixels.data(),pixels.size()*sizeof(float)))
                throw std::runtime_error("pixel mismatch "+m.name+" at frame "+std::to_string(frame));
            if(r<0)continue;
            auto& t=*sample;
            auto work=t.refitMs+t.traceJoinMs+t.resolveMs;
            report["samples"][m.name].push_back({{"refit",t.refitMs},{"trace_join",t.traceJoinMs},
                {"resolve",t.resolveMs},{"gpu_work",work},{"gpu_copy",t.transferMs},{"gpu_total",work+t.transferMs},
                {"host_submit",t.submitMs},{"host_copy",t.hostCopyMs},{"delivery",elapsed},{"submissions",t.submissions}});
        }
    }
    report["bit_exact_frames"]=frame;
    for(auto& [name,samples]:report["samples"].items()){
        auto stats=summarize(samples);
        report["summary"][name]=stats;
        std::cout<<name<<" GPU "<<stats["gpu_total"]<<" delivery "<<stats["delivery"]<<std::endl;
    }
    std::ofstream out(argv[4]);
    out<<report.dump()<<std::endl;
    if(!out)throw std::runtime_error("report write failed");
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
