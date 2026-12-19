#include "native_earth/ProductViewport.h"
#include "display/CockpitProfile.h"
#include <vsgraysim/layer5_vis/Visualizer.h>
#include <QApplication>
#include <QDirIterator>
#include <iostream>

using namespace vsgraysim;
using namespace vsgraysim::viewport3d;
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void checkCockpit(Viewport3DView& host){
    auto profile=gui::display::CockpitProfile::load("config/cockpits/f16c.json");
    host.addFeature("aircraft_cockpit",{{"model_id","f16c"},{"photo_panel",profile.photoPresentation()},
        {"cockpit_category",profile.category.toStdString()},{"view_mode","pilot"},{"fov_deg",70.}});
    auto* cockpit=host.featureAs<AircraftCockpitFeature>("aircraft_cockpit");
    const Json telemetry={{"position",{100.,1400.,-80.}},{"velocity",{100.,0.,0.}},{"scene_object","test-aircraft"},
        {"yaw",90.},{"pitch",0.},{"roll",0.},{"speed",100.},{"sim_time",2.}};
    cockpit->setAircraft(telemetry,true);
    host.context().anchor.heading_deg=37;
    auto inputs=host.inputs();
    const auto& pose=host.context().pose;
    auto inverse=glm::inverse(host.context().contentModel());
    auto eye=glm::dvec3(inverse*glm::dvec4(pose.eye,1.));
    auto direction=glm::normalize(glm::dmat3(inverse)*(pose.center-pose.eye));
    require(glm::length(direction-glm::dvec3(1,0,0))<1e-8,"heading conversion changed");
    require(std::abs(eye.y-1400.-cockpit->interior_.eye.y)<1e-6,"cockpit eye elevation changed");
    render::NativeVoxelScene scene;
    const auto& a=host.context().anchor;
    scene.anchor={a.lat_deg,a.lon_deg,a.alt_m,a.heading_deg};
    scene.draws.emplace_back().object="test-aircraft";
    render::NativeVoxelView output;
    require(bool(inputs.appendCockpit),"cockpit presentation missing");
    inputs.appendCockpit(scene,output,1600,900);
    require(!output.overlayLines.empty(),"no flight HUD");
    require(cockpit->nativeSpatialActive_&&cockpit->nativePhotoActive_,"missing cockpit panel");
    for(auto name:{"@cockpit-photo","@cockpit-instruments","@cockpit-switch-3","@cockpit-stick"}){
        require(std::ranges::any_of(scene.draws,[&](const auto& item){return item.object==name;}),"missing cockpit draw");
    }
    require(std::ranges::none_of(scene.draws,[](const auto& d){return d.object=="test-aircraft";}),"ownship obscures pilot");
    unsigned clicks=0;
    for(auto& b:fighterCabinControls()){
        const double focal=450./std::tan(glm::radians(35.));
        auto hit=cockpit->cabinPick(800.-focal*b.center.x/b.center.z,450.+focal*b.center.y/b.center.z,1600,900);
        if(hit==b.action)++clicks;
    }
    require(clicks==fighterCabinControls().size(),"cockpit controls not pickable");
    std::cout<<"Cockpit controls "<<clicks<<"/12, HUD lines "<<output.overlayLines.size()<<"\n";
}
void checkOverlay(){
    Viewport3DView host;
    host.addFeature("detection_effect",{});
    auto* feature=host.featureAs<DetectionEffectFeature>("detection_effect");
    DetectionEffectFeature::Effect e;
    e.range=100.;e.show_sector=false;e.fill=false;e.scan_speed=30.;
    feature->setEffects({e});
    const auto observe=[&](double t){
        host.context().setSimulationTime(t);
        render::NativeVoxelView output;
        auto frame=host.inputs();
        frame.appendTracks(output);
        require(output.overlayLines.size()==1,"missing detection overlay");
        return std::pair{frame.tracksRevision,output.overlayLines.front()};
    };
    auto a=observe(0.);
    require(a==observe(0.)&&a!=observe(1.),"overlay did not follow simulation time");
    e.lock_state=DetectionEffectFeature::Effect::LockState::Lock;e.track_az=90.;
    feature->setEffects({e});
    auto b=observe(0.);
    require(a.first!=b.first&&b.second==observe(1.).second&&std::abs(b.second.to[0]-100.)<.01,"stale overlay after lock");
}
void checkMotion(){
    earth::VoxelSceneSnapshot state;
    state.tick=15;state.contentRevision=19;
    auto& body=state.objects["tank"];
    body.id="tank";body.role="target";body.provenance=Json::object();
    ScenePlatformMotion motion;
    Json row={{"scene_object","tank"},{"presentation",{{"model","m1a2"},{"tick",15},{"content_revision",19},
              {"yaw_deg",30.},{"pitch_deg",5.},{"travel_m",2.},{"rig","models/M1A2/Rig"}}}};
    render::NativeVoxelScene first,second,stale;
    motion.append(first,state,Json::array({row}));
    auto* pose=motion.state("tank");
    require(pose&&pose->animatedWheels>0&&pose->trackDistance==2.&&std::abs(pose->turretYaw-glm::radians(30.))<1e-10,
            "native moving parts not bound");
    require(first.textures.size()==1&&first.draws.size()>first.geometry.size(),"rig pages missing");
    render::validateNativeVoxelScene(first);
    row["presentation"]["travel_m"]=3.;
    row["presentation"]["pitch_deg"]=10.;
    motion.append(second,state,Json::array({row}));
    require(first.geometry==second.geometry&&first.textures==second.textures,"motion rebuilt resources");
    require(first.draws.at(0).pose==second.draws.at(0).pose&&first.draws.at(2).pose!=second.draws.at(2).pose&&
            first.draws.at(3).pose!=second.draws.at(3).pose&&first.draws.back().pose!=second.draws.back().pose,
            "incorrect joint motion");
    ++state.tick;
    motion.append(stale,state,Json::array({row}));
    require(!motion.state("tank")&&stale.draws.empty(),"out-of-date presentation applied");
}
void checkEditor(Viewport3DView& host){
    TerrainEditFacade editor(&host);
    editor.generateTemplate(0,33,300.,25.,17,0);
    auto first=host.inputs().snapshot;
    require(first&&first->objects.contains("@editor-ground"),"no editor surface");
    earth::NativeVoxelPublication publication;
    require(!publication.update(first).draws.empty(),"terrain missing from native draws");
    require(host.inputs().snapshot==first,"static scene not reused");
    editor.setAnalysisMode(1);
    auto analysis=host.inputs().snapshot;
    require(analysis!=first&&analysis->revision>first->revision,"analysis surface was not republished");
    require(!publication.update(analysis).textures.empty(),"slope texture not bound");
    SceneDesignFacade design(&host);
    QDirIterator files("models/Terrain/Regions/kaikoura/semantic/authoring-models",{"*.obj"},QDir::Files,QDirIterator::Subdirectories);
    require(files.hasNext(),"Kaikoura building source not found");
    const double pos[]{10.,5.,15.};
    require(design.addEntity("house",files.next(),pos,0.,1.),"building voxel import failed");
    auto withModel=host.inputs().snapshot;
    auto& building=withModel->objects.at("house");
    require(building.volume&&building.collision&&design.entityTriangleCount("house")>0,"building lacks physical volume or surface");
    design.setEntityTransform("house",pos,30.,1.);
    auto next=host.inputs().snapshot;
    require(next->objects.at("house").volume==building.volume&&next->objects.at("house").collision==building.collision,"pose rebuilt physics");
    require(next->objects.at("house").basePose!=building.basePose,"pose not changed");
}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    try{
        Visualizer sdk;
        require(!sdk.init(0,0)&&!sdk.imguiAvailable()&&!sdk.frame(),"invalid SDK viewport accepted");
        sdk.close();
        Viewport3DView host;
        host.applyConfig(ViewportConfig::fromPreset("scene_designer"));
        app.processEvents();
        checkOverlay();
        checkMotion();
        checkEditor(host);
        checkCockpit(host);
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
