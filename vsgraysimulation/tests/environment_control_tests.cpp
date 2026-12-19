#include <vsgraysim/environment/EnvironmentDocument.h>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace vsgraysim::environment;
namespace {
int checks=0;
void require(bool condition,const char* message) {
    ++checks;if(!condition)throw std::runtime_error(message);
}
struct DocumentHost {
    Json document={{"format","voxel-scene-v1"},{"fixed_step_seconds",.02},
        {"objects",Json::array({{{"id","unchanged"},{"material",{{"temperature_k",310}}}}})},
        {"ocean",{{"wave_height_m",.38},{"cell_size_m",.5},{"half_extent_m",8500.}}}};
    uint64_t revision=9,tick=60;bool paused=true,reject=false,failAfterCommit=false;
    std::string instance="instance-A";int commits=0;
    Snapshot read() const {auto s=readDocument(document,"kaikoura",instance,revision,tick);s.paused=paused;return s;}
    Host host() {return {[this]{return read();},[this](const Json& commands,uint64_t rev,uint64_t at){
        if(reject||!paused||revision!=rev||tick!=at)throw std::runtime_error("host refused transaction");
        auto next=editDocument(document,commands);document=std::move(next);++revision;++commits;
        if(failAfterCommit)throw std::runtime_error("lost acknowledgment");return read();
    }};}
    Json request(Json patch,const std::string& id) const {
        return {{"schema","vsgraysim.environment.command"},{"version",1},{"operation","apply"},
            {"scene_id","kaikoura"},{"instance_id",instance},{"request_id",id},
            {"expected_revision",std::to_string(revision)},{"patch",std::move(patch)}};
    }
};
void rejection(const Json& reply,const char* code) {
    require(reply.at("status")=="rejected","expected rejection");
    require(reply.at("error").at("code")==code,"unexpected rejection reason");
}
}

