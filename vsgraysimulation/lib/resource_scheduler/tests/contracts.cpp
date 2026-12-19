#include <vsgraysim/scheduling/ResourceScheduler.h>
#include <stdexcept>
#include <unistd.h>
using namespace vsgraysim::scheduling;
void check(bool value){if(!value)throw std::runtime_error("scheduler invariant");}
int main(){
    ResourceScheduler pool(Limits{{6,4000,2800}});
    auto world=pool.request(Role::World,{2,1000,100});
    check(world&&!pool.request(Role::World,{1,500,100}));
    world->loading=false;
    auto second=pool.request(Role::World,{1,500,100});
    check(bool(second));
    second.reset();
    auto a=pool.request(Role::Render,{2,1500,1200});
    check(a&&!pool.request(Role::Render,{2,1501,1000}));
    check(!pool.request(Role::Render,{2,1500,1501}));
    check(!pool.request(Role::Render,{3,1000,100}));
    auto b=pool.request(Role::Measurement,{2,1500,1200});
    check(b&&pool.reserved().cpu==6);
    const auto now=Clock::now();
    a->observeFrame(20,now);b->observeFrame(40,now);
    Pressure p;
    p.gpuBusy=99;
    pool.balance(p,now);
    check(a->frameMs<b->frameMs);
    p.deviceMiB=8192;p.freeGpuMiB=200;
    pool.balance(p,now);
    check(a->frameMs==125);
    b.reset();
    check(!pool.request(Role::Render,{2,100,1000}));
    a->pid=getpid();pool.sample();
    check(a->usage.rss>0);
    world.reset();a.reset();
    check(pool.reserved().cpu==0);
}
