#include <vsgraysim/engine/Engine.h>
#include <iostream>
#include <algorithm>
#include <stdexcept>
#include <cmath>
#include <chrono>
#include <thread>

using namespace vsgraysim::sdk;
void require(bool ok,const char* reason) {
    if(!ok)throw std::runtime_error(reason);
}
int main(int argc,char** argv) try {
    if(argc<2)throw std::invalid_argument("expected an Earth topic");
    World live;
    Version end{};
    {
        Simulation run(argv[1]);
        run.bind(live);
        const auto base=live.version();
        const auto frozen=live.pin();
        const auto initial=frozen.business().value();
        require(live.paused()&&initial.version.tick==base.tick,"initial world");
        bool rejected=false;
        try {live.advance(.02);}catch(const std::logic_error&){rejected=true;}
        require(rejected,"observer advanced the simulation");
        require(run.step(),"simulation step");
        const auto next=live.business().value();
        require(next.version.tick==base.tick+1&&next.serial>initial.serial&&
                live.paused()&&frozen.version().tick==base.tick,"publication identity");
        if(argc>2) {
            Camera c;
            c.width=480;
            c.height=270;
            c.eye={-147.5,85,64.5};
            c.target={-228,49.713478565216064,281};
            c.verticalFovDegrees=52;
            Viewport left,right;
            left.setCamera(c);
            right.setCamera(c);
            left.prewarmDevice();
            left.prewarmDevice(); // idempotent during background compilation
            left.prepareDevice();
            right.prepareDevice();
            const auto a=left.render(frozen);
            const auto published=left.business(a.serial);
            require(published&&published->serial==initial.serial&&a.version.tick==initial.version.tick,
                    "camera read a later tick");
            require(run.step(true)&&!live.paused(),"continuous simulation");
            // Pin imagery and atmospheric inputs too. Each peer still runs
            // its own Vulkan passes, temporal history, readback and picking.
            auto captured=a;
            uint32_t skyHits=0,waveHits=0,opticsHits=0,shadowHits=0,sharedProbes=0,sharedPages=0;
            for(unsigned attempt=0;attempt<32;++attempt){
                const auto match=right.renderFrom(left,captured.serial);
                const auto products=right.computedResources(match.serial).value();
                require(captured.version.tick==match.version.tick&&right.business(match.serial)->serial==initial.serial,
                    "paired viewport lost business snapshot");
                if(captured.rgba!=match.rgba) {
                    require(captured.rgba.size()==match.rgba.size(),"paired viewport sizes diverged");
                    size_t pixels=0;
                    int peak=0;
                    for(size_t i=0;i<captured.rgba.size();i+=4) {
                        int delta=0;
                        for(size_t channel=i;channel<i+4;++channel)
                            delta=std::max(delta,std::abs(int(captured.rgba[channel])-int(match.rgba[channel])));
                        if(delta)++pixels;
                        peak=std::max(peak,delta);
                    }
                    std::cerr<<"paired frame "<<attempt<<" pending "<<captured.pendingTiles
                             <<" changed pixels "<<pixels<<" peak channel delta "<<peak<<'\n';
                    throw std::runtime_error("paired viewport pixels diverged");
                }
                skyHits+=products.sky==ProductUse::Reused;
                waveHits+=products.spectrum==ProductUse::Reused;
                opticsHits+=products.optics==ProductUse::Reused;
                shadowHits+=products.cloudShadow==ProductUse::Reused;
                sharedProbes+=products.sharedSolidProbes;
                sharedPages+=products.sharedShadowPages;
                if(products.budgetBytes>=(8ull<<20)){
                    require(products.optics==ProductUse::Reused&&!products.opticalUploadBytes,
                        "paired viewport re-uploaded optical tables");
                    require(products.sky!=ProductUse::Generated&&products.spectrum!=ProductUse::Generated,
                        "second view recomputed a device product");
                }
                if(!captured.pendingTiles||attempt==31){
                    std::cout<<"paired display identical, frames="<<attempt+1
                             <<" pending="<<captured.pendingTiles<<" sky hits="<<skyHits
                             <<" spectrum hits="<<waveHits<<" optics hits="<<opticsHits
                             <<" shadow hits="<<shadowHits<<" shared probes="<<sharedProbes
                             <<" shared shadow pages="<<sharedPages<<" resident="<<products.residentBytes<<'\n';
                    break;
                }
                captured=left.render(frozen);
            }
            const auto b=right.render(frozen);
            require(b.version.tick==a.version.tick&&right.business(b.serial)->serial==published->serial,
                    "pinned cameras diverged");
            // Two independently preparing sessions share the same terrain cache.
            // Queue opposite publication orders, then advance before collecting.
            const auto pinned=live.pin();
            require(left.submit(frozen)&&right.submit(pinned)&&left.submit(pinned)&&right.submit(frozen),
                    "two-view slots were not independent");
            auto receive=[](Viewport& v) {
                const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
                while(std::chrono::steady_clock::now()<deadline) {
                    if(auto f=v.poll())return f->version.tick;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                throw std::runtime_error("two-view preparation stalled");
            };
            run.pause(true);
            require(receive(right)==pinned.version().tick&&receive(left)==base.tick&&
                    receive(left)==pinned.version().tick&&receive(right)==base.tick,
                    "concurrent preparation returned the wrong scene version");
            auto latest=left.render(live);
            bool stale=false;
            try {right.renderFrom(left,captured.serial);}catch(const std::invalid_argument&){stale=true;}
            require(stale,"stale prepared snapshot accepted");
            require(!left.computedResources(a.serial)&&!left.business(a.serial)&&left.business(latest.serial)->version.tick==live.version().tick,
                    "stale delivery");
        }
        end=live.version();
        std::cout<<"world ticks "<<base.tick<<" -> "<<end.tick<<", simulation time "<<end.seconds<<'\n';
    }
    require(live.paused()&&live.version().tick==end.tick,"observer lost final frame on shutdown");
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