int main(int argc,char** argv) {
    try {
        DocumentHost h;
        if(argc>1) {std::ifstream input(argv[1]);if(!input)throw std::runtime_error("Kaikoura sample missing");input>>h.document;}
        const auto originalObjects=h.document.at("objects");const auto originalOcean=h.document.at("ocean");
        Controller controller(h.host());
        auto request=h.request({{"utc_origin",{{"year",2028},{"month",2},{"day",29},{"hours_utc",23.999},{"time_scale",60}}},
            {"weather",{{"enabled",true},{"initial",{{"preset","light_rain"}}},
                        {"transitions",Json::array({{{"at_seconds",10.},{"duration_seconds",20.},{"state",{{"preset","heavy_rain"}}}}})}}},
            {"sea_state",{{"beaufort_force",6},{"wind_azimuth_deg",110.}}}},"qt-request");
        auto reply=controller.handle(request);
        const Json wireFixture={{"request",request},{"reply",reply}};
        require(reply.at("status")=="applied","Qt request did not apply");
        require(h.commits==1&&h.revision==10,"transaction must publish once");
        require(h.document.at("objects")==originalObjects,"unrelated target/terrain data changed");
        require(h.document.at("fixed_step_seconds")==.02,"physics timestep changed");
        require(h.document.at("ocean").at("half_extent_m")==originalOcean.at("half_extent_m"),"ocean geometry changed");
        require(h.document.at("weather").at("initial").at("wind_speed_mps")==vsgraysim::earth::seaWindPreset(6).windSpeed,"sea wind did not synchronize initial weather");
        require(h.document.at("weather").at("transitions").size()==1,"weather timeline lost");
        require(reply.at("state").at("revision")=="10","revision must be encoded as string");
        require(reply.at("state").at("tick")=="60","tick changed during edit");

        // Serialized browser/IPC retries use exactly the same payload and ID.
        const auto wire=Json::parse(request.dump());const auto replay=controller.handle(wire);
        require(replay.at("replayed")==true&&h.commits==1,"retry committed twice");
        auto reused=wire;reused["patch"]["utc_origin"]["hours_utc"]=12;
        rejection(controller.handle(reused),"request_id_conflict");
        auto stale=wire;stale["request_id"]="stale-client";
        rejection(controller.handle(stale),"revision_conflict");

        auto read=h.request(Json::object(),"browser-read");read["operation"]="read";read.erase("patch");read.erase("expected_revision");
        const auto state1=controller.handle(Json::parse(read.dump()));const auto state2=controller.handle(read);
        require(state1.at("state")==state2.at("state"),"paused queries advanced environment");
        ++h.tick;
        const auto stepped=controller.handle(read);
        require(stepped.at("state").at("tick")=="61","authoritative single step not reflected");
        require(stepped.at("state").at("scene_seconds").get<double>()>state1.at("state").at("scene_seconds").get<double>(),"scene time not advanced by owner");
        const auto weather=vsgraysim::earth::SceneWeather::load(h.document.at("weather"));
        require(stepped.at("state").at("sampled_weather").at("state")==vsgraysim::earth::SceneWeather::encodeState(weather.sample(double(h.tick)*.02)),"weather algorithm changed");

        // Actual vscene JSON roundtrip, retaining the Kaikoura document's data.
        std::stringstream saved;saved<<h.document.dump();Json reopened;saved>>reopened;
        require(reopened==h.document,"scene serialization lost fields");
        require(describe(readDocument(reopened,"kaikoura",h.instance,h.revision,h.tick))==describe(h.read()),"reopened state differs");
        Controller reconnect(h.host());rejection(reconnect.handle(wire),"revision_conflict");
        h.instance="instance-B";rejection(controller.handle(read),"wrong_instance");h.instance="instance-A";

        const auto before=h.document;const int commits=h.commits;
        h.paused=false;rejection(controller.handle(h.request({{"weather",{{"initial",{{"preset","clear"}}}}}},"running")),"pause_required");h.paused=true;
        rejection(controller.handle(h.request({{"utc_origin",{{"year",2027},{"month",2},{"day",29}}}},"bad-date")),"invalid_request");
        rejection(controller.handle(h.request({{"ocean",{{"cell_size_m",.1}}}},"precision")),"unsupported_field");
        rejection(controller.handle(h.request({{"sun_direction",{0,1,0}}},"sun")),"unsupported_field");
        rejection(controller.handle(h.request({{"ocean",{{"wave_height_m",99}}}},"bad-wave")),"invalid_request");
        auto numeric=h.request({{"utc_origin",{{"hours_utc",2}}}},"numeric-revision");numeric["expected_revision"]=h.revision;
        rejection(controller.handle(numeric),"invalid_request");
        auto boolean=numeric;boolean["version"]=true;rejection(controller.handle(boolean),"unsupported_version");
        h.reject=true;rejection(controller.handle(h.request({{"utc_origin",{{"hours_utc",2}}}},"host-error")),"backend_rejected");h.reject=false;
        require(h.document==before&&h.commits==commits,"rejected edit mutated scene");

        h.revision=9007199254740993ULL;
        const auto big=controller.handle(h.request({{"utc_origin",{{"hours_utc",2}}}},"large-revision"));
        require(big.at("state").at("revision")=="9007199254740994","uint64 lost precision");
        h.failAfterCommit=true;
        const auto uncertain=controller.handle(h.request({{"utc_origin",{{"hours_utc",3}}}},"uncertain"));
        require(uncertain.at("status")=="indeterminate","post-commit exception falsely claims rejection");
        require(h.document.at("utc_origin").at("hours_utc")==3,"uncertain commit not tested");

        auto dry=h.read();dry.ocean=nullptr;
        bool noOcean=false;try {prepare(dry,{{"sea_state",{{"beaufort_force",2},{"wind_azimuth_deg",90}}}});}catch(const Error& e){noOcean=e.code=="ocean_unavailable";}
        require(noOcean,"created ocean implicitly");
        if(argc>2) {std::ofstream output(argv[2]);output<<wireFixture.dump(2);if(!output)throw std::runtime_error("Cannot write wire fixture");}
        std::cout<<"PASS: "<<checks<<" environment contract assertions; Kaikoura document preserved\n";
        return 0;
    } catch(const std::exception& e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
