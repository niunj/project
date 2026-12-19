#include <vsgraysim/engine/Engine.h>
#include <iostream>
#include <stdexcept>
#include <cmath>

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
            const auto a=left.render(frozen);
            const auto published=left.business(a.serial);
            require(published&&published->serial==initial.serial&&a.version.tick==initial.version.tick,
                    "camera read a later tick");
            require(run.step(true)&&!live.paused(),"continuous simulation");
            const auto b=right.render(frozen);
            require(b.version.tick==a.version.tick&&right.business(b.serial)->serial==published->serial,
                    "pinned cameras diverged");
            run.pause(true);
            auto latest=left.render(live);
            require(!left.business(a.serial)&&left.business(latest.serial)->version.tick==live.version().tick,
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
