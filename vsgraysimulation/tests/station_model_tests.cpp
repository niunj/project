#include <vsgraysim/model_packages/stations/RangeTrack.h>
#include <vsgraysim/model_packages/stations/VehicleDrive.h>
#include <simcore/SensorRuntime.h>
#include <iostream>

using namespace vsgraysim;
using namespace vsgraysim::stations;

static void check(bool ok,const char* error) {
    if(!ok)throw std::runtime_error(error);
}
int main(){
    const auto& x8=*driveModel("skywalker-x8");
    const auto& cg=*driveModel("cg57");
    check(!driveModel("unknown") && driveModel("surface-vessel")!=&cg,"unregistered model or alias");
    Body wing{{0,0,-16},{1,0,0,0}};
    Json state=Json::object();
    auto stick=settings(x8.fields(),{{"throttle_pct",65},{"roll_deg",1}});
    for(int i=0;i<200;i++)x8.advance(wing,state,stick,.005,{});
    check(state["left_deg"]==-1 && state["right_deg"]==1,"elevon mix");
    check(state["motor_rpm"]>0 && state["motor_rpm"]<5850,"motor time response");
    check(std::abs(glm::length(wing.orientation)-1)<1e-10 && spatial::finiteBodyVector(wing.velocity),"flight integration");
    auto copy=wing;
    auto saved=Json::parse(state.dump());
    x8.advance(wing,state,stick,.005,{});
    x8.advance(copy,saved,stick,.005,{});
    check(state==saved&&wing.velocity==copy.velocity&&wing.orientation==copy.orientation,"resume discontinuity");
    Body ship{{0,0,-8},{1,0,0,0}};
    Json helm=Json::object();
    auto order=settings(cg.fields(),{{"telegraph","stop"},{"rudder_deg",-20}});
    for(int i=0;i<200;i++)cg.advance(ship,helm,order,.005,{});
    check(helm["shaft_rpm"]>0 && helm["shaft_rpm"]<100 && helm["turn_dps"]<0,"steering lag");
    check(std::abs(helm.at("rudder_deg").get<double>()+2.5)<1e-6,"steering gear limit");
    check(helm["sway_mps"]>0,"rudder failed to create drift");
    auto other=ship;
    auto oldHelm=Json::parse(helm.dump());
    cg.advance(ship,helm,order,.02,{});
    cg.advance(other,oldHelm,order,.02,{});
    check(helm==oldHelm && ship.velocity==other.velocity,"bridge restore");
    Body base{{0,0,-16},{1,0,0,0}},high=base,headwind=base,substeps=base;
    Json low=Json::object(),thin=low,wind=low,split=low;
    x8.advance(base,low,stick,.02,{});
    x8.advance(high,thin,stick,.02,{{},3000});
    x8.advance(headwind,wind,stick,.02,{{0,0,4},0});
    for(int i=0;i<4;i++)x8.advance(substeps,split,stick,.005,{});
    check(wind["airspeed_mps"]>low["airspeed_mps"] && thin["dynamic_pressure_pa"]<low["dynamic_pressure_pa"],"air data");
    check(std::abs(low.at("airspeed_mps").get<double>()-glm::length(base.velocity))<1.e-10,"stale airspeed");
    check(glm::length(substeps.velocity-base.velocity)<1.e-9,"integration cadence");
    auto reverse=settings(cg.fields(),{{"telegraph","astern"},{"rudder_deg",10}});
    Body astern{{0,0,0},{1,0,0,0}};
    Json reverseState=Json::object();
    for(int i=0;i<300;i++)cg.advance(astern,reverseState,reverse,.02,{});
    check(astern.velocity.z>0 && reverseState["turn_dps"]<0,"astern direction");
    bool rejected=false;
    try{settings(x8.fields(),order);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"wrong model accepted");

    simcore::SensorRuntime clock;
    simcore::SensorRuntime::Cadence camera;
    camera.sensor_id=8;camera.timeline=simcore::PeriodicTimeline::fromHz(25);
    clock.add(camera);
    clock.advanceTo(simcore::fromSeconds(.04));
    clock.setExposure(8,simcore::fromSeconds(.006));
    auto events=clock.advanceTo(simcore::fromSeconds(.08));
    check(events.size()==1&&events[0].frame_id==1&&events[0].start==simcore::fromSeconds(.074),"retune reset clock");

    RangeTrack track;
    track.pulse=model_packages::PreviewWaveform::chirp(32,.7);
    RadarFrame frame;
    frame.resize(128,8);frame.stage=0;frame.sample_rate_hz=15e6;frame.range_min=0;frame.range_max=1000;
    frame.receiver=RadarFrame::Receiver{0,.1};
    for(unsigned i=0;i<3;i++){
        frame.frame_id=i;
        std::fill(frame.rd_map.begin(),frame.rd_map.end(),std::complex<float>{});
        for(unsigned p=0;p<8;p++)track.pulse.add(frame.rd_map.data()+p*128+22+i,32,{1,0});
        track.observe(frame);
        check(track.report.contains("slant_range_m")==bool(i==2),"range gate confirmation");
    }
    check(track.report.at("slant_range_m")==frame.rangeAtBin(24),"wrong echo delay");
    frame.frame_id+=2;
    track.observe(frame);
    check(track.report.at("state")=="candidate"&&!track.report.contains("slant_range_m"),"frame gap");
    std::fill(frame.rd_map.begin(),frame.rd_map.end(),std::complex<float>{});
    ++frame.frame_id;
    track.observe(frame);
    check(track.report.at("state")=="no_return"&&!track.report.contains("slant_range_m"),"stale range");
    std::cout<<"Vehicle, receiver cadence, range gate and loss checks passed\n";
}
