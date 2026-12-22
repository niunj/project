// Optional diagnostic, built against the installed SDK. No timing gate in CTest.
#include <vsgraysim/engine/Engine.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <iostream>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace vsgraysim::sdk;
using Clock=std::chrono::steady_clock;

static double ms(Clock::duration d) {
    return std::chrono::duration<double,std::milli>(d).count();
}

static double percentile(std::vector<double> values,unsigned q=95) {
    std::sort(values.begin(),values.end());
    return values.at((q*values.size()+99)/100-1);
}

int main(int argc,char** argv) try {
    if(argc<2||argc>5)throw std::invalid_argument("usage: kaikoura_motion topic.json [output.csv [in-flight [frames]]]");
    std::ofstream csv;
    if(argc>=3) {
        csv.open(argv[2]);
        if(!csv)throw std::runtime_error("cannot open CSV for writing");
    }
    std::ostream& output=argc>=3?csv:std::cout;
    Simulation run(argv[1]);
    World world;
    run.bind(world);
    auto snapshot=world.pin();
    Camera camera;
    camera.width=1280;
    camera.height=720;
    camera.eye={-147.5,37,85};
    camera.target={-181,17,174};
    camera.verticalFovDegrees=52;
    Viewport view;
    const auto limit=argc>=4?std::stoul(argv[3]):2ul;
    if(limit!=1&&limit!=2)throw std::invalid_argument("in-flight must be 1 or 2");
    view.setMaxFramesInFlight(unsigned(limit));
    view.setCamera(camera);
    view.setResourcePriority(ResourcePriority::Foreground);
    // Force basic tiers for comparable work. This is not a 1 ms target.
    view.setFrameBudgetMs(1.f);
    constexpr int warmup=96;
    const auto count=argc==5?std::stoul(argv[4]):48ul;
    if(!count||count>36000)throw std::invalid_argument("frames must be between 1 and 36000");
    const int samples=int(count);
    std::deque<Clock::time_point> starts;
    std::vector<double> gpu,opaque,interval,delivery;
    auto prior=Clock::now();
    std::uint64_t serial=0;
    output<<"frame,gpu_ms,opaque_ms,interval_ms,delivery_ms,pending_tiles,tiers\n";
    for(int next=-warmup,i=-warmup;i<samples;++i) {
        while(starts.size()<limit&&next<samples) {
            if(next>=0) {
                camera.eye[0]+=.15;
                view.setCamera(camera);
            }
            starts.push_back(Clock::now());
            if(!view.submit(snapshot))throw std::runtime_error("unexpected submission rejection");
            ++next;
        }
        auto frame=view.poll();
        while(!frame) {
            if(Clock::now()-starts.front()>std::chrono::minutes(5))
                throw std::runtime_error("GPU frame timed out");
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            frame=view.poll();
        }
        const auto now=Clock::now();
        const double elapsed=ms(now-starts.front()),spacing=ms(now-prior);
        prior=now;
        starts.pop_front();
        if(!frame->terrainError.empty())throw std::runtime_error(frame->terrainError);
        if(frame->serial!=++serial||frame->rgba.size()!=camera.width*camera.height*4)
            throw std::runtime_error("missing or reordered image");
        if(i<0)continue;
        const auto timing=view.adaptiveQuality(frame->serial).value();
        const auto passes=view.shading(frame->serial).value();
        if(!std::isfinite(timing.gpuMs)||timing.gpuMs<=0)
            throw std::runtime_error("GPU timestamps unavailable");
        gpu.push_back(timing.gpuMs);
        opaque.push_back(passes.gpuMs[0]+passes.gpuMs[1]);
        interval.push_back(spacing);
        delivery.push_back(elapsed);
        output<<i<<','<<gpu.back()<<','<<opaque.back()<<','<<spacing<<','<<elapsed<<','<<frame->pendingTiles<<',';
        for(auto tier:passes.tier)output<<int(tier);
        output<<'\n';
    }
    std::cerr<<"P95 ms GPU "<<percentile(gpu)<<" opaque "<<percentile(opaque)
             <<" interval "<<percentile(interval)<<" delivery "<<percentile(delivery)<<'\n';
    std::cerr<<"P99 ms GPU "<<percentile(gpu,99)<<" opaque "<<percentile(opaque,99)
             <<" interval "<<percentile(interval,99)<<" delivery "<<percentile(delivery,99)
             <<" intervals > 33.33 ms "<<std::count_if(interval.begin(),interval.end(),[](double v){return v>1000./30.;})
             <<'/'<<interval.size()<<'\n';
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
