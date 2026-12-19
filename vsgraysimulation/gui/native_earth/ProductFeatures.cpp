#include "ProductViewport.h"
#include "viewport3d/CockpitHud.h"
#include <vsgraysim/earth/EarthDataService.h>
#include <QFileInfo>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>

namespace vsgraysim::gui::ViewportKit {
QColor sensorTypeColor(const std::string& type)
{
    if (type == "ir")         return QColor(255, 140, 84);
    if (type == "laser")      return QColor(120, 255, 140);
    if (type == "sar")        return QColor(255, 220, 100);
    if (type == "vis")        return QColor(210, 214, 222);
    return QColor(127, 208, 255);   // radar 及未知类型
}
}
namespace vsgraysim::viewport3d {
namespace geo=simcore::geo::nativegeo;
namespace {
glm::dvec3 point(const Json& a){
    auto p=a.get<std::array<double,3>>();
    return {p[0],p[1],p[2]};
}
}
const GeoAnchor& EarthView::anchor()const{return owner->context().anchor;}
void EarthView::bindSurface(earth::EarthSurfaceSnapshotPtr next,bool frame){
    if(!next)throw std::invalid_argument("Missing earth surface");
    owner->context().anchor=next->anchor;
    surface=std::move(next);
    ++owner->scene.revision;
    if(frame)owner->resetCamera();
    owner->markActivity();
}
earth::PrepareSurfaceView EarthView::captureViewPreparation(){
    QPointer<Viewport3DView> view(owner);
    return [view](auto snapshot){
        if(!snapshot)throw std::invalid_argument("Invalid terrain publication");
        return [view,snapshot=std::move(snapshot)]{
            if(view)if(auto* map=view->featureAs<EarthView>(kId))map->bindSurface(snapshot,false);
        };
    };
}
bool EarthView::streamSurface(const std::string& key,std::function<earth::EarthSurfaceSnapshotPtr()> load){
    if(loading.valid()){
        if(loading.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return false;
        owner->widget()->setProperty("earthLoading",false);
        auto next=loading.get();
        if(key==pendingKey){bindSurface(std::move(next),false);return true;}
    }
    loading=std::async(std::launch::async,std::move(load));pendingKey=key;
    owner->widget()->setProperty("earthLoading",true);
    return false;
}
bool EarthView::loadEarthScenario(const Json& scenario,const std::string& path,std::string& error){
    error.clear();
    try{
        earth::EarthDataService::configureLocalSources(settings);
        auto declared=scenario;
        const auto& a=anchor();
        if(!declared.contains("geo_anchor"))declared["geo_anchor"]={{"lat",a.lat_deg},{"lon",a.lon_deg},{"alt",a.alt_m},{"heading_deg",a.heading_deg}};
        if(!declared.contains("earth")&&!declared.contains("terrain_ref"))
            declared["earth"]={{"map",std::filesystem::absolute(settings.value("map_json",std::string("config/earth/global-voxel.map.json"))).string()}};
        auto next=earth::EarthDataService::loadScenario(declared,path);
        if(!next)throw std::runtime_error("No usable earth data");
        if(declared.contains("surface_revision")&&declared.at("surface_revision")!=next->revision)
            throw std::runtime_error("Earth surface revision mismatch");
        bindSurface(next,true);
        if(declared.at("geo_anchor").is_object()&&declared.contains("earth")&&declared.at("earth").is_object())settings.update(declared.at("earth"));
        return true;
    }catch(const std::exception& e){error=e.what();return false;}
}

void VoxelSceneFeature::configure(const Json& params){
    ViewFeature::configure(params);
    if(settings.value("external_only",false)){
        world->follow();
        if(snapshot()&&params.contains("camera_local"))setExternalCamera(params.at("camera_local"),true);
        return;
    }
    if(!params.contains("scene_json")&&!params.contains("checkpoint")){
        if(editor()&&params.contains("paused"))editor()->setPaused(params.at("paused").get<bool>());
        if(params.contains("camera_local"))setExternalCamera(params.at("camera_local"),true);
        return;
    }
    error.clear();
    auto input=params;
    input["background_loading"]=settings.value("background_loading",false);
    input["paused"]=settings.value("paused",true);
    if(world->open(input)){
        owner->context().anchor=snapshot()->anchor;
        owner->resetCamera();
    }
}
void VoxelSceneFeature::prepareFrame(const FrameTick& tick){
    try{
        if(world->poll(settings.value("paused",true))){
            owner->context().anchor=snapshot()->anchor;
            owner->resetCamera();
        }
        if(!world->paused()&&settings.value("advance_from_frames",true))
            world->advancePreview(tick.dt_sec*settings.value("time_scale",1.));
    }catch(const std::exception& e){
        error=e.what();
        if(editor())editor()->setPaused(true);
        throw;
    }
}
void VoxelSceneFeature::bindSnapshot(earth::VoxelSceneSnapshotPtr next,Json presentation,Json equipment){
    const bool first=world->bind(std::move(next));
    if(samples!=presentation||visuals!=equipment)overlayChanged();
    samples=std::move(presentation);visuals=std::move(equipment);
    owner->context().anchor=snapshot()->anchor;
    if(first)owner->resetCamera();
    owner->markActivity();
}
void VoxelSceneFeature::setExternalCamera(const Json& c,bool initial){
    if(!c.is_object()||(!initial&&settings.value("camera_local",Json{})==c))return;
    const auto eye=point(c.at("eye_m")),target=point(c.at("target_m")),up=point(c.value("up",Json::array({0,1,0})));
    if(!(glm::length(glm::cross(target-eye,up))>1e-6))throw std::invalid_argument("Degenerate local camera");
    auto& ctx=owner->context();
    ctx.pose={geo::localToECEF(ctx.anchor,eye),geo::localToECEF(ctx.anchor,target),glm::dmat3(ctx.contentModel())*glm::normalize(up)};
    if(!initial)settings["camera_local"]=c;
    owner->markActivity();
}
Json VoxelSceneFeature::terrainDisplayPageStats()const{
    if(!owner->property("nativeTerrainTiles").isValid())return {};
    return {{"tiles",owner->property("nativeTerrainTiles").toUInt()},{"pending",owner->property("nativeTerrainPending").toBool()},
            {"revision",owner->property("nativeGroundRevision").toULongLong()}};
}

bool AircraftCockpitFeature::exteriorReady()const{
    auto* v=owner->featureAs<VoxelSceneFeature>("voxel_scene");
    return (v&&v->snapshot()&&!v->snapshot()->objects.empty())||!owner->scene.entities.empty();
}
bool AircraftCockpitFeature::exteriorAssetMissing()const{
    auto uri=settings.value("model_uri",std::string{});
    return !uri.empty()&&!std::filesystem::exists(uri)&&!exteriorReady();
}
void ViewFeature::overlayChanged(){
    if(owner){++owner->overlayRevision;owner->markActivity();}
}
NativeViewportInputs Viewport3DView::inputs(){
    NativeViewportInputs result;
    auto* voxel=featureAs<VoxelSceneFeature>("voxel_scene");
    auto* map=featureAs<EarthView>("rocky_map");
    result.anchor=ctx_.anchor;
    result.includeGlobalContext=!map||map->settings.value("scene_context",true);
    if(voxel&&voxel->enabled()){
        result.awaitingWorld=true;
        result.snapshot=voxel->snapshot();
    }else if(map||feature("terrain_layer")||!scene.entities.empty()){
        if(!scene.published||scene.presented!=scene.revision){
            auto next=std::make_shared<earth::VoxelSceneSnapshot>();
            next->anchor=ctx_.anchor;next->revision=next->contentRevision=scene.revision;
            auto* layer=featureAs<TerrainLayerFeature>("terrain_layer");
            auto* analysis=feature("analysis_overlay");
            if(layer&&layer->enabled()&&layer->loaded){
                layer->publish(*next,analysis&&analysis->enabled()?analysis->settings.value("mode",0):0);
            }else if(map&&map->surface&&!map->surface->indices().empty()){
                auto& ground=next->objects["surface"];ground.id="surface";ground.role="terrain";
                ground.geometry=map->surface;ground.material=ground.provenance=Json::object();
            }
            for(auto& [id,object]:scene.entities)next->objects[object.id]=object;
            scene.published=std::move(next);scene.presented=scene.revision;
        }
        result.snapshot=scene.published;
    }
    auto on=[&](const char* id){auto* f=feature(id);return f&&f->enabled();};
    if(auto* grid=feature("reference_grid");grid&&grid->enabled()){
        result.overlays.referenceGrid=grid->settings.value("show",true);
        result.overlays.majorStepM=grid->settings.value("major_step",100.f);
        result.overlays.minorStepM=grid->settings.value("minor_step",10.f);
    }
    result.overlays.poseTracks=on("trajectory");result.overlays.observedTracks=on("trail");
    if(auto* motion=featureAs<ScenePlatformMotion>(ScenePlatformMotion::kId);motion&&voxel){
        if(motion->enabled()&&voxel->enabled()&&result.snapshot&&!voxel->presentation().empty()){
            result.appendPlatforms=[motion,voxel,snapshot=result.snapshot](auto& out){
                motion->append(out,*snapshot,voxel->presentation());
            };
        }else motion->poses.clear();
    }
    result.tracksRevision=scene.revision+overlayRevision;
    const double stamp=ctx_.seconds.value_or(result.snapshot?result.snapshot->timeSeconds():0.);
    const auto* detection=featureAs<DetectionEffectFeature>("detection_effect");
    const auto* fov=featureAs<SensorFovFeature>("sensor_fov");
    if((detection&&detection->enabled()&&!detection->effects.empty())||
       (fov&&fov->enabled()&&!fov->worldfovs.empty())||!scene.events.empty())
        result.tracksRevision^=std::hash<double>{}(stamp);
    result.appendTracks=[this,stamp,world=voxel?result.snapshot:nullptr](render::NativeVoxelView& output){
        using Color=std::array<float,4>;
        constexpr Color blue{.05f,.66f,1.f,.85f},amber{1.f,.52f,.08f,.85f};
        auto line=[&](glm::vec3 a,glm::vec3 b,Color c,float width=1.5f){
            if(output.overlayLines.size()<render::maxNativeVoxelOverlayLines)
                output.overlayLines.push_back({{a.x,a.y,a.z},{b.x,b.y,b.z},c,width});
        };
        auto marker=[&](glm::vec3 p,float r,Color c){
            for(int i=0;i<3;++i){glm::vec3 d{};d[i]=r;line(p-d,p+d,c,2.f);}
        };
        for(auto& [_,p]:markers_)marker(p,6.f,blue);
        if(auto* f=featureAs<RelationshipVisualFeature>("relationship_visual");f&&f->enabled()){
            for(auto& m:f->graph)marker(m.pos,3.f,m.faction==2?amber:blue);
            for(auto& link:f->links)line(link.from,link.to,link.connected?blue:amber);
        }
        auto color=[](const QColor& c,float alpha){
            auto linear=[](float x){return x<=.04045f?x/12.92f:std::pow((x+.055f)/1.055f,2.4f);};
            return Color{linear(c.redF()),linear(c.greenF()),linear(c.blueF()),alpha*c.alphaF()};
        };
        auto sweep=[stamp](double extent,double rate){
            double phase=std::fmod(std::abs(rate)*stamp,2.*extent);
            if(phase<0.)phase+=2.*extent;
            return extent*.5-std::abs(phase-extent);
        };
        auto unit=[](double az,double el){
            double a=glm::radians(az),b=glm::radians(el);
            return glm::dvec3(std::sin(a)*std::cos(b),std::sin(b),-std::cos(a)*std::cos(b));
        };
        if(auto* f=featureAs<DetectionEffectFeature>("detection_effect");f&&f->enabled()){
            using Effect=DetectionEffectFeature::Effect;
            for(const auto& e:f->effects){
                if(!(e.range>0.)||!std::isfinite(e.range)||!std::isfinite(glm::length(e.pos)))continue;
                const bool lock=e.lock_state==Effect::LockState::Lock;
                const bool track=e.lock_state==Effect::LockState::Track;
                const auto tint=lock?QColor(255,112,67):track?e.color.lighter(125):e.color;
                const double center=lock?e.track_az:e.yaw+e.az;
                const double span=e.volume_shape==Effect::VolumeShape::SectorHemisphere?std::clamp(e.fov_h,.1,360.):360.;
                if(!std::isfinite(center+span+e.el+e.scan_speed))continue;
                const auto point=[&](double az,double el){
                    const auto d=unit(az,el);
                    if(e.rt_occlusion&&world)
                        if(auto hit=earth::raycastVoxelScene(*world,e.pos,d,e.range,true))return hit->position;
                    return e.pos+e.range*d;
                };
                if(e.show_sector){
                    const auto dim=color(tint,.36f);
                    const int steps=std::clamp(int(std::ceil(span/5)),6,72);
                    const double lo=e.volume_shape==Effect::VolumeShape::FullSphere?-90.:0.;
                    auto last=point(center-span*.5,0.);
                    for(int i=0;i<=steps;++i){
                        const auto az=center+span*(double(i)/steps-.5);
                        const auto p=point(az,0.);
                        if(i)line(last,p,dim);
                        if(span<360.&&(i==0||i==steps))line(e.pos,p,dim);
                        if(i==0||i==steps/2||i==steps){
                            auto q=point(az,lo);
                            for(double h=lo+10.;h<=90.;h+=10.){
                                auto r=point(az,h);line(q,r,dim,1.f);q=r;
                            }
                        }
                        last=p;
                    }
                }
                const auto speed=e.scan_speed*(track?.35:1.);
                const double offset=lock||!e.scan_animation?0.:(span>=360.?speed*stamp:sweep(span,speed));
                const double az=center+offset;
                line(e.pos,point(az,e.el),color(tint,.93f),2.f);
                if(e.fill){
                    for(int j=-4;j<=4;++j)if(j)
                        line(e.pos,point(az,e.el+j*std::clamp(e.fov_v,0.,180.)/8.),color(tint,.16f),1.f);
                }
            }
        }
        if(auto* f=featureAs<SensorFovFeature>("sensor_fov");f&&f->enabled()){
            for(auto& cone:f->worldfovs){
                if(glm::length(cone.fwd)<1e-9)continue;
                auto d=glm::normalize(cone.fwd);
                auto r=glm::normalize(glm::cross(d,std::abs(d.y)>.99?glm::dvec3(1,0,0):glm::dvec3(0,1,0)));
                auto u=glm::cross(r,d);
                const auto tint=color(cone.color,.8f);
                if(!cone.scan_mode.empty()&&cone.scan_mode!="fixed"&&cone.scan_az_extent>0.){
                    const double base=glm::degrees(std::atan2(d.x,-d.z))+cone.scan_az_center;
                    const double offset=cone.scan_mode=="circular"?cone.scan_az_rate*6.*stamp:
                        sweep(cone.scan_az_extent,cone.scan_az_rate);
                    line(cone.origin,cone.origin+cone.range*unit(base+offset,glm::degrees(std::asin(std::clamp(d.y,-1.,1.)))),tint,2.f);
                }
                glm::dvec3 corners[4];
                for(int i=0;i<4;++i){
                    corners[i]=cone.origin+cone.range*(d+r*((i==0||i==3?-1.:1.)*std::tan(glm::radians(cone.fov_h*.5)))+
                        u*((i<2?-1.:1.)*std::tan(glm::radians(cone.fov_v*.5))));
                    line(cone.origin,corners[i],tint);
                }
                for(int i=0;i<4;++i)line(corners[i],corners[(i+1)%4],tint);
            }
        }
        if(auto* f=featureAs<EngagementVisualFeature>("engagement_visual");f&&f->enabled()){
            for(auto& e:f->engagements)line(e.interceptor_pos,e.target_pos,amber);
            for(auto& p:f->plumes)line(p.pos,p.pos-p.dir*(12.f*p.strength),amber,3.f);
            for(auto& p:f->damagesmokes)line(p.pos,p.pos+glm::vec3(0,12,0)*p.severity,{.2,.2,.2,.65},4.f);
        }
        for(auto& e:scene.events){
            auto age=stamp-e.start;
            if(e.persistent||(age>=0&&age<2))marker(e.position,e.size,e.faction==2?amber:blue);
        }
        for(auto& [id,path]:scene.tracks)for(size_t i=1;i<path.size();++i){
            auto p=path[i-1].pos,q=path[i].pos;
            line({p[0],p[1],p[2]},{q[0],q[1],q[2]},scene.factions[id]==Faction::Red?amber:blue);
        }
        for(auto& [_,path]:scene.trails)for(size_t i=1;i<path.size();++i)line(path[i-1],path[i],blue);
    };
    auto* cabin=featureAs<AircraftCockpitFeature>("aircraft_cockpit");
    if(cabin&&cabin->enabled()&&cabin->validTelemetry(cabin->aircraft_)){
        cabin->synchronizeCamera(ctx_);
        result.cockpitRevision=cabin->nativeRevision_;
        result.appendCockpit=[cabin](auto& scene,auto& out,unsigned w,unsigned h){
            cabin->appendNativePresentation(scene,out,w,h);
        };
    }
    return result;
}
}
