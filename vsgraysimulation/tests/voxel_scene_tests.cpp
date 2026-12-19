#include <vsgraysim/earth/VoxelSceneDisplay.h>
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/earth/VoxelExhaust.h>
#include <vsgraysim/earth/VoxelSceneSensors.h>
#include "../src/earth/VoxelTerrain.h"
#include <vsg/all.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <atomic>
#include <vsgraysim/earth/SceneTasks.h>
#include <vsgraysim/earth/VoxelOcean.h>
using namespace vsgraysim::earth;
using json=nlohmann::json;
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class F>void rejects(F f,const char* message){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}check(rejected,message);}
json box(const std::string& id,double x=0){return {{"id",id},{"position_m",{x,0,0}},
    {"source",{{"type","box"},{"dimensions",{8,8,8}},{"cell_size_m",1}}},
    {"material",{{"temperature_k",320},{"density_kg_m3",2000}}}};}
json definition(){auto moving=box("moving",20);moving["velocity_mps"]={2,0,0};return {{"format","voxel-scene-v1"},
    {"fixed_step_seconds",.02},{"objects",{box("block"),moving}},
    {"events",{{{"tick",2},{"kind","damage"},{"object","block"},{"space","object"},{"point_m",{4,4,4}},{"radius_m",2.1}},
                {{"tick",4},{"kind","settle"},{"object","block"}}}}};}
