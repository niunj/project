#include <vsgraysim/broker/VoxelEquipmentSource.h>
#include <vsgraysim/broker/BrokerNet.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <vsgraysim/kernel/TimingBus.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cmath>
#include <set>
#include <limits>
#include <unistd.h>
using namespace vsgraysim;using json=nlohmann::json;namespace fs=std::filesystem;
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
struct Result {json checkpoint;VisFrame image;RadarFrame radar;IrFrame thermal;std::vector<uint64_t> counts;};
int main()try{
    std::string root="/tmp/vsg_gpu_pool_test_XXXXXX";require(::mkdtemp(root.data()),"cannot create test directory");
    auto devices=json::parse(std::ifstream("config/equipment/taipei-multispectral.vequipment.json"));devices["equipment"]=json::array({devices["equipment"][0],devices["equipment"][3],devices["equipment"][1]});
    for(auto& device:devices["equipment"]){device["width"]=9;device["height"]=7;device["aperture"]={{"position_m",{0,8,0}},{"look_at_m",{0,0,0}},{"up",{0,0,-1}}};}
    devices["equipment"][1]["radar"]["range_min_m"]=0;devices["equipment"][1]["radar"]["range_max_m"]=100;devices["platforms"][0]["object"]="target";
    const auto source=json::parse(R"({"format":"voxel-scene-v1","fixed_step_seconds":0.02,"geo_anchor":{"lat":25.078,"lon":121.772,"alt":0},"objects":[{"id":"target","source":{"type":"box","dimensions":[4,1,4],"origin_m":[-2,0,-2],"cell_size_m":1},"physics":{"motion":"prescribed"},"material":{"temperature_k":310,"color_rgba":[1,1,1,1]}}]})");
    const auto sourceFile=fs::path(root)/"scene.json",topic=fs::path(root)/"test.vtopic.json";std::ofstream(sourceFile)<<source;
    auto authored=earth::VoxelScene::load(source);authored->schedule({{"kind","damage"},{"tick",6},{"object","target"},{"point_m",{0,.5,0}},{"radius_m",.8},{"energy_j",1e9}});
    std::ofstream(topic)<<json{{"format","earth-scene-topic-v1"},{"scene",sourceFile.string()},{"earth_map",fs::absolute("config/earth/default.map.json").string()},{"clouds",{{"cover",0}}},{"equipment",devices},{"checkpoint",authored->checkpoint()}};
    BrokerNet::Config transport;transport.enabled=false;BrokerNet::instance().startSimRole(transport);
    bool six=false;
    auto run=[&](unsigned process){if(process)::unsetenv("VSGRAYSIM_GPU_SERIAL_REFERENCE");else ::setenv("VSGRAYSIM_GPU_SERIAL_REFERENCE","1",1);auto src=std::make_shared<VoxelEquipmentSource>(VoxelSceneProject::open(topic));json options=json::object();if(process)options={{"measurement_worker",VSGRAYSIM_MEASUREMENT_WORKER_PATH},{"measurement_slots",process},{"measurement_generation","test-world-1"},{"measurement_queue_capacity",4},{"incremental_geometry_publication",true}};
        require(src->initialize(options),"source init failed");TimingBus bus;bus.configureFixedStep(.02);bus.registerSubsystem(src);require(bus.initialize(),"bus init failed");bus.start();
        if(process){src->idleMeasurements();require(src->diagnostics().at("gpu_pool").at("pid")==0,"GPU process started without a data lease");}
        require(SimDataBroker::instance().subscribe(7101),"cannot enable test camera");
        require(SimDataBroker::instance().subscribe(7102),"cannot enable thermal camera");
        if(six)for(auto id:{7103,7105,7106})require(SimDataBroker::instance().subscribe(id),"extra lease failed");
        for(int n=0;n<16;++n){
            // The radar first subscribes after the cut and must get the new
            // geometry on its original cadence even without a staged graph.
            if(n==8&&process>1) {
                src->flushMeasurements();src->idleMeasurements();
                const auto pool=src->diagnostics().at("gpu_pool");
                for(const auto& lane:pool.at("workers"))
                    if(lane.at("equipment_ids")==json::array({7104}))require(lane.at("pid")==0,"unleased radar consumed a process");
            }
            if(n==8)require(SimDataBroker::instance().subscribe(7104),"cannot enable deferred radar");
            require(bus.tick(),"fixed-step failure");if(!src->isHealthy())throw std::runtime_error(src->diagnostics().dump());
        }
        if(process){
            src->flushMeasurements();
            src->idleMeasurements();
            const auto gpu=src->diagnostics().at("gpu_pool");
            require(gpu.at("pid").get<int>()>0&&gpu.at("pid")!=::getpid(),"measurement did not execute in a separate process");
            require(gpu.at("high_watermark").get<int>()>1&&gpu.at("high_watermark").get<int>()<=4,
                    "measurement queue did not overlap or exceeded its bound");
            std::cout<<"GPU truth ticks="<<gpu.at("jobs")<<" RPCs="<<gpu.at("rpc_batches")<<'\n';
            require(gpu.at("staged_ticks")==0&&gpu.at("rpc_batches")<gpu.at("jobs"),"no truth coalescing or incomplete flush");
            std::set<int> pids;
            std::set<uint32_t> ids;
            for(const auto& lane:gpu.at("workers")){
                std::cout<<"worker "<<lane.at("pid")<<" streams "<<lane.at("equipment_ids")
                         <<" steps "<<lane.at("jobs")<<" tick "<<lane.at("completed_tick")<<'\n';
                require(lane.at("generation")=="test-world-1"&&lane.at("completed_tick")==16&&
                    lane.at("pending")==0&&lane.at("pid").get<int>()>0&&pids.insert(lane.at("pid").get<int>()).second,
                    "workers did not drain on a shared world boundary");
                for(const auto& id:lane.at("equipment_ids"))require(ids.insert(id.get<uint32_t>()).second,"duplicate stream");
            }
            const std::set<uint32_t> expected=six?std::set<uint32_t>{7101,7102,7103,7104,7105,7106}:std::set<uint32_t>{7101,7102,7104};
            require(ids==expected&&pids.size()==process,"incomplete assignment");
            require(gpu.at("pending")==0&&gpu.at("completed_tick")==16&&gpu.at("jobs")== (process==1?16:40),
                    "ordered drain skipped or retained a truth sample");
        }
        Result out;
        for(auto id:{7101,7102,7104})out.counts.push_back(SimDataBroker::instance().channelStats(id).published_frames);
        if(six) {
            auto& broker=SimDataBroker::instance();
            VisFrame vis;IrFrame ir;RadarFrame radar;
            require(broker.latestIr(7103,&ir)&&broker.latestVis(7105,&vis)&&broker.latestRadar(7106,&radar),"missing secondary channel");
            require(ir.sensor_id==7103&&vis.sensor_id==7105&&radar.sensor_id==7106&&
                ir.surface_revision==src->snapshot()->contentRevision&&ir.surface_revision==vis.surface_revision&&
                vis.surface_revision==radar.surface_revision,"crossed stream or geometry");
            for(auto id:{7103,7105,7106})out.counts.push_back(broker.channelStats(id).published_frames);
        }
        require(SimDataBroker::instance().latestIr(7102,&out.thermal)&&out.thermal.radiance.size()==63,"missing thermal measurement");
        require(SimDataBroker::instance().latestVis(7101,&out.image)&&SimDataBroker::instance().latestRadar(7104,&out.radar),"missing actual GPU products");const auto checkpoint=fs::path(root)/(process?"remote.json":"reference.json");src->saveRecovery(checkpoint.string());std::ifstream(checkpoint)>>out.checkpoint;
        require(out.checkpoint.at("content_revision").get<uint64_t>()>1,"damage did not change topology");require(src->diagnostics().at("rejected_windows").get<uint64_t>()>0,"CPI crossing topology was not rejected");bus.stop();return out;};
    const auto reference=run(0),repeat=run(0),single=run(1),remote=run(3);
    require(single.counts==remote.counts&&remote.counts==reference.counts,"frame count changed after partition");
    require(reference.thermal.frame_id==remote.thermal.frame_id&&single.thermal.radiance==remote.thermal.radiance&&
        reference.thermal.radiance==remote.thermal.radiance&&reference.thermal.surface_revision==remote.thermal.surface_revision,
        "thermal frame changed across workers");
    require(reference.checkpoint==remote.checkpoint,"process boundary changed authoritative physics or pending events");
    require(reference.image.frame_id==remote.image.frame_id&&reference.image.surface_revision==remote.image.surface_revision&&reference.image.intensity==remote.image.intensity,"process boundary changed the VIS payload/version");
    require(reference.checkpoint==repeat.checkpoint,"reference physics is not deterministic");
    require(reference.radar.frame_id==remote.radar.frame_id&&reference.radar.surface_revision==remote.radar.surface_revision&&reference.radar.rd_map.size()==remote.radar.rd_map.size()&&reference.radar.sample_rate_hz==remote.radar.sample_rate_hz&&reference.radar.prf==remote.radar.prf,"process boundary changed RD identity, geometry or axes");
    double peak=0,error=0,self=0,norm=0,squared=0;for(size_t n=0;n<reference.radar.rd_map.size();++n){const auto a=std::complex<double>(reference.radar.rd_map[n]),b=std::complex<double>(remote.radar.rd_map[n]),c=std::complex<double>(repeat.radar.rd_map[n]);peak=std::max(peak,std::abs(a));error=std::max(error,std::abs(a-b));self=std::max(self,std::abs(a-c));norm+=std::norm(a);squared+=std::norm(a-b);}
    // Existing radar_csr/echo shaders reorder a bucket with atomics and sum in
    // float32. Independent GPU executions can differ in their final bits. This
    // bound covers the fixture's 63 scatterers and FFT reduction; physics and
    // the actual transported product remain exact (separate SHA tests).
    const double relativeLimit=128*std::numeric_limits<float>::epsilon();
    const double relativeL2=std::sqrt(squared/std::max(norm,1e-30));
    const json numeric={{"physics_checkpoint_exact",true},{"vis_payload_exact",true},{"radar_max_absolute_error",error},{"radar_reference_repeat_max_error",self},{"radar_peak",peak},{"radar_relative_l2_error",relativeL2},{"radar_relative_bound",relativeLimit}};
    std::cout<<numeric.dump()<<'\n';std::ofstream(fs::path(VSGRAYSIM_MEASUREMENT_WORKER_PATH).parent_path().parent_path()/"task-pool-gpu-equivalence.json")<<numeric.dump(2);
    require(error<=std::max(1e-12,relativeLimit*peak)&&relativeL2<=relativeLimit,"RD discrepancy exceeds existing float32 reduction precision");
    // Exercise oversubscription with two visible, two infrared and two radar
    // streams. A single group must handle multiple different acquisition clocks.
    six=true;
    auto lwir=devices["equipment"][2],tv=devices["equipment"][0],rd=devices["equipment"][1];
    lwir.update({{"band","LWIR"},{"name","LWIR B"},{"id",7103},{"period_seconds",.04}});
    tv.update({{"name","TV B"},{"id",7105},{"period_seconds",.06}});
    rd.update({{"name","RADAR B"},{"id",7106},{"period_seconds",.1}});
    rd["radar"]["prf_hz"]=320;
    auto mixed=json::parse(std::ifstream(topic));
    for(const auto& extra:{lwir,tv,rd})mixed["equipment"]["equipment"].push_back(extra);
    std::ofstream(topic)<<mixed;
    const auto sixReference=run(0),sixWorkers=run(3);
    require(sixReference.checkpoint==sixWorkers.checkpoint&&sixReference.counts==sixWorkers.counts&&
        std::all_of(sixWorkers.counts.begin(),sixWorkers.counts.end(),[](auto n){return n>0;}),
        "six-channel delivery did not match the single-process world");
    std::cout<<"Six-channel frame counts "<<json(sixWorkers.counts)<<'\n';
    BrokerNet::instance().stop();fs::remove_all(root);std::cout<<"PASS: lazy GPU process, identical canonical damaged state, exact VIS payload, float32-bounded RD and topology/CPI rejection\n";return 0;
}catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';BrokerNet::instance().stop();return 1;}
