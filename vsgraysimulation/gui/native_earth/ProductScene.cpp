#include "ProductViewport.h"
#include "viewport3d/CockpitHud.h"
#include <glm/gtc/matrix_transform.hpp>
#include <fstream>
#include <QDebug>
#include <QFileInfo>

namespace vsgraysim::viewport3d {
namespace geo=simcore::geo::nativegeo;
namespace {
earth::VoxelSceneObject importEntity(const QString& id,const QString& path,const GeoAnchor& anchor){
    return engine::assets().model(id.toStdString(),QFileInfo(path).absoluteFilePath().toStdString(),anchor);
}
glm::dmat4 transform(glm::dvec3 p,double yaw,double scale){
    return glm::scale(glm::rotate(glm::translate(glm::dmat4(1.),p),glm::radians(yaw),glm::dvec3(0,1,0)),glm::dvec3(scale));
}
void focus(Viewport3DView* v,const QString& id){
    auto it=v->scene.entities.find(id);
    if(it!=v->scene.entities.end())v->focusViewOn(geo::localToECEF(v->context().anchor,glm::dvec3(it->second.basePose[3])));
}
void mark(Viewport3DView* v){++v->scene.revision;v->markActivity();}
}
SceneDesignFacade::SceneDesignFacade(Viewport3DView* view,QObject* parent):QObject(parent),view_(view){
    connect(view,&Viewport3DView::groundClick,this,[this](glm::dvec3 origin,glm::dvec3 direction){
        auto& ctx=view_->context();
        auto o=geo::ecefToLocal(ctx.anchor,origin);
        auto d=glm::transpose(glm::dmat3(ctx.contentModel()))*direction;
        auto* scene=view_->featureAs<VoxelSceneFeature>("voxel_scene");
        auto state=scene?scene->snapshot():view_->scene.published;
        std::optional<earth::VoxelSceneHit> hit;
        if(state)hit=engine::IWorldReader::raycast(*state,o,d,5.e7,placement_enabled_,!scene);
        if(!placement_enabled_){emit entityPicked(hit?QString::fromStdString(hit->object):QString{});return;}
        if(hit)emit groundPickClicked(hit->position.x,hit->position.z);
        else if(std::abs(d.y)>1.e-9&&o.y*d.y<0){
            const auto p=o-d*(o.y/d.y);emit groundPickClicked(p.x,p.z);
        }
    });
}
void SceneDesignFacade::setPlacementEnabled(bool active){placement_enabled_=active;}
TerrainSystem* SceneDesignFacade::terrain()const{
    auto* layer=view_->featureAs<TerrainLayerFeature>("terrain_layer");return layer?layer->terrain():nullptr;
}
bool SceneDesignFacade::loadEarthPackage(const std::string& path){
    auto* map=view_->featureAs<EarthView>(EarthView::kId);
    std::string error;
    if(!map||!map->loadEarthScenario({{"earth",{{"map",std::filesystem::absolute(path).string()}}}},path,error)){
        qWarning()<<"Earth load failed"<<QString::fromStdString(error);return false;
    }
    terrain_ref_=path;return true;
}
bool SceneDesignFacade::loadTerrainTemplate(const std::string& path){
    if(path.ends_with(".map.json"))return loadEarthPackage(path);
    if(auto* map=view_->featureAs<EarthView>(EarthView::kId)){
        std::string error;
        if(!map->loadEarthScenario({{"terrain_ref",std::filesystem::absolute(path).string()}},path,error))return false;
    }else if(auto* t=terrain();!t||!t->loadHeightmap(path))return false;
    terrain_ref_=path;mark(view_);return true;
}
void SceneDesignFacade::resetTerrain(){
    terrain_ref_.clear();
    if(auto* layer=view_->featureAs<TerrainLayerFeature>("terrain_layer"))layer->clearTerrain();
    if(auto* map=view_->featureAs<EarthView>(EarthView::kId))map->surface.reset();
    mark(view_);
}
bool SceneDesignFacade::addEntity(const QString& id,const QString& file,const double p[3],double yaw,double scale,Faction faction){
    try{
        auto object=importEntity(id,file,view_->context().anchor);
        object.basePose=transform({p[0],p[1],p[2]},yaw,scale);
        view_->scene.entities[id]=std::move(object);
        setFaction(id,faction);return true;
    }catch(const std::exception& e){qWarning()<<"Voxel import failed"<<file<<e.what();return false;}
}
void SceneDesignFacade::clearEntities(){
    auto& s=view_->scene;s.entities.clear();s.factions.clear();s.tracks.clear();mark(view_);emit triangleCountChanged(0);
}
void SceneDesignFacade::removeEntity(const QString& id){
    auto& s=view_->scene;s.entities.erase(id);s.factions.erase(id);s.tracks.erase(id);mark(view_);
}
void SceneDesignFacade::setEntityTransform(const QString& id,const double p[3],double yaw,double scale){
    auto it=view_->scene.entities.find(id);
    if(it==view_->scene.entities.end())return;
    it->second.basePose=transform({p[0],p[1],p[2]},yaw,scale);mark(view_);emit entityTransformChanged(id);
}
void SceneDesignFacade::setFaction(const QString& id,Faction f){view_->scene.factions[id]=f;mark(view_);}
void SceneDesignFacade::setWaypoints(const QString& id,const std::vector<Waypoint>& path){view_->scene.tracks[id]=path;mark(view_);}
void SceneDesignFacade::focusOnEntity(const QString& id){focus(view_,id);}
uint32_t SceneDesignFacade::entityTriangleCount(const QString& id)const{
    const auto& objects=view_->scene.entities;auto it=objects.find(id);
    return it==objects.end()?0:it->second.surface().indices().size()/3;
}
double SceneDesignFacade::terrainSurfaceHeight(const QString& id,double x,double z,double top,double bottom){
    auto it=view_->scene.entities.find(id);if(it==view_->scene.entities.end())return -DBL_MAX;
    earth::VoxelSceneSnapshot state;state.objects.emplace(it->second.id,it->second);
    auto hit=earth::raycastVoxelScene(state,{x,top,z},{0,-1,0},top-bottom);
    return hit?hit->position.y:-DBL_MAX;
}
SimulationDisplayFacade::SimulationDisplayFacade(Viewport3DView* view,QObject* parent):QObject(parent),view_(view){
    connect(view,&Viewport3DView::fpsUpdated,this,&SimulationDisplayFacade::fps);
    connect(view,&Viewport3DView::frameTick,this,[this]{if(!follow_id_.isEmpty())focusOnEntity(follow_id_);});
}
bool SimulationDisplayFacade::loadScenarioFile(const QString& path,const QString& root){
    try{
        std::ifstream file(path.toStdString());auto doc=Json::parse(file);
        std::map<QString,earth::VoxelSceneObject> objects;
        for(auto& item:doc.value("objects",Json::array())){
            auto mesh=item.value("mesh_path",std::string{});if(mesh.empty())continue;
            const auto id=QString::fromStdString(item.at("object_id"));
            auto file=std::filesystem::path(root.toStdString())/mesh;
            if(!std::filesystem::exists(file))file=std::filesystem::path(path.toStdString()).parent_path()/mesh;
            auto object=importEntity(id,QString::fromStdString(file.string()),view_->context().anchor);
            const auto physics=item.value("physics",Json::object());
            auto position=physics.value("initial_position",std::array<double,3>{});
            auto angles=physics.value("initial_rotation_deg",std::array<double,3>{});
            object.basePose=transform({position[0],position[1],position[2]},angles[1],item.value("scale",1.));
            objects[id]=std::move(object);
        }
        view_->scene.entities=std::move(objects);mark(view_);return true;
    }catch(const std::exception& e){qWarning()<<"Cannot prepare scene"<<path<<e.what();return false;}
}
void SimulationDisplayFacade::updateEntityPose(const QString& id,double x,double y,double z,double yaw){
    updateEntityPose(id,{x,y,z},simcore::bodyHeading(yaw,0,0));
}
void SimulationDisplayFacade::updateEntityPose(const QString& id,const glm::dvec3& p,const glm::dquat& q){
    auto it=view_->scene.entities.find(id);if(it==view_->scene.entities.end())return;
    auto& pose=it->second.basePose;
    pose=glm::scale(glm::translate(glm::dmat4(1.),p)*glm::mat4_cast(simcore::unitBodyQuat(q)),glm::dvec3(glm::length(pose[0])));
    mark(view_);emit entityUpdated(id);
}
void SimulationDisplayFacade::focusOnEntity(const QString& id){focus(view_,id);}
void SimulationDisplayFacade::setFollowEntity(const QString& id){follow_id_=id;focusOnEntity(id);}
using Fx=EngagementVisualFeature;
void SimulationDisplayFacade::setEngagements(const std::vector<Fx::Engagement>& v){
    if(auto* f=view_->featureAs<Fx>(Fx::kId))f->setEngagements(v);mark(view_);
}
void SimulationDisplayFacade::setPlumes(const std::vector<Fx::Plume>& v){
    if(auto* f=view_->featureAs<Fx>(Fx::kId))f->setPlumes(v);mark(view_);
}
void SimulationDisplayFacade::setDamageSmokes(const std::vector<Fx::DamageSmoke>& v){
    if(auto* f=view_->featureAs<Fx>(Fx::kId))f->setDamageSmokes(v);mark(view_);
}
static void addEvent(Viewport3DView* view,glm::vec3 p,int faction,float radius,bool persistent=false){
    auto& events=view->scene.events;if(events.size()>=2048)events.pop_front();
    events.push_back({p,faction,view->context().seconds.value_or(0.),radius,persistent});mark(view);
}
void SimulationDisplayFacade::addLaunch(const glm::vec3& p,int f){addEvent(view_,p,f,4);}
void SimulationDisplayFacade::addImpact(const glm::vec3& p,int f){addEvent(view_,p,f,16);}
void SimulationDisplayFacade::addMiss(const glm::vec3& p,int f){addEvent(view_,p,f,2);}
void SimulationDisplayFacade::addWreck(const std::string&,const glm::vec3& p,int f){addEvent(view_,p,f,6,true);}
void SimulationDisplayFacade::clearEngagements(){
    view_->scene.events.clear();setEngagements({});setPlumes({});setDamageSmokes({});
}
void SimulationDisplayFacade::addTrailPoint(const std::string& id,const glm::dvec3& p,int,double,std::optional<glm::dvec3>){
    auto& trail=view_->scene.trails[id];if(trail.empty()||trail.back()!=p)trail.push_back(p);
    if(trail.size()>2048)trail.pop_front();mark(view_);
}
void SimulationDisplayFacade::clearTrails(){view_->scene.trails.clear();mark(view_);}
}
