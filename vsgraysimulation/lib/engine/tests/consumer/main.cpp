#include <vsgraysim/engine/Engine.h>
#include <fstream>
#include <chrono>
#include <thread>
#include <iostream>
#include <stdexcept>
#ifdef VK_VERSION_1_0
#error "Public SDK includes Vulkan headers"
#endif
using namespace vsgraysim;
void check(bool b,const char* message) {if(!b)throw std::runtime_error(message);}
template<class F> void rejects(F test) {
    try {test();}catch(const std::exception&) {return;}
    throw std::runtime_error("invalid request succeeded");
}
int main(int argc,char** argv) try {
    sdk::World world;
    world.load(R"({"format":"voxel-scene-v1","fixed_step_seconds":0.02,
        "objects":[{"id":"block","position_m":[0,0,0],"source":{"type":"box","dimensions":[8,8,8],"cell_size_m":1}}]})");
    check(!world.emitWaterImpact({0,0},.6f,3.8f,1),"dry world accepted a splash");
    sdk::World pool;
    pool.load(R"({"format":"voxel-scene-v1","fixed_step_seconds":0.02,
        "ocean":{"bottom_m":-30,"half_extent_m":100},"objects":[]})");
    const auto before=pool.version();
    check(pool.emitWaterImpact({0,0},.6f,3.8f,1),"water impact");
    check(!pool.emitWaterImpact({800,0},.6f,3.8f,2),"off-domain impact");
    check(pool.version().content==before.content&&pool.version().tick==before.tick,"impact changed simulation");
    auto first=world.raycast({4,20,4},{0,-1,0},30);
    check(world.paused()&&first&&first->object=="block","world query");
    auto v=world.version();
    nature::Edits changes;
    changes.plants={{1,{{-1,-1},{10,10}},"grass",.6f}};
    changes.profile.emplace().water.body=nature::WaterBody::Lake;
    changes.profile->water.fetchM=270;
    changes.profile->water.currentMps=water::XZ{.5f,.3f};
    auto edit=world.preview(world.landscape(),changes);
    world.pause(false);
    rejects([&]{world.commit(edit,v.revision);});
    world.pause(true);
    world.commit(edit,v.revision);
    rejects([&]{world.commit(edit,v.revision);});
    check(world.version().content==v.content,"visual edit changed geometry");
    const auto saved=world.save();
    world.undo(world.landscape(),v.revision);
    check(!world.landscape().sample({1,1}).plant,"undo");
    world.load(saved);
    check(world.landscape().profile().water==changes.profile->water,"water profile reload");
    rejects([&]{world.emitWaterImpact({0,0},-1,1,42);});
    check(world.landscape().sample({1,1}).plant==1,"layer reload");
    rejects([&]{world.load("{}");});
    check(world.landscape().sample({1,1}).plant==1,"failed open changed scene");
    world.pause(false);
    world.advance(.02);
    check(world.version().tick==1,"preview clock");
    world.pause(true);
    sdk::Camera camera;
    camera.width=320;
    camera.height=180;
    camera.eye={4,4,22};
    camera.target={4,4,4};
    sdk::Viewport viewport;
    rejects([&]{auto c=camera;c.width=0;viewport.setCamera(c);});
    if(argc<2)return 0;
    if(argc==3) {
        world.open(argv[1]);
        camera.width=960;
        camera.height=540;
        camera.eye={-147.5,85,64.5};
        camera.target={-228,49.713478565216064,281};
        camera.verticalFovDegrees=52;
    }
    viewport.setCamera(camera);
    auto color=viewport.render(world);
    check(color.version.tick==world.version().tick&&color.rgba.size()==4*camera.width*camera.height,"frame identity");
    check(viewport.pick(color.serial+1,{.5,.5}).status==engine::PickResult::Status::Expired,"expired serial");
    if(argc==3) {
        for(int i=0;color.pendingTiles&&i<120;++i)color=viewport.render(world);
        if(!color.terrainError.empty())throw std::runtime_error(color.terrainError);
        check(!color.pendingTiles,"terrain stream failed to settle");
        std::ofstream image(argv[2],std::ios::binary);
        image<<"P6\n"<<color.width<<" "<<color.height<<"\n255\n";
        for(size_t i=0;i<color.rgba.size();i+=4)image.write(reinterpret_cast<const char*>(&color.rgba[i]),3);
        check(bool(image),"write frame");
    } else {
        rejects([&]{viewport.setMaxFramesInFlight(0);});
        rejects([&]{viewport.setMaxFramesInFlight(3);});
        check(!viewport.poll()&&viewport.submit(world),"initial submit");
        rejects([&]{viewport.setMaxFramesInFlight(1);});
        world.edit(R"([{"kind":"place","object":"block","position_m":[65,0,0]}])",color.version.revision);
        check(!world.raycast({4,4,22},{0,0,-1},30),"edit did not move block");
        auto hit=viewport.pick(color.serial,{.5,.5});
        check(hit.status==engine::PickResult::Status::Hit&&hit.object=="block"&&hit.revision==color.version.revision,
              "pick used current state instead of displayed snapshot");
        check(viewport.submit(world)&&!viewport.submit(world),"bounded queue");
        rejects([&]{viewport.configure("");});
        rejects([&]{viewport.setRenderScale(.75f);});
        rejects([&]{viewport.render(world);});
        auto collect=[&] {
            const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(60);
            while(std::chrono::steady_clock::now()<limit) {
                if(auto frame=viewport.poll())return std::move(*frame);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            throw std::runtime_error("GPU completion timeout");
        };
        auto previous=collect();
        check(previous.version.revision==color.version.revision&&
              viewport.pick(previous.serial,{.5,.5}).object=="block","queued frame lost its world");
        auto resized=camera;
        resized.width+=16;
        viewport.setCamera(resized);
        check(!viewport.submit(world),"resize replaced an in-flight frame");
        auto next=collect();
        check(next.serial==previous.serial+1&&next.version.revision==world.version().revision,"ordered delivery");
        check(!viewport.business(previous.serial),"stale business data");
        check(viewport.pick(next.serial,{.5,.5}).status==engine::PickResult::Status::Miss,"stale visible geometry");
        check(viewport.pick(color.serial,{.5,.5}).status==engine::PickResult::Status::Expired,"expired frame reused");
        viewport.setMaxFramesInFlight(1);
        check(viewport.submit(world)&&!viewport.submit(world),"interactive queue must reject a second ticket");
        check(collect().serial==next.serial+1,"interactive delivery");
        viewport.setMaxFramesInFlight(2);
    }
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
