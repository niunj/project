#include <vsgraysim/engine/GpuViewGroup.h>
#include <vsgraysim/engine/VideoInterop.h>
#include <fcntl.h>
#include <chrono>
#include <thread>
#include <vsgraysim/adapters/NativeEngine.h>
#include <vsgraysim/broker/SimDataBroker.h>
#include <iostream>
#include <stdexcept>

namespace {
using namespace vsgraysim;
using namespace vsgraysim::engine;
void require(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
template<class F> void rejected(F f){
    try{f();}catch(const std::exception&){return;}
    throw std::runtime_error("invalid operation succeeded");
}
void videoHandles() {
    stream::VideoLink link;
    const stream::Handles send{link.fd[0],link.fd[1],link.fd[0]};
    require(!stream::sendSurface(link.fd[0],"",nullptr),"empty video packet");
    require(!stream::sendSurface(link.fd[0],std::string(stream::maxMetadata+1,'x'),nullptr),"oversize video packet");
    require(stream::sendSurface(link.fd[0],"bind",&send),"send video descriptors");
    int dup=-1;
    {
        stream::SurfacePacket incoming;
        require(incoming.receive(link.fd[1])&&incoming.metadata=="bind","receive video descriptors");
        for(int fd:incoming.handles){
            const int flags=fcntl(fd,F_GETFD);
            require(flags>=0&&(flags&FD_CLOEXEC),"descriptor leaked across exec");
        }
        dup=incoming.handles.front();
        require(stream::sendSurface(dup,"next",nullptr),"borrowed endpoint unavailable");
    }
    require(fcntl(dup,F_GETFD)==-1&&errno==EBADF,"received descriptor leaked");
    stream::SurfacePacket next;
    require(next.receive(link.fd[1])&&next.metadata=="next"&&next.handles[0]<0,"frame should only carry metadata");
}
void arbitration() {
    stream::ViewArbiter a;
    require(a.next(0,0)==-1,"empty GPU queue");
    require(a.next(7,4)==2,"new camera must precede background refinements");
    unsigned seen=0;
    for(int n=0;n<30;++n)seen|=1u<<a.next(7,3);
    require(seen==7,"starved background view");
    for(int n=0;n<3;++n)require(a.next(2,1)==1,"parked view selected");
    seen=0;
    for(int n=0;n<21;++n)seen|=1u<<a.next(7,1);
    require(seen==7,"one busy client starved a sibling");
}
void worlds() {
    auto owner=createWorld(),observer=createWorld();
    const auto input=Json::parse(R"({"format":"voxel-scene-v1","fixed_step_seconds":0.02,
        "objects":[{"id":"block","position_m":[0,0,0],"source":{"type":"box","dimensions":[8,8,8],"cell_size_m":1}}]})");
    require(owner->open({{"checkpoint",input}})&&owner->paused(),"not paused on open");
    auto before=owner->snapshot();
    auto hit=IWorldReader::raycast(*before,{4,20,4},{0,-1,0},30,false);
    require(hit&&hit->object=="block"&&std::abs(hit->position.y-8)<1.e-8,"voxel ray changed");
    const auto commands=Json::array({{{"kind","place"},{"object","block"},{"position_m",{20,0,0}}}});
    LandscapePlan preview{LandscapeLayer::Vegetation,before,commands,{}};
    commitLandscape(*owner,preview);
    auto after=owner->snapshot();
    require(after->revision==before->revision+1&&after->contentRevision==before->contentRevision&&
            after->objects.at("block").volume==before->objects.at("block").volume,"pose rebuilt geometry");
    {
        auto view=createView();
        earth::NativeEarthViewRequest request;
        request.includeGlobalContext=false;
        request.snapshot=before;
        request.camera.eye={6379237,0,0};
        request.camera.target={6378137,0,0};
        request.camera.width=800;request.camera.height=600;
        earth::NativeEarthCamera presented;
        auto receive=[&] {
            const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            do {
                if(auto frame=view->prepareInteractive(request,presented))return frame->scene.revision;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }while(std::chrono::steady_clock::now()<end);
            throw std::runtime_error("interactive camera stalled");
        };
        const auto first=request.camera;
        require(!view->prepareInteractive(request,presented),"first camera not dispatched");
        request.camera.eye[1]+=30.;
        require(receive()==before->revision&&presented==first,"wrong camera attached to prepared frame");
        request.snapshot=after;
        request.camera.eye[1]+=30.;
        require(receive()==after->revision&&presented==request.camera,"superseded terrain published after edit");
        require(!view->prepareInteractive(request,presented),"unexpected stale job");
        view->abandonInteractive();
        request.camera.eye[1]-=15.;
        require(receive()==after->revision&&presented==request.camera,"abandoned camera resurfaced");
        request.navigating=true;
        require(!view->prepareInteractive(request,presented),"preview was not asynchronous");
        request.camera.eye[1]+=1.;
        require(receive()==after->revision&&presented==request.camera,"small motion did not late latch");
        auto frame=view->prepare(request);
        const auto prepared=request.camera;
        request.camera.eye[1]+=2.;
        auto exact=view->prepare(request);
        require(earth::lateLatchNativeCamera(frame,prepared,request.camera)&&frame.pendingTiles&&
            frame.view.viewProjection==exact.view.viewProjection&&frame.view.eye==exact.view.eye,"late projection mismatch");
        request.camera.eye[1]+=500.;
        require(!earth::lateLatchNativeCamera(frame,prepared,request.camera),"teleport used stale terrain");
        request.camera=prepared;
        request.camera.width+=1;
        require(!earth::lateLatchNativeCamera(frame,prepared,request.camera),"resize reused previous projection");
    }
    rejected([&]{commitLandscape(*owner,preview);});
    rejected([&]{owner->edit(commands,before->revision);});
    rejected([&]{owner->open({{"checkpoint",Json::object()}});});
    require(after==owner->snapshot(),"a failed transaction published a world");
    owner->restoreAuthored(before,after->revision);
    auto restored=owner->snapshot();
    require(restored->revision>after->revision,"undo lost revision ordering");
    observer->follow();
    require(observer->bind(restored)&&!observer->bind(restored),"incorrect external binding");
    observer->advancePreview(120.);
    require(observer->snapshot()==restored&&!observer->localScene(),"observer owns a second simulation");
    rejected([&]{observer->edit(commands,restored->revision);});
    rejected([&]{observer->setPaused(false);});
    auto state=environmentReader().sample(*restored);
    require(state.tick==restored->tick&&state.seconds==restored->timeSeconds(),"wrong environment time");
    owner->setPaused(false);
    owner->advancePreview(.02);
    require(owner->snapshot()->tick==1&&observer->snapshot()->tick==0,"tick crossed a publication boundary");
    owner->setPaused(true);
    owner->advancePreview(10.);
    require(owner->snapshot()->tick==1,"paused world advanced");
    require(observer->open({{"checkpoint",owner->checkpoint()}}),"checkpoint reload failed");
    require(observer->snapshot()->tick==1,"checkpoint lost time");
    rejected([&]{observer->bind(before);});
}
void views(){
    auto view=createView();
    earth::NativeEarthViewRequest request;
    request.includeGlobalContext=false;
    request.camera.eye={6379237,0,0};
    request.camera.target={6378137,0,0};
    request.camera.width=800;request.camera.height=600;
    view->configure({},{},{},{{"nature",{{"water",{{"body","lake"}}}}}});
    require(view->prepare(request).view.nature.water.body==nature::WaterBody::Lake,"session profile lost");
    request.natureOverride.emplace().water.body=nature::WaterBody::River;
    require(view->prepare(request).view.nature.water.body==nature::WaterBody::River,"view override lost");
    request.natureOverride.reset();
    require(view->prepare(request).view.nature.water.body==nature::WaterBody::Lake,"profile leaked between frames");
    auto wrongChart=std::make_shared<render::NativeWaterAppearance>();
    wrongChart->anchor[0]=81;
    request.waterAppearance=wrongChart;
    rejected([&]{view->prepare(request);});
    auto point=ViewPoint::fromPixels(600,200,1200,800);
    require(point&&point->x==.5&&point->y==.25,"viewport mapping failed");
    require(!ViewPoint::fromPixels(1,0,0,1)&&!ViewPoint::fromPixels(-1,1,1,1),"invalid viewport accepted");
    earth::NativeEarthCamera camera;
    for(uint64_t i=1;i<=5;++i){
        earth::NativeEarthViewFrame frame;
        frame.view.section=render::NativeVoxelSection{};
        frame.scene.revision=50+i;
        view->retain(i,camera,std::move(frame));
    }
    require(view->pickDisplayed(1,*point).status==PickResult::Status::Expired,"expired camera retained");
    auto pick=view->pickDisplayed(3,*point);
    require(pick.status==PickResult::Status::Miss&&pick.revision==53,"pick used latest instead of displayed frame");
    view->retain(6,camera,{});
    require(view->pickDisplayed(5,*point).status==PickResult::Status::Expired,"section close did not clear history");
}
void bindings(){
    EquipmentInfo info;
    info.equipment_id=71;info.type=SensorType::VIS;info.name="SDK optical";
    EquipmentRegistry::instance().registerEquipment(info);
    auto& broker=SimDataBroker::instance();
    broker.serverOnline(true);
    broker.enableHostFrameCache(true);
    auto a=equipment().subscribe(71,SensorType::VIS),b=equipment().subscribe(71,SensorType::VIS);
    require(a&&b&&a->status(false).connected,"equipment discovery failed");
    a.reset();
    require(broker.isSubscribed(71),"closing one reader detached the other");
    VisFrame v;v.sensor_id=71;v.frame_id=5;v.surface_revision=12;v.width=v.height=1;v.intensity={.42f};
    require(broker.publishVis(v),"frame submission failed");
    auto stale=b->latest(11);
    require(stale.surfaceMismatch&&!stale.vis,"wrong surface accepted");
    const auto valid=b->latest(12);
    require(valid.vis&&valid.vis->intensity==v.intensity,"payload changed");
    b.reset();
    require(!broker.isSubscribed(71),"final binding leaked");
    broker.enableHostFrameCache(false);
    broker.serverOnline(false);
    EquipmentRegistry::instance().unregisterEquipment(71);
}
}
int main(){
    try{videoHandles();arbitration();worlds();views();bindings();std::cout<<"Engine SDK contracts passed\n";}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
