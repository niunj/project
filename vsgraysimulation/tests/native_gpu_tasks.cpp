#include <rocky_env/GpuSensorRuntime.h>
#include <tasks/GpuTaskRuntime.h>
#include <tasks/GpuDevices.h>
#include <VoxelDeviceContext.h>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <cstdlib>
#include <cmath>
#include <limits>

using namespace rockyenv::sensor;
namespace gt=vsgraysim::gpu_tasks;
namespace {
void require(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
void graph(){
    gt::Device a,b;
    a.uuid="alpha";b.uuid="beta";
    a.freeBytes=2048;b.freeBytes=4096;b.atomicAdd=true;
    std::array cards{a,b};
    std::array groups{gt::Demand{false,512,100},gt::Demand{true,512,10}};
    auto order=gt::place(cards,groups);
    require(order[1]==std::vector<std::string>{"beta"}&&order[0].front()=="alpha","GPU capability routing");
    cards[0].freeBytes=256;
    require(gt::place(cards,groups)[0].front()=="beta","GPU budget ignored");
    auto op=[](VkCommandBuffer){};
    std::vector<gt::Task> tasks{
        {{{1,true}},op},
        {{{1,false},{2,true,0,8}},op},
        {{{1,false},{2,true,8,15}},op},
        {{{2,false}},op},
        {{{1,true}},op}
    };
    auto plan=gt::schedule(tasks,3);
    require(plan[1].lane!=plan[2].lane&&plan[2].dependencies.size()==1,"disjoint ranges serialized");
    require(plan[3].dependencies.size()==2&&plan[4].dependencies.size()==3,"missing join or WAR");
    tasks[0].after={3};
    bool rejected=false;
    try{gt::schedule(tasks,3);}catch(const std::invalid_argument&){rejected=true;}
    require(rejected,"cycle accepted");
    for(uint32_t n=1;n<=1025;++n){
        uint32_t pos=0;
        for(auto part:gt::splitRows(n,7)){
            require(pos==part.first&&pos%8==0&&part.count,"invalid strip");
            pos+=part.count;
        }
        require(pos==n,"missing rows");
    }
}
struct Result {
    std::vector<GpuMeasurementProduct> products;
    GpuSensorRuntime::Statistics stats;
};
Result capture(bool serial,bool moving,bool large,bool radar,SensorDevicePtr device){
    if(serial)setenv("VSGRAYSIM_GPU_SERIAL_REFERENCE","1",1);
    else unsetenv("VSGRAYSIM_GPU_SERIAL_REFERENCE");
    auto mesh=std::make_shared<SensorMesh>();
    mesh->positions={{-2,-2,0},{2,-2,0},{2,2,0},{-2,2,0}};
    mesh->thermal.resize(4,{300,.9f});
    mesh->material.resize(4);mesh->uv.resize(4);mesh->slot.resize(4);
    mesh->indices={0,1,2,0,2,3};
    GpuSensorSpec a;
    a.id=1;a.profile.width=large?773:37;a.profile.height=large?691:25;
    a.profile.fov_deg=60;a.period_seconds=.08;a.profile.detector.integration_ms=5;
    a.profile.band=BandSpec::make(BandType::TV);
    a.output=large?ProductStage::Scene:ProductStage::Image;
    std::vector<GpuSensorSpec> specs{a};
    if(!large){
        auto b=a;b.id=2;b.profile.band=BandSpec::make(BandType::MWIR);
        specs.push_back(b);
        if(radar){
            auto c=a;c.id=3;c.output=ProductStage::Focal;
            RadarChainParams p;
            p.width=a.profile.width;p.height=a.profile.height;p.cpi_pulses=8;p.prf=100;
            p.n_fast=128;p.range_min_m=0;p.range_max_m=100;p.sample_rate_hz=30e6;
            p.bandwidth_hz=30e6;p.pulse_width_s=1/p.sample_rate_hz;p.beam_width_rad=1.;
            c.radar=p;specs.push_back(c);
        }
    }
    GpuSensorRuntime runtime;
    std::vector<RadarMaterial> materials(1);
    materials[0].emissivity=.9f;
    runtime.initialize({{"quad",mesh,glm::dmat4(1.),true}},materials,specs,false,device);
    if(large&&!serial)runtime.setTaskPolicy({4,4,false});
    auto truth=[&](uint32_t id,double t,GpuAperture& eye,auto& poses,auto& masks){
        eye.position={id*.1,0,10};eye.forward={0,0,-1};
        poses.push_back(glm::translate(glm::dmat4(1.),{moving?t:0.,0.,0.}));masks.push_back(true);
    };
    Result result;
    runtime.advanceTo(.16,truth,{},[&](auto&& value){result.products.push_back(std::move(value));});
    result.stats=runtime.statistics();
    require(!runtime.lastTaskSample(),"timestamps enabled by default");
    if(large&&!serial){
        bool rejected=false;
        try{runtime.setTaskPolicy({65,1,true});}catch(const std::invalid_argument&){rejected=true;}
        require(rejected,"unbounded strip policy accepted");
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(device->physical(),&props);
        const bool profile=props.limits.timestampComputeAndGraphics;
        const float* recycled=nullptr;
        for(int i=3;i<=5;++i){
            // Odd film size, serial strips, auto selection and an owned output
            // that must remain stable when later products reuse the host slot.
            runtime.setTaskPolicy({i==3?4u:0u,i==3?1u:0u,profile});
            runtime.advanceTo(.08*i,truth,{},[&](GpuMeasurementProduct&& value){
                require(value.rgba==result.products.front().rgba,"reused readback changed pixels");
                if(i>3)require(recycled==value.rgba.data(),"synchronous sink lost its buffer");
                recycled=value.rgba.data();
            });
            require(runtime.statistics().lastProducts==1,"probe lost frame");
            if(profile){
                auto t=runtime.lastTaskSample();
                require(t&&t->traceJoinMs+t->resolveMs+t->transferMs>0,"missing GPU timings");
                if(i==3||runtime.hardwareRayTracing())
                    require(t->queues==1&&t->submissions==1&&t->strips==(i==3?4:1),"bad single graph policy");
            }
        }
    }
    return result;
}
}
int main()try{
    graph();
    auto device=SensorDevice::create();
    auto runtime=device->taskRuntime();
    auto count=runtime->lanes();
    auto op=[](VkCommandBuffer){};
    gt::Task a{{{1,true}},op};
    runtime->enqueue({&a,1});
    bool rejected=false;
    try{runtime->enqueue({&a,1});}catch(const std::logic_error&){rejected=true;}
    require(rejected,"reused pending graph");
    if(!runtime->wait(0))require(runtime->wait(),"timeout");
    for(int mode=0;mode<3;++mode){
        auto run=[&](bool serial){return capture(serial,mode==1,mode==2,device->sharedFloatAdd(),device);};
        auto ref=run(true),result=run(false);
        require(ref.products.size()==result.products.size()&&result.products.size()>=2,"lost products");
        for(size_t i=0;i<ref.products.size();++i){
            const auto& x=ref.products[i];const auto& y=result.products[i];
            require(x.sensor_id==y.sensor_id&&x.frame_id==y.frame_id&&x.start_time==y.start_time&&
                    x.end_time==y.end_time&&x.width==y.width&&x.height==y.height,"acquisition identity changed");
            require(x.rgba==y.rgba,"camera pixels changed");
            require(x.iq.size()==y.iq.size(),"radar length");
            float peak=0;
            for(auto z:x.iq)peak=std::max(peak,std::abs(z));
            for(size_t k=0;k<x.iq.size();++k)
                require(std::abs(x.iq[k]-y.iq[k])<=std::max(1.e-12f,128*std::numeric_limits<float>::epsilon()*peak),"IQ mismatch");
        }
        auto& s=result.stats;
        std::cout<<"mode "<<mode<<" queues "<<s.peakQueues<<" strips "<<s.traceStrips
            <<" tasks "<<s.graphTasks<<" refits "<<s.sharedRefits<<" submits "<<s.queueSubmissions
            <<" radar "<<device->sharedFloatAdd()<<std::endl;
        if(mode==0)require(s.maxBatchSize==(device->sharedFloatAdd()?3:2)&&s.multiEquipmentBatches==2,"batch split");
        if(mode==1&&device->sharedFloatAdd())require(s.dynamicCpis==2,"moving CPI collapsed");
        if(count>1&&mode!=1)require(s.peakQueues>=2,"parallel graph not dispatched");
        if(count>1&&mode==2)require(s.traceStrips>=4,"large receiver not split");
    }
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
