#include "State.h"
#include <cmath>
#include <vsgraysim/engine/Simulation.h>
#include <vsgraysim/engine/Equipment.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <vsgraysim/engine/Runtime.h>

namespace vsgraysim::sdk {
struct Simulation::State {
    std::unique_ptr<engine::IRunService> run;
    std::shared_ptr<const Environment> environment;
};
Simulation::Simulation(const std::string& topic,std::string_view options):state_(std::make_unique<State>()) {
    configureSurveyData();
    auto project=engine::projects().open(topic);
    const auto& doc=project.document;
    const auto empty=engine::Json::object();
    state_->environment=std::make_shared<const Environment>(project.mapPath,doc.value("sky",empty),
        doc.value("clouds",empty),doc.value("earth",empty).value("ocean",empty));
    state_->run=engine::createRun(std::move(project),engine::Json::parse(options));
}
Simulation::~Simulation()=default;
std::string Simulation::inspect(const std::string& path){
    configureSurveyData();
    return engine::projects().inspect(path).dump();
}
std::string Simulation::publish(const std::string& path,std::string_view topic) {
    configureSurveyData();
    return engine::projects().publish(path,engine::Json::parse(topic)).dump();
}
bool Simulation::step(bool keepRunning){return state_->run->tick(keepRunning);}
void Simulation::pause(bool p){state_->run->setPaused(p);}
bool Simulation::pollMeasurements(){return state_->run->pollMeasurements();}
std::string Simulation::diagnostics() const {return state_->run->diagnostics().dump();}
void Simulation::bind(World& world) const {
    const auto feed=state_->run->worldRuntime();
    if(!feed->read())throw std::logic_error("no simulation snapshot");
    if(world.state_->session->snapshot()||world.state_->pinned)
        throw std::logic_error("use a separate observer world");
    if(world.state_->stream!=feed) {
        world.state_->views=std::make_shared<WorldViews>();
        world.state_->views->environment=state_->environment;
        world.state_->impacts.clear();
        world.state_->stream=feed;
    }
}
void Simulation::setCourse(std::uint32_t platform,double headingDegrees,double speedMps) {
    if(!std::isfinite(headingDegrees)||!std::isfinite(speedMps))
        throw std::invalid_argument("non-finite platform command");
    state_->run->setPrescribedCourse(platform,headingDegrees,speedMps);
}
std::vector<Device> Simulation::devices() const {
    std::vector<Device> out;
    for(auto& info:engine::equipment().discover())
        out.push_back({info.equipment_id,info.platform_id,info.name,info.model_id,info.powered});
    return out;
}
struct Subscription::State {std::unique_ptr<engine::IEquipmentBinding> binding;};
Subscription::Subscription(std::uint32_t id):state_(std::make_unique<State>()) {
    for(auto& info:engine::equipment().discover())if(info.equipment_id==id) {
        state_->binding=engine::equipment().subscribe(id,info.type);
        return;
    }
    throw std::invalid_argument("unknown equipment ID");
}
Subscription::~Subscription()=default;
std::uint64_t Subscription::power(bool on){return state_->binding->requestPower(on);}
std::optional<Signal> Subscription::latest(std::optional<std::uint64_t> revision) const {
    auto m=state_->binding->latest(revision);
    if(m.surfaceMismatch)return {};
    auto signal=[](Signal::Type type,const auto& frame,unsigned w,unsigned h){
        return Signal{type,frame.frame_id,frame.surface_revision,frame.sim_time,w,h,{},{}};
    };
    if(auto p=m.vis) {
        auto out=signal(Signal::Type::Visible,*p,p->width,p->height);
        out.values=p->intensity;
        return out;
    }
    if(auto p=m.ir) {
        auto out=signal(Signal::Type::Infrared,*p,p->width,p->height);
        out.values=p->radiance;
        return out;
    }
    if(auto p=m.radar) {
        if(p->rd_map.empty()&&m.gpu.device_ptr) {
            auto host=std::make_shared<RadarFrame>();
            if(!SimDataBroker::instance().latestRadar(p->sensor_id,host.get())||host->frame_id!=p->frame_id||
               host->surface_revision!=p->surface_revision)return {};
            p=std::move(host);
        }
        auto out=signal(Signal::Type::Radar,*p,p->range_bins,p->doppler_bins);
        out.iq=p->rd_map;
        return out;
    }
    if(auto p=m.sar) {
        auto out=signal(Signal::Type::Sar,*p,p->range_samples,p->azimuth_samples);
        out.iq=p->echo_data;
        return out;
    }
    if(auto p=m.sonar) {
        auto out=signal(Signal::Type::Sonar,*p,2,1);
        out.values={float(p->clearance_m),float(p->water_depth_m)};
        return out;
    }
    return {};
}
}