void authoringAndQueries(){
    auto scene=VoxelScene::load(definition());auto original=scene->snapshot();
    check(original->objects.at("block").volume==original->objects.at("moving").volume,"instances did not share immutable baked geometry");
    auto worker=scene->checkpointForWorker();
    check(worker.at("objects").at(1).at("shared_volume_of")=="block",
        "worker checkpoint repeated a shared voxel volume");
    auto restored=VoxelScene::load(worker);
    check(restored->checkpoint()==scene->checkpoint(),"worker sharing changed persisted state");
    const auto restoredSnapshot=restored->snapshot();
    check(restoredSnapshot->objects.at("block").volume==restoredSnapshot->objects.at("moving").volume,
        "worker checkpoint did not restore shared storage");
    worker["objects"][1]["shared_volume_of"]="missing";
    rejects([&]{VoxelScene::load(worker);},"worker accepted a missing volume owner");
    auto hit=scene->raycast({4,20,4},{0,-2,0},30);check(hit&&hit->object=="block"&&std::abs(hit->position.y-8)<1e-8,"world ray does not hit the correct object");
    auto change=json::array({{{"kind","place"},{"object","moving"},{"position_m",{30,0,0}},{"rotation_deg",{0,90,0}}},
                             {{"kind","remove"},{"object","missing"}}});
    rejects([&]{scene->edit(change,original->revision);},"invalid batch was partially committed");
    check(scene->snapshot()==original,"failed edit replaced the current snapshot");
    scene->edit(json::array({{{"kind","place"},{"object","moving"},{"position_m",{30,0,0}},{"rotation_deg",{0,90,0}}}}),original->revision);
    auto placed=scene->snapshot();check(placed->contentRevision==original->contentRevision,"pose edit rebuilt voxel topology");
    hit=scene->raycast({26,20,4},{0,-1,0},30);check(hit&&hit->object=="moving","rotated object ray did not use its rigid transform");
    rejects([&]{scene->edit(json::array({{{"kind","remove"},{"object","moving"}}}),original->revision);},"stale authoring revision was accepted");
    rejects([&]{scene->edit(json::array({{{"kind","remove"},{"object","block"}}}),placed->revision);},"deleted object still has queued events");
    json matrix=json::array();const auto rigid=placed->objects.at("moving").pose(placed->tick,placed->fixedStep);
    for(int c=0;c<4;++c)for(int r=0;r<4;++r)matrix.push_back(rigid[c][r]);
    scene->edit(json::array({{{"kind","place"},{"object","moving"},{"pose",matrix}}}),placed->revision);
    check(scene->snapshot()->objects.at("moving").pose(0,.02)==rigid,"matrix authoring discarded object rotation");
    auto scaled=matrix;scaled[0]=2;auto beforeInvalid=scene->snapshot();
    rejects([&]{scene->edit(json::array({{{"kind","place"},{"object","moving"},{"pose",scaled}}}),beforeInvalid->revision);},"scaled pose was accepted");
    check(scene->snapshot()==beforeInvalid,"invalid pose partially published");
    scene->cancel(1);scene->cancel(2);scene->edit(json::array({{{"kind","remove"},{"object","block"}}}),scene->snapshot()->revision);
    rejects([&]{scene->cancel(1);},"canceled sequence remained active");
    scene->setPaused(false);rejects([&]{scene->edit(json::array({{{"kind","remove"},{"object","moving"}}}),placed->revision);},"live scene permitted an authoring transaction");
}
void steppingAndCheckpoint(){
    auto fine=VoxelScene::load(definition()),coarse=VoxelScene::load(definition());fine->setPaused(false);coarse->setPaused(false);
    auto retained=fine->snapshot();
    for(int i=1;i<=10;++i)fine->advanceTo(i*.02,1);
    auto catchup=coarse->advanceTo(.2,3);check(catchup.steps==3&&catchup.pendingSteps==7,"catch-up discarded simulation time");
    while(coarse->advanceTo(.2,3).pendingSteps){}
    check(fine->checkpoint()==coarse->checkpoint(),"render cadence changed event order or voxel results");
    check(retained->objects.at("block").volume->occupiedCount()==512&&fine->snapshot()->objects.at("block").volume->occupiedCount()<512,"damage mutated a retained snapshot");
    check(fine->snapshot()->journal.size()==2&&fine->snapshot()->journal[0]["sequence"]==1,"event journal lost deterministic ordering");
    check(std::abs(fine->snapshot()->objects.at("moving").pose(10,.02)[3][0]-20.4)<1e-12,"prescribed motion uses display time instead of integer ticks");
    auto beforeEvent=VoxelScene::load(definition());beforeEvent->setPaused(false);beforeEvent->advanceTo(.02);
    auto midEvent=VoxelScene::load(beforeEvent->checkpoint());beforeEvent->advanceTo(.1,10);midEvent->advanceTo(.1,10);
    check(beforeEvent->checkpoint()==midEvent->checkpoint(),"restoring pending events changed the executed journal");
    auto resumed=VoxelScene::load(fine->checkpoint());fine->advanceTo(.5,32);resumed->advanceTo(.5,32);
    check(fine->checkpoint()==resumed->checkpoint(),"checkpoint continuation changed state or motion epoch");
    resumed->setPaused(true);auto stopped=resumed->snapshot();check(resumed->advanceTo(2).steps==0&&resumed->snapshot()==stopped,"pause advanced the scene");
    rejects([&]{resumed->advanceTo(.1);},"time reversal silently discarded history");
    auto empty=definition();empty["objects"]=json::array({box("tiny")});empty["events"]=json::array({{{"tick",1},{"kind","damage"},{"object","tiny"},{"point_m",{4,4,4}},{"radius_m",100}}});
    auto erased=VoxelScene::load(empty);erased->setPaused(false);erased->advanceTo(.02);
    auto decoded=VoxelScene::load(erased->checkpoint());check(decoded->snapshot()->objects.at("tiny").massKg()==0,"empty destroyed object cannot round-trip");
    check(!decoded->raycast({4,20,4},{0,-1,0},30),"destroyed object retained collision geometry");
}
void structuralEditing(){
    auto scene=VoxelScene::load(definition());
    const auto original=scene->snapshot();
    const json cut={{"kind","voxel_boolean"},{"object","block"},{"operation","subtract"},
        {"shape",{{"type","box"},{"center_m",{4,4,4}},{"half_extent_m",{2,2,2}}}}};
    scene->edit(json::array({cut}),original->revision);
    const auto carved=scene->snapshot();
    check(carved->objects.at("block").volume->occupiedCount()==448,"authored enclosed cavity lost occupancy");
    check(carved->objects.at("block").volume->resolution_m==1. &&
          original->objects.at("block").volume->occupiedCount()==512,"Boolean changed precision or retained world");
    const json paint={{"kind","visual_paint"},{"object","block"},{"min_m",{0,0,0}},{"max_m",{2,2,2}},
        {"color_srgb",{.5,.1,.7}},{"roughness",.65},{"metalness",.4}};
    scene->edit(json::array({paint}),carved->revision);
    const auto painted=scene->snapshot();
    const auto& object=painted->objects.at("block");
    check(object.volume==carved->objects.at("block").volume &&
          object.sensorMaterials==carved->objects.at("block").sensorMaterials,"visual paint replaced physical material");
    auto reopened=VoxelScene::load(scene->checkpoint());
    check(reopened->snapshot()->objects.at("block").provenance.at("visual_paint").size()==1 &&
          reopened->snapshot()->objects.at("block").volume->occupiedCount()==448,"checkpoint lost structural edits");
    auto refill=cut;
    refill["operation"]="union";
    scene->edit(json::array({refill}),painted->revision);
    check(scene->snapshot()->objects.at("block").volume->occupiedCount()==512,"union did not restore cavity");
    scene->restoreAuthored(original,scene->snapshot()->revision);
    check(!scene->snapshot()->objects.at("block").provenance.contains("visual_paint"),"undo retained painted regions");
}
void rotorSpinUpCheckpoint(){
    auto carrier=box("carrier");
    auto rotor=box("rotor");
    rotor["physics"]={{"motion","prescribed"}};
    rotor["rotor_drive"]={{"carrier","carrier"},{"pivot_m",{0,12,0}},{"axis",{0,1,0}},
        {"rpm",-60.},{"phase_deg",30.},{"start_seconds",.4},{"spin_up_seconds",.8},
        {"stop_seconds",2.},{"spin_down_seconds",1.}};
    auto scene=VoxelScene::load({{"format","voxel-scene-v1"},{"fixed_step_seconds",.02},
        {"objects",json::array({carrier,rotor})}});
    const auto drive=*scene->snapshot()->objects.at("rotor").rotor;
    check(drive.rpmAt(.3)==0.&&drive.rpmAt(.4)==0.&&std::abs(drive.angleAt(.3)-vsg::PI/6.)<1e-12,
        "rotor moved before its start");
    check(std::abs(drive.rpmAt(.8)+30.)<1e-12&&std::abs(drive.angleAt(.8)-(vsg::PI/6.-.15*vsg::PI))<1e-12,
        "rotor speed or integrated phase was wrong halfway through spin-up");
    check(drive.rpmAt(1.4)==-60.&&std::abs(drive.angleAt(1.4)-(vsg::PI/6.-1.2*vsg::PI))<1e-12,
        "rotor phase was discontinuous after spin-up");
    check(std::abs(drive.rpmAt(2.5)+30.)<1e-12&&drive.rpmAt(3.)==0.&&
        std::abs(drive.angleAt(3.)-drive.angleAt(7.))<1e-12,"rotor shutdown continued to rotate");
    const double rate=(drive.angleAt(2.500001)-drive.angleAt(2.499999))/.000002;
    check(std::abs(rate-drive.rpmAt(2.5)*vsg::PI/30.)<1e-6,"rotor shutdown phase does not integrate speed");
    scene->setPaused(false);
    scene->advanceTo(.8);
    auto restored=VoxelScene::load(scene->checkpoint());
    restored->setPaused(false);
    scene->advanceTo(1.4);
    restored->advanceTo(1.4);
    check(scene->checkpoint()==restored->checkpoint(),"rotor spin-up did not resume deterministically");
}
void timedMediaAndAttachmentFracture(){
    auto carrier=box("carrier");carrier["physics"]={{"motion","prescribed"},{"fracture",true},{"support","none"}};
    carrier["optical_emitters"]=json::array({{{"nozzle_local_m",{0,0,0}},{"axis_local",{0,1,0}},{"radius_m",1.},
        {"length_m",4.},{"temperature_k",600.},{"speed_mps",5.},{"extinction_per_m",{.5,.4,.3,.2}},
        {"kind","smoke"},{"start_seconds",1.},{"end_seconds",4.},{"cooling_seconds",2.},{"drift_mps",{1,0,0}}}});
    auto rotor=box("rotor");rotor["physics"]={{"motion","prescribed"}};
    rotor["rotor_drive"]={{"carrier","carrier"},{"pivot_m",{4,10,7}},{"axis",{0,1,0}},{"rpm",60.}};
    auto scene=VoxelScene::load({{"format","voxel-scene-v1"},{"objects",json::array({carrier,rotor})}});
    check(sampleVoxelExhaust(*scene->snapshot()).empty(),"medium emitted before its start");
    auto sampled=*scene->snapshot();sampled.tick=100;
    const auto media=sampleVoxelExhaust(sampled);
    check(media.size()==1&&media[0][11]<0&&std::abs(media[0][0]-1)<1e-6&&media[0][8]<600,"medium clock, drift or cooling failed");
    sampled.tick=200;check(sampleVoxelExhaust(sampled).empty(),"medium emitted after its end");
    check(VoxelScene::load(scene->checkpoint())->checkpoint()==scene->checkpoint(),"optical metadata did not round trip");
    scene->schedule({{"kind","fracture"},{"object","carrier"},{"tick",1},{"space","object"},
        {"point_m",{4,4,4}},{"normal",{0,0,1}},{"radius_m",20.},{"energy_j",1000000.}});
    scene->setPaused(false);scene->advanceTo(.04,2);
    const auto& part=scene->snapshot()->objects.at("rotor");
    check(part.rotor->carrier!="carrier"&&scene->snapshot()->objects.count(part.rotor->carrier),"rotor mount was not rebound to the separated part");
}
void environmentalMotionCheckpoint(){
    auto hull=box("hull");
    const auto track=[](double altitude){
        return json::array({
            {{"seconds",0.},{"position_m",{0.,altitude,0.}},{"rotation_xyzw",{0,0,0,1}}},
            {{"seconds",6.},{"position_m",{0.,altitude,36.}},{"rotation_xyzw",{0,0,0,1}}},
        });
    };
    hull["pose_track"]=track(-2.);
    hull["motion_response"]="waves";
    auto airplane=box("airplane");
    airplane["pose_track"]=track(150.);
    airplane["motion_response"]="gusts";
    const json scenario={{"format","voxel-scene-v1"},{"fixed_step_seconds",.02},
        {"ocean",{{"wave_height_m",.8},{"swell_height_m",.2}}},
        {"weather",{{"initial",{{"wind_speed_mps",14.}}}}},{"objects",json::array({hull,airplane})}};
    auto scene=VoxelScene::load(scenario);
    scene->setPaused(false);
    scene->advanceTo(.8,100);
    const auto fractional=scene->sample(.79);
    for(const auto* id:{"hull","airplane"}){
        const auto& object=fractional->objects.at(id);
        const auto pose=object.pose(fractional->tick,fractional->fixedStep);
        check(std::abs(pose[0][1])+std::abs(pose[2][1])>.001,"fractional sensor pose lost the environmental response");
    }
    auto restored=VoxelScene::load(scene->checkpoint());
    restored->setPaused(false);
    scene->advanceTo(1.4,100);
    restored->advanceTo(1.4,100);
    check(scene->checkpoint()==restored->checkpoint(),"environmental motion did not continue from a checkpoint");
    auto calm=scenario;
    calm["ocean"]={{"wave_height_m",0.},{"swell_height_m",0.}};
    calm["weather"]["initial"]["wind_speed_mps"]=0.;
    auto baseline=VoxelScene::load(calm);
    baseline->setPaused(false);
    baseline->advanceTo(.8,100);
    const auto state=baseline->snapshot();
    for(const auto* id:{"hull","airplane"}){
        const auto pose=state->objects.at(id).pose(state->tick,state->fixedStep);
        const double altitude=std::string(id)=="hull"?-2.:150.;
        check(std::abs(pose[3][2]-4.8)<1e-12&&pose[3][1]==altitude&&pose[0][1]==0.&&pose[2][1]==0.,
            "motion response displaced a platform in calm conditions");
    }
}
void publicationAndAdapters(){
    auto scene=VoxelScene::load(definition());scene->setPaused(false);auto old=scene->snapshot();
    scene->setPreparePublication([](auto){throw std::runtime_error("injected renderer allocation failure");});
    rejects([&]{scene->advanceTo(.04,2);},"failed publication was admitted");
    check(scene->snapshot()==old&&scene->checkpoint()["pending_events"].size()==2,"failed publication consumed time/events");
    scene->setPreparePublication([&](auto){scene->setPaused(true);});
    rejects([&]{scene->advanceTo(.02);},"reentrant publication mutated the owner state");
    check(scene->snapshot()==old&&!scene->paused(),"reentrant failure leaked state");
    scene->setPreparePublication({});scene->advanceTo(.02,1);const auto justBefore=scene->checkpoint();
    scene->setPreparePublication([](auto){throw std::runtime_error("damage mesh allocation failed");});
    rejects([&]{scene->advanceTo(.04,1);},"damage resource failure was ignored");
    check(scene->checkpoint()==justBefore,"failed damage consumed its event or published partial occupancy");
    scene->setPreparePublication({});scene->advanceTo(.04,1);
    auto current=scene->snapshot();auto display=makeVoxelSceneDisplay(*current);auto sensor=makeVoxelSceneSensorData(current);
    auto cached=makeVoxelSceneDisplay(*current,&display);check(cached.reusedDrawings==current->objects.size()&&cached.builtDrawings==0,"unchanged geometry was rebuilt");
    auto recolored=*current;recolored.objects.begin()->second.material["color_rgba"]={1,0,0,1};auto changed=makeVoxelSceneDisplay(recolored,&display);check(changed.builtDrawings==1&&changed.reusedDrawings+1==current->objects.size(),"material edit did not invalidate exactly one object");
    check(sensor.snapshot==current&&display.contentRevision==current->contentRevision,"display and sensor did not pin the same snapshot");
    check(sensor.instances.size()==current->objects.size(),"sensor adapter lost voxel instances");
    for(const auto& instance:sensor.instances){const auto& object=current->objects.at(instance.id);
        check(instance.geometry->indices.size()==object.volume->indices().size(),"sensor geometry differs from display topology");
        check(instance.geometry->thermal.at(0).x==320,"sensor lost object temperature");}
    scene->advanceTo(.06);display.sync(*scene->snapshot());
    std::atomic<bool> denied{false};std::thread other([&]{check(bool(scene->snapshot()),"cross-thread snapshot read failed");try{scene->setPaused(true);}catch(const std::logic_error&){denied=true;}});other.join();check(denied,"cross-thread scene mutation was allowed");
}
void meshImportPersistence(){
    const auto root=std::filesystem::temp_directory_path()/("voxel-model-import-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup{std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}}cleanup{root};
    std::filesystem::create_directories(root/"assets");
    {std::ofstream obj(root/"assets/cube.obj");obj<<"v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\nv -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\nf 1 2 3 4\nf 5 8 7 6\nf 1 5 6 2\nf 4 3 7 8\nf 1 4 8 5\nf 2 6 7 3\n";}
    json declaration={{"format","voxel-scene-v1"},{"objects",json::array({
        {{"id","imported"},{"source",{{"type","mesh"},{"path","assets/cube.obj"},{"max_dimension",12},{"fill_interior",true}}}}})}};
    {std::ofstream out(root/"scene.json");out<<declaration;}
    auto scene=VoxelScene::open((root/"scene.json").string());
    check(scene->snapshot()->objects.at("imported").massKg()>0&&bool(scene->raycast({0,10,0},{0,-1,0},20)),"relative OBJ import did not create a solid queryable volume");
    scene->saveCheckpoint((root/"resume.json").string());std::filesystem::remove_all(root/"assets");
    auto restored=VoxelScene::open((root/"resume.json").string());
    check(scene->checkpoint()==restored->checkpoint(),"checkpoint still depends on the original mesh asset");
    check(bool(restored->raycast({0,10,0},{0,-1,0},20)),"restored imported target lost collision geometry");
}
void codecAndPersistence(){
    auto scene=VoxelScene::load(definition());const auto package=scene->snapshot()->objects.at("block").volume->encodeVolume();
    auto corrupt=package;corrupt["occupied_runs"]={{0,4},{3,2}};rejects([&]{VoxelTerrain::decodeVolume(corrupt);},"overlapping volume runs were admitted");
    corrupt=package;corrupt["dimensions"]={4000000,4000000,4000000};rejects([&]{VoxelTerrain::decodeVolume(corrupt);},"oversized volume was admitted");
    auto duplicate=definition();duplicate["objects"].push_back(duplicate["objects"][0]);rejects([&]{VoxelScene::load(duplicate);},"duplicate stable ids were admitted");
    auto invalidCheckpoint=scene->checkpoint();invalidCheckpoint["content_revision"]=2;rejects([&]{VoxelScene::load(invalidCheckpoint);},"inconsistent revision metadata was admitted");
    auto wrongDate=definition();wrongDate["utc_origin"]={{"year",2026},{"month",2},{"day",29}};
    rejects([&]{VoxelScene::load(wrongDate);},"invalid UTC calendar date was admitted");
    wrongDate["utc_origin"]["year"]=2024;auto leap=VoxelScene::load(wrongDate);
    check(leap->checkpoint()["utc_origin"]["day"]==29,"UTC epoch was not preserved in checkpoint");
    auto bad=definition();bad["objects"][0]["material"]["density_kg_m3"]=-1;rejects([&]{VoxelScene::load(bad);},"invalid material was admitted");
    auto path=std::filesystem::temp_directory_path()/("voxel-scene-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".json");
    scene->saveCheckpoint(path.string());auto restored=VoxelScene::open(path.string());check(scene->checkpoint()==restored->checkpoint(),"atomic checkpoint file did not round-trip");
    {std::ifstream in(path);json before;in>>before;rejects([&]{scene->saveCheckpoint((path/"missing/file.json").string());},"invalid save target was admitted");std::ifstream verify(path);json after;verify>>after;check(before==after,"failed save corrupted an existing checkpoint");}
    std::filesystem::remove(path);
}
}
void taskAndProcessIsolation(){
    SceneTasks tasks(4,2);std::atomic<int> active{0},maximum{0};std::vector<std::future<int>> futures;
    for(int i=0;i<12;++i)futures.push_back(tasks.submit(SceneTaskKind::Target,[&,i]{const int n=++active;int old=maximum;while(n>old&&!maximum.compare_exchange_weak(old,n)){}std::this_thread::sleep_for(std::chrono::milliseconds(5));--active;if(i==3)throw std::runtime_error("one target task failed");return i;}));
    int successes=0;for(auto& future:futures)try{future.get();++successes;}catch(const std::runtime_error&){}check(successes==11&&maximum<=2&&maximum>=1,"target task failure escaped or concurrency budget was exceeded");
    auto terrain=tasks.submit(SceneTaskKind::Terrain,[]{return 17;});check(terrain.get()==17,"target task exception disabled another category");
    const auto root=std::filesystem::temp_directory_path()/("voxel-worker-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));std::filesystem::create_directories(root);struct Cleanup{std::filesystem::path p;~Cleanup(){std::error_code e;std::filesystem::remove_all(p,e);}}cleanup{root};
    {std::ofstream obj(root/"plane.obj");obj<<"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";}
    for(const auto& mode:{std::string("crash"),std::string("timeout")}){auto worker=root/mode;{std::ofstream file(worker);file<<"#!/bin/sh\nulimit -c 0\n"<<(mode=="crash"?"kill -SEGV $$\n":"exec /bin/sleep 60\n");}std::filesystem::permissions(worker,std::filesystem::perms::owner_read|std::filesystem::perms::owner_write|std::filesystem::perms::owner_exec);
        auto bad=json{{"id","bad"},{"required",false},{"source",{{"type","mesh"},{"path",(root/"plane.obj").string()},{"isolate_import",true},{"import_worker",worker.string()},{"import_timeout_ms",100}}}};
        auto badTerrain=json{{"id","bad-terrain"},{"required",false},{"source",{{"type","earth"},{"map","unused-by-crashing-worker.map.json"}}}};
        auto declaration=json{{"format","voxel-scene-v1"},{"loading",{{"workers",3},{"target_jobs",2},{"isolate_prepare",true},{"worker",worker.string()},{"timeout_ms",100}}},{"objects",{bad,badTerrain,box("healthy")}}};auto loaded=VoxelScene::load(declaration);check(loaded->snapshot()->objects.count("healthy")&&!loaded->snapshot()->objects.count("bad"),"worker fault prevented a healthy object loading");check(loaded->snapshot()->loadDiagnostics[0]["status"]=="failed","worker fault was silently discarded");declaration["objects"][0]["required"]=true;rejects([&]{VoxelScene::load(declaration);},"required worker failure published a partial scene");
    }
    auto isolated=json{{"format","voxel-scene-v1"},{"objects",{{{"id","compiled"},{"source",{{"type","mesh"},{"path",(root/"plane.obj").string()},{"max_dimension",8},{"surface_detail","source_clipped"},{"isolate_import",true}}}}}}};auto loaded=VoxelScene::load(isolated);check(loaded->snapshot()->objects.at("compiled").volume->appearance()->detailed(),"real isolated worker failed to return validated geometry");
    auto direct=definition();direct["ocean"]={{"half_extent_m",100},{"bottom_m",-20},{"wave_height_m",.5}};auto isolatedOcean=direct;isolatedOcean["loading"]={{"workers",3},{"target_jobs",1},{"isolate_prepare",true}};auto a=VoxelScene::load(direct),b=VoxelScene::load(isolatedOcean);check(a->snapshot()->ocean->encode()==b->snapshot()->ocean->encode(),"isolated ocean preparation changed the canonical wave field");
    const auto sceneFile=root/"async.vscene.json";{std::ofstream out(sceneFile);out<<isolated.dump();}auto preparation=VoxelScene::prepareFileAsync(sceneFile.string());const auto staged=preparation.document.get();auto installed=VoxelScene::load(staged);check(installed->snapshot()->objects.at("compiled").volume->vertices()==loaded->snapshot()->objects.at("compiled").volume->vertices(),"background scene staging changed target geometry");
    const auto cancelStart=std::chrono::steady_clock::now();{auto cancelled=VoxelScene::prepareFileAsync(sceneFile.string());cancelled.cancellation->store(true);try{cancelled.document.get();}catch(const std::runtime_error&){} }check(std::chrono::steady_clock::now()-cancelStart<std::chrono::seconds(3),"cancelled background scene did not reap its worker promptly");
    std::cout<<"PASS: bounded category tasks, normal exception recovery, subprocess crash/timeout isolation and real asset compilation\n";
}
#include "scene_weather_checks.h"
int main()try{sceneWeatherChecks();taskAndProcessIsolation();authoringAndQueries();structuralEditing();steppingAndCheckpoint();rotorSpinUpCheckpoint();timedMediaAndAttachmentFracture();environmentalMotionCheckpoint();publicationAndAdapters();meshImportPersistence();codecAndPersistence();std::cout<<"PASS: atomic voxel authoring, deterministic events/motion, immutable publication, sensor/display topology and checkpoints\n";return 0;}
catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
