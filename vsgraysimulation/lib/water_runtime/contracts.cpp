#include <source_location>
#include <string>
#include <vsgraysim/water_runtime/WaterRuntime.h>
#include <cmath>
#include <bit>
#include <vsgraysim/water_runtime/Propagation.h>
#include <algorithm>
#include <stdexcept>
using namespace vsgraysim;
void check(bool v,std::source_location at=std::source_location::current()) { if(!v)throw std::logic_error("water runtime contract failed at line "+std::to_string(at.line())); }
template<class Function> void reject(Function operation) {
    try { operation(); } catch(const std::invalid_argument&) { return; }
    throw std::logic_error("accepted invalid water input");
}
int main() {
    nature::Water p;
    auto ocean=water::evaluate(p,0,{});
    check(ocean.amplitudeScale(.1f)==1.f);
    p.body=nature::WaterBody::Lake;
    auto lake=water::evaluate(p,0,{});
    check(lake.amplitudeScale(.1f)<lake.amplitudeScale(3.f));
    p.body=nature::WaterBody::River;
    p.currentMps=water::XZ{2,-1};
    auto river=water::evaluate(p,1.e8,{});
    check(river.amplitudeScale(.1f)<lake.amplitudeScale(.1f));
    check(river.flow[0]==2&&river.flow[1]==-1&&river.flow==water::evaluate(p,1.e8,{}).flow);
    auto event=water::impact(p,{1,1},5,.65f,3,42);
    auto& w=event.wave;
    check(!water::sample(w,5,{})&&!water::sample(w,5+w.lifetimeSeconds,{}));
    auto a=water::sample(w,6,*p.currentMps),b=water::sample(w,7,*p.currentMps);
    check(a&&b&&a->center==water::XZ{3,0}&&a->amplitude>b->amplitude&&a->radius<b->radius);
    check(w.waveNumber>0&&event.bubbles.strength<=1);
    p.fetchM=25;
    const auto shortFetch=water::evaluate(p,0,{});
    p.fetchM=1000;
    check(water::evaluate(p,0,{}).amplitudeScale(1)>shortFetch.amplitudeScale(1));
    p.currentMps.reset();
    check(water::evaluate(p,0,{.5f,1.f}).flow[0]==.5f);
    p.currentMps=water::XZ{};
    check(water::evaluate(p,0,{.5f,1.f}).flow[0]==0);
    reject([&]{ water::impact(p,{NAN,0},0,1,1,1); });
    reject([&]{ water::impact(p,{0,0},0,1,-1,1); });
    reject([&]{ water::evaluate(p,INFINITY,{}); });
    p.currentMps=water::XZ{INFINITY,1};
    reject([&]{ water::evaluate(p,0,{}); });
    p.currentMps.reset();
    p.fetchM=NAN;
    reject([&]{ water::evaluate(p,0,{}); });

    water::SurfaceSimulation surface;
    water::SurfaceField field;
    constexpr auto n=water::SurfaceField::side;
    std::vector<float> depth(n*n);
    for(int i=0;i<n*n;i++)depth[i]=std::clamp((i%n-60)*.14f,0.f,5.f);
    surface.setBottom({},depth,0);
    std::array swell{water::Swell{.33f,.29f,-1,0,1.68,0}};
    surface.advance(field,1,0,swell,{}, {},1);
    check(field.counts[0]&&std::any_of(field.cells.begin(),field.cells.end(),[](auto c){return c>>16;}));
    // Submission follows the simulation clock, irrespective of render cadence.
    water::SurfaceClock clock{};
    clock.active=true;
    clock.seconds=1;
    auto spin=water::planSurface({},clock);
    check(spin.reset&&spin.steps==96&&std::abs(spin.dt*spin.steps-2.f)<1.e-6);
    auto paused=water::planSurface(clock,clock);
    check(!paused.reset&&!paused.steps);
    auto next=clock;
    next.seconds+=1./24.;
    auto step=water::planSurface(clock,next);
    check(!step.reset&&step.steps==2&&step.dt<=1.f/48.f);
    check(water::planSurface(next,clock).reset);
    next=clock;
    next.origin={16,-16};
    auto scroll=water::planSurface(clock,next);
    check(scroll.steps==1&&!scroll.reset&&scroll.dt==0&&scroll.offset[0]==32&&scroll.offset[1]==-32);
    next.origin[0]=96;
    check(water::planSurface(clock,next).reset);
    next=clock;
    ++next.bottomVersion;
    check(water::planSurface(clock,next).reset);
    next.active=false;
    check(water::planSurface(clock,next).steps==0);
    water::SurfaceField native;
    water::SurfaceSimulation chart;
    chart.setBottom({},depth,0);
    chart.advance(native,1,0,swell,{},{},1,water::SurfaceOutput::GpuInput);
    check(native.counts[0]==1&&!native.counts[3]);
    check(std::bit_cast<float>(native.cells[70])==depth[70]);
    chart.setBottom({},std::vector<float>(n*n,8.f),0);
    std::array ship{water::Hull{1,{40,80},{1,0},{8,0},40,6,1.5}};
    chart.advance(native,2,0,swell,ship,{},1,water::SurfaceOutput::GpuInput);
    check(native.counts[0]==2&&native.counts[1]==1);
    ship[0].center[0]=500;
    chart.advance(native,3,0,swell,ship,{},1,water::SurfaceOutput::GpuInput);
    check(!native.counts[0]);
    auto original=field.cells;
    surface.advance(field,1,0,swell,{}, {},1);
    check(field.cells==original);
    surface.advance(field,1.25,0,swell,{}, {},1);
    check(field.cells!=original);
    surface.advance(field,1,0,swell,{}, {},1);
    check(field.cells==original);
    std::array vessel{water::Hull{7,{0,0},{1,0},{10,0},40,6,1.5}};
    surface.advance(field,2,0,{},vessel,{},1);
    check(field.counts[1]==1&&field.counts[2]==0&&field.counts[3]==6);
    vessel[0].center[0]=5;
    surface.advance(field,2.5,0,{},vessel,{},1);
    check(field.counts[2]==1);
    auto path=field.trail;
    surface.advance(field,2.5,0,{},vessel,{},1);
    check(field.counts[2]==1&&path==field.trail);
    surface.advance(field,3,0,{},{},{0,1},1);
    check(field.counts[2]==1&&field.trail[0][1]==.5f);
    vessel[0].center[1]=500;
    surface.advance(field,3.1,0,{},vessel,{},1);
    check(field.counts[2]==1);
    surface.advance(field,29,0,{},{},{},1);
    check(!field.counts[2]);
    // A turn changes the new segment only. A dry bank and a zero-energy
    // source may not produce an independent standing border of foam.
    vessel[0].center={0,0};
    vessel[0].axis={1,0};
    vessel[0].velocity={10,0};
    surface.advance(field,0,0,{},vessel,{},1);
    vessel[0].center={5,0};
    surface.advance(field,.5,0,{},vessel,{},1);
    const auto segment=field.trail[0];
    vessel[0].axis={.98f,.199f};
    vessel[0].velocity={9.8f,1.99f};
    vessel[0].center={10,1};
    surface.advance(field,1,0,{},vessel,{},1);
    check(field.counts[2]==2&&field.trail[2]==segment&&field.trail[0][1]!=0);
    swell[0].amplitude=0;
    surface.advance(field,0,0,swell,{},{},1);
    check(!field.counts[3]&&std::all_of(field.cells.begin(),field.cells.end(),[](auto cell){return !cell;}));
    surface.setBottom({},std::vector<float>(n*n,8.f),0);
    surface.advance(field,1,0,swell,{},{},1);
    check(!field.counts[0]&&!field.counts[3]);
    reject([&]{ surface.advance(field,NAN,0,{}, {},{},1); });
    reject([&]{ surface.setBottom({}, {},0); });
}
