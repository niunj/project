#include <vsgraysim/world/WorldRuntime.h>
#include <thread>
#include <stdexcept>
#include <iostream>

// Isolated test binary. Only snapshot ownership, not the physics ABI, is
// needed to exercise the publication protocol.
namespace vsgraysim::earth { struct VoxelSceneSnapshot {unsigned tick;}; }
using namespace vsgraysim;
static void check(bool ok){if(!ok)throw std::runtime_error("world publication invariant");}
int main() try {
    world::WorldRuntime runtime;
    auto make=[](unsigned tick){
        return std::make_shared<const earth::VoxelSceneSnapshot>(earth::VoxelSceneSnapshot{tick});
    };
    check(!runtime.read()&&runtime.paused());
    auto first=make(0);
    runtime.publish(first,0,0,0);
    const auto pinned=runtime.read();
    check(!runtime.refresh(make(0),1));
    check(!runtime.refresh(first,0));
    check(runtime.refresh(first,1));
    const auto updated=runtime.read();
    check(updated->serial==pinned->serial+1&&updated->frame==pinned->frame);
    check(pinned->equipment==0&&updated->equipment==1);
    runtime.setPaused(false);
    std::thread producer([&] {
        for(unsigned i=1;i<=256;++i)runtime.publish(make(i),i,i,i);
        runtime.setPaused(true);
    });
    bool consistent=true;
    do {
        auto p=runtime.read();
        const auto t=p->frame->scene->tick;
        consistent&=p->frame->platforms==t&&p->frame->presentation==t&&(!t||p->equipment==t);
    } while(!runtime.paused());
    producer.join();
    check(consistent&&runtime.read()->frame->scene->tick==256&&!runtime.refresh(first,2));
    check(pinned->frame->scene==first);
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
