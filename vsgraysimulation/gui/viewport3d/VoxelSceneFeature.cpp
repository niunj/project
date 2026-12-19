#include "VoxelSceneFeature.h"
#include "ViewportContext.h"
#include "FeatureRegistry.h"
#include "EnvFeatures.h"
#include "EarthViewFeature.h"
#include "SensorFovFeature.h"
#include "ViewportKit.h"
#include "VsgQtWidget.h"
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/earth/VoxelOceanDisplay.h>
#include <vsgraysim/render/LocalLightingAttachments.h>
#include <vsgraysim/render/VoxelSceneResources.h>
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsg/all.h>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
namespace vsgraysim::viewport3d {
namespace {
render::VoxelSceneEnvironment environment(ViewportContext& context) {
    const auto* map=context.featureAs<EarthViewFeature>(EarthViewFeature::kId);
    return map?render::VoxelSceneEnvironment{map->surfaceSnapshot(),map->cloudResources(),map->showsSceneContext()}
              :render::VoxelSceneEnvironment{};
}

class SceneTerrainQuery final : public IGeoTerrainQuery {
    std::function<earth::VoxelSceneSnapshotPtr()> snapshot_;
public:
    explicit SceneTerrainQuery(std::function<earth::VoxelSceneSnapshotPtr()> snapshot):snapshot_(std::move(snapshot)){}
    bool geoActive()const override{return bool(snapshot_());}
    bool hasAuthoritativeSurface()const override{return geoActive();}
    uint64_t revision()const override{auto s=snapshot_();return s?s->contentRevision:0;}
    bool heightLocal(double x,double z,double& height)const override {
        auto s=snapshot_();if(!s)return false;
        auto hit=earth::raycastVoxelScene(*s,{x,1e6,z},{0,-1,0},2e6,true);
        if(!hit)return false;height=hit->position.y;return true;
    }
    bool intersectRayGeo(const vsg::dvec3& origin,const vsg::dvec3& direction,double& lat,double& lon,double& height)const override {
        auto s=snapshot_();if(!s||vsg::length(direction)<1e-12)return false;
        const auto model=simcore::geo::makeEnuToWorldMatrix(s->anchor),inverse=vsg::inverse(model);
        const auto d=inverse*vsg::dvec4(direction,0.);
        auto hit=earth::raycastVoxelScene(*s,simcore::toBody(inverse*origin),{d.x,d.y,d.z},2e6,true);if(!hit)return false;
        const auto world=model*simcore::toScene(hit->position);const auto llh=simcore::geo::ecefToGeodetic(world.x,world.y,world.z);
        lat=llh.x;lon=llh.y;height=llh.z;return true;
    }
    bool groundElevation(double lat,double lon,double& height)const override {
        auto s=snapshot_();if(!s)return false;
        const auto top=simcore::geo::geodeticToECEF(lat,lon,s->anchor.alt_m+1e6),bottom=simcore::geo::geodeticToECEF(lat,lon,s->anchor.alt_m-100000);
        double a,b;return intersectRayGeo(top,bottom-top,a,b,height);
    }
};
}
void VoxelSceneFeature::load(const nlohmann::json& config,const nlohmann::json* prepared) try {
    std::optional<std::pair<vsg::dvec3,vsg::dvec3>> requestedCamera;vsg::dvec3 requestedUp(0,1,0);
    if(config.contains("camera_local")){
        const auto& camera=config.at("camera_local");auto vector=[](const nlohmann::json& j){if(!j.is_array()||j.size()!=3)throw std::invalid_argument("topic camera requires triples");vsg::dvec3 p(j[0].get<double>(),j[1].get<double>(),j[2].get<double>());if(!std::isfinite(vsg::length(p)))throw std::invalid_argument("invalid topic camera");return p;};
        const auto eye=vector(camera.at("eye_m")),target=vector(camera.at("target_m"));if(camera.contains("up"))requestedUp=vector(camera.at("up"));if(vsg::length(eye-target)<1e-5||vsg::length(vsg::cross(target-eye,requestedUp))<1e-6)throw std::invalid_argument("degenerate topic camera");
        requestedCamera=std::make_pair(eye,target);
    }
    if(!prepared&&!config.contains("checkpoint")&&config.value("background_loading",false)){
        if(preparing_)throw std::runtime_error("scene preparation is already running");preparingConfig_=config;preparing_.emplace(earth::VoxelScene::prepareFileAsync(config.at("scene_json").get<std::string>()));lastError_.clear();return;
    }
    auto candidate=prepared?earth::VoxelScene::load(*prepared):config.contains("checkpoint")?earth::VoxelScene::load(config.at("checkpoint")):
        earth::VoxelScene::open(config.at("scene_json").get<std::string>());
    candidate->setPaused(config.value("paused",true));
    const auto snapshot=candidate->snapshot();
    modelToWorld_=simcore::geo::makeEnuToWorldMatrix(snapshot->anchor);
    if(preferNativeScene_) {
        compatibilityOpening_=compatibilityStale_=true;
    } else {
        resources_->prepare(snapshot,environment(*context_),config,true,true);
        resources_->mountPrepared(snapshot,true);
        resources_->synchronize(snapshot);
        compatibilityOpening_=compatibilityStale_=false;
    }
    if(auto* sky=context_->featureAs<SkyFeature>(SkyFeature::kId))sky->configure(candidate->snapshot()->utcOrigin);
    if(localIrradiance_)localIrradiance_->resetScene();
    if(localReflection_)localReflection_->resetScene();
    runtime_=std::move(candidate);
    radioOverlay_=nullptr;
    mountCockpitOwnship();
    if(auto* ocean=context_->featureAs<OceanFeature>(OceanFeature::kId)) {
        if(runtime_->snapshot()->ocean){if(!legacyOceanSuppressed_)legacyOceanWasEnabled_=ocean->enabled();ocean->setEnabled(false);legacyOceanSuppressed_=true;}
        else if(legacyOceanSuppressed_){ocean->setEnabled(legacyOceanWasEnabled_);legacyOceanSuppressed_=false;}
    }
    runtime_->setPreparePublication([this](auto snapshot){prepare(std::move(snapshot));});
    synchronizeTerrainQuery();
    targetSeconds_=runtime_->snapshot()->timeSeconds();lastError_.clear();context_->requestCompile();
    if(config.value("frame_scene",true)&&context_->camera()) {
        const auto snapshot=runtime_->snapshot();vsg::dbox bounds;
        for(const auto& [id,o]:snapshot->objects) {
            const auto box=o.localBounds();const auto placement=simcore::toScene(o.pose(snapshot->tick,snapshot->fixedStep));
            for(int z=0;z<2;++z)for(int y=0;y<2;++y)for(int x=0;x<2;++x) {
                const auto p=placement*vsg::dvec3(x?box.max.x:box.min.x,y?box.max.y:box.min.y,z?box.max.z:box.min.z);
                bounds.add(p);
            }
        }
        if(bounds.valid())if(auto look=context_->camera()->viewMatrix.cast<vsg::LookAt>()) {
            const auto centre=(bounds.min+bounds.max)*.5;
            const double radius=std::max(5.,vsg::length(bounds.max-bounds.min));
            look->center=modelToWorld_*centre;look->eye=modelToWorld_*(centre+vsg::dvec3(.9,.65,1.)*radius);
            const auto up=modelToWorld_*vsg::dvec4(0,1,0,0);look->up=vsg::dvec3(up.x,up.y,up.z);
        }
    }
    if(requestedCamera&&context_->camera())if(auto look=context_->camera()->viewMatrix.cast<vsg::LookAt>()){look->eye=modelToWorld_*requestedCamera->first;look->center=modelToWorld_*requestedCamera->second;const auto up=modelToWorld_*vsg::dvec4(requestedUp,0.);look->up={up.x,up.y,up.z};}

}catch(const vsg::Exception& error){throw std::runtime_error("voxel display preparation: "+error.message);}
void VoxelSceneFeature::configure(const nlohmann::json& values) {
    if(!values.is_object())throw std::invalid_argument("voxel scene feature configuration must be an object");
    auto candidate=config_;candidate.update(values);
    if(values.contains("scene_json")&&!values.contains("checkpoint"))candidate.erase("checkpoint");
    const double scale=candidate.value("time_scale",1.);
    if(!std::isfinite(scale)||scale<0||scale>100)throw std::invalid_argument("voxel time_scale must be in [0,100]");
    const double error=candidate.value("cluster_error_pixels",.65);
    if(!std::isfinite(error)||error<0||error>2)throw std::invalid_argument("cluster_error_pixels must be in [0,2]");
    const double terrainError=candidate.value("terrain_lod_error_pixels",.65);
    if(!std::isfinite(terrainError)||terrainError<0||terrainError>2)
        throw std::invalid_argument("terrain_lod_error_pixels must be in [0,2]");
    if(candidate.contains("clustered_rendering"))candidate.at("clustered_rendering").get<bool>();
    if(candidate.contains("terrain_page_lod"))candidate.at("terrain_page_lod").get<bool>();
    if(candidate.contains("terrain_batch_budget_mib")) {
        const auto& budget=candidate.at("terrain_batch_budget_mib");
        if(!budget.is_number_integer()||budget.get<double>()<0||budget.get<double>()>4096)
            throw std::invalid_argument("terrain_batch_budget_mib must be an integer in [0,4096]");
    }
    const bool pagingChanged = candidate.value("terrain_display_paging",false) != config_.value("terrain_display_paging",false)||
        render::VoxelSceneResources::streamDevicePages(candidate)!=render::VoxelSceneResources::streamDevicePages(config_);
    if(context_&&(values.contains("scene_json")||values.contains("checkpoint")))load(candidate);
    else {
        if(context_&&snapshot()&&(values.contains("clustered_rendering")||values.contains("terrain_page_lod")||
                values.contains("terrain_batch_budget_mib")||pagingChanged)){
            prepare(snapshot(),true,&candidate);synchronize();
        }
        if(runtime_&&values.contains("paused"))runtime_->setPaused(candidate.at("paused").get<bool>());
    }
    if(preparing_)for(const auto* key:{"paused","clustered_rendering","cluster_error_pixels","terrain_display_paging","device_page_streaming",
        "terrain_batch_budget_mib","terrain_page_lod","terrain_lod_error_pixels"})
        if(values.contains(key))preparingConfig_[key]=candidate.at(key);
    config_=std::move(candidate);timeScale_=scale;
}
nlohmann::json VoxelSceneFeature::saveState() const {
    auto state=config_;state["time_scale"]=timeScale_;
    if(runtime_){state["checkpoint"]=runtime_->checkpoint();state["paused"]=runtime_->paused();}return state;
}
void VoxelSceneFeature::onAttach(ViewportContext& context) {
    context_=&context;
    holder_=vsg::Switch::create();
    if(context.viewer())enableCompatibility();
    try {
        if(!config_.value("external_only",false))load(config_);
    } catch(...) {
        if(resources_)resources_->detach();
        resources_=nullptr;
        context_=nullptr;
        holder_=nullptr;
        throw;
    }
    context.worldRoot()->addChild(holder_);
    if(!preferNativeScene_)ensureCompatibilityLighting();
}

void VoxelSceneFeature::enableCompatibility() {
    if(resources_||!context_||!context_->viewer())return;
    resources_=context_->widget()->voxelSceneResources();
    resources_->attach();
    resources_->setEnabled(enabled_);
    resources_->chart()->matrix=modelToWorld_;
    holder_->addChild(enabled_,vsg::ref_ptr<vsg::MatrixTransform>(resources_->chart()));
    mountCockpitOwnship();
    if(snapshot()) {
        compatibilityOpening_=compatibilityStale_=true;
        synchronizeTerrainQuery();
    }
}

void VoxelSceneFeature::ensureCompatibilityLighting() {
    if(terrainPageRecord_||!context_||!resources_)return;
    auto& context=*context_;
    if(auto* map=context.featureAs<EarthViewFeature>(EarthViewFeature::kId)) {
        render::LightingFrameContext frame{*context.window()->getDevice(),*context.viewer(),context.widget()->view(),
            [widget=context.widget()](auto resource,uint64_t revision) {
                widget->retireLightingResource(std::move(resource),revision);
            }};
        localIrradiance_=std::make_unique<earth::LocalIrradiance>(map->cloudResources(),frame);
        localReflection_=std::make_unique<earth::LocalReflection>(map->cloudResources(),frame);
    }
    pageActivity_=QObject::connect(context.widget(),&gui::VsgQtWidget::lightingActivityChanged,&pagePoll_,[this]{updateDevicePages();});
    pageTimeout_=QObject::connect(&pagePoll_,&QTimer::timeout,context.widget(),[this]{updateDevicePages();});
    pagePoll_.start(130);
    terrainPageRecord_ = QObject::connect(context.widget(), &gui::VsgQtWidget::beforeSceneRecord,
        context.widget(), [this] {
            if((localIrradiance_||localReflection_)&&context_->camera()) {
                rockyenv::AtmosphereState atmosphere;
                if(auto* sky=context_->featureAs<SkyFeature>(SkyFeature::kId))
                    if(const auto* light=sky->currentLightingFrame())
                        atmosphere=light->inLocalFrame(resources_->chart()->matrix);
                const auto world=enabled_?presentedSnapshot():nullptr;
                auto* map=context_->featureAs<EarthViewFeature>(EarthViewFeature::kId);
                if(map) {
                    const auto* look=context_->camera()->viewMatrix.cast<vsg::LookAt>().get();
                    map->setLocalLightingWanted(world&&!world->ocean&&look&&vsg::length(look->eye-look->center)<=320.&&
                        (*map->cloudResources()->reflectionState)[0].y>0.f);
                }
                std::optional<bool> permit;
                const auto requestRefresh=[&] {
                    if(!permit)permit=map&&map->scheduleLocalLighting(true);
                    return *permit;
                };
                if(localIrradiance_)localIrradiance_->update(world,*context_->camera(),atmosphere,requestRefresh);
                if(localReflection_)localReflection_->update(world,*context_->camera(),atmosphere,requestRefresh);
                if(!permit&&map)map->scheduleLocalLighting(false);
            }
        });
}
void VoxelSceneFeature::setLocalLightingResident(bool resident) {
    if(localIrradiance_)localIrradiance_->setResident(resident);
    if(localReflection_)localReflection_->setResident(resident);
}

void VoxelSceneFeature::bindSnapshot(earth::VoxelSceneSnapshotPtr next,nlohmann::json presentation,nlohmann::json equipmentVisuals) {
    if(!context_||!config_.value("external_only",false)||!next)throw std::logic_error("voxel viewport is not a ready read-only consumer");
    const bool first=!external_;
    const bool changed=preferNativeScene_||resources_->needsPreparation(*next);
    modelToWorld_=simcore::geo::makeEnuToWorldMatrix(next->anchor);
    if(first&&preferNativeScene_) {
        compatibilityOpening_=true;
    }
    if(changed)prepare(next,true);
    presentation_=std::move(presentation);
    setEquipmentVisuals(std::move(equipmentVisuals));
    external_=std::move(next);synchronize();
    if(first&&config_.contains("camera_local")) setExternalCamera(config_.at("camera_local"),true);
    if(changed&&!preferNativeScene_&&!context_->viewer()->compileManager)context_->requestCompile();
}

void VoxelSceneFeature::setExternalCamera(const nlohmann::json& camera,bool initial)
{
    if (!context_||!camera.is_object()||config_.value("workspace_navigation",false)||
        (!initial&&camera==config_.value("camera_local",nlohmann::json()))) return;
    const auto handle=context_->camera();
    const auto look=handle?handle->viewMatrix.cast<vsg::LookAt>():nullptr;
    if (!look) return;
    const auto localPoint=[](const nlohmann::json& p) {
        const auto a=p.get<std::array<double,3>>();
        return vsg::dvec3(a[0],a[1],a[2]);
    };
    const auto eye=localPoint(camera.at("eye_m")),target=localPoint(camera.at("target_m"));
    const auto localUp=localPoint(camera.value("up",nlohmann::json::array({0,1,0})));
    if (!std::isfinite(vsg::length(eye))||!std::isfinite(vsg::length(target))||
        !std::isfinite(vsg::length(localUp))||vsg::length(vsg::cross(target-eye,localUp))<1e-6) return;
    look->eye=modelToWorld_*eye;
    look->center=modelToWorld_*target;
    const auto up=modelToWorld_*vsg::dvec4(localUp,0.);
    look->up={up.x,up.y,up.z};
    if (!initial) config_["camera_local"]=camera;
}

void VoxelSceneFeature::setEquipmentVisuals(nlohmann::json data) {
    equipmentVisuals_=std::move(data);
    ++equipmentVisualGeneration_;
}
void VoxelSceneFeature::onDetach(ViewportContext& context) {
    QObject::disconnect(terrainPageRecord_);
    pagePoll_.stop();
    QObject::disconnect(pageActivity_);
    QObject::disconnect(pageTimeout_);
    if(auto* map=context.featureAs<EarthViewFeature>(EarthViewFeature::kId))map->setLocalLightingWanted(false);
    localIrradiance_.reset();
    localReflection_.reset();
    if(legacyOceanSuppressed_)if(auto* ocean=context.featureAs<OceanFeature>(OceanFeature::kId))ocean->setEnabled(legacyOceanWasEnabled_);
    legacyOceanSuppressed_=false;
    if(auto* map=context.featureAs<EarthViewFeature>(EarthView::kId)){map->setSceneOcean({});map->setSceneTerrainQuery(nullptr);}
    terrainQuery_.reset();
    if(holder_) {
        auto& children=context.worldRoot()->children;children.erase(std::remove(children.begin(),children.end(),holder_),children.end());
    }
    if(resources_)resources_->detach();
    preparing_.reset();preparingConfig_=nlohmann::json::object();
    hiddenPresentation_.clear();ownshipId_.clear();presentation_=nlohmann::json::array();
    equipmentVisuals_=nlohmann::json::object();++equipmentVisualGeneration_;
    radioValidation_=nullptr;radioOverlay_=nullptr;
    runtime_.reset();external_.reset();holder_=nullptr;context_=nullptr;resources_=nullptr;
    preferNativeScene_=compatibilityOpening_=compatibilityStale_=false;
}
void VoxelSceneFeature::prepare(earth::VoxelSceneSnapshotPtr pending,bool force,const nlohmann::json* renderConfig) {
    if(preferNativeScene_) {
        compatibilityStale_=true;
        return;
    }
    if(resources_->mountPrepared(snapshot()))radioOverlay_=nullptr;
    resources_->prepare(std::move(pending),environment(*context_),renderConfig?*renderConfig:config_,force);
}

void VoxelSceneFeature::synchronize() {
    const auto snapshot=this->snapshot();
    if(environmentUtc_!=snapshot->utcOrigin) {
        if(auto* sky=context_->featureAs<SkyFeature>(SkyFeature::kId))sky->configure(snapshot->utcOrigin);
        environmentUtc_=snapshot->utcOrigin;
    }
    if(preferNativeScene_)synchronizeRadioValidation(*snapshot,false);
    else synchronizeCompatibility(snapshot);
    if(auto* ocean=context_->featureAs<OceanFeature>(OceanFeature::kId)) {
        if(snapshot->ocean){if(!legacyOceanSuppressed_)legacyOceanWasEnabled_=ocean->enabled();ocean->setEnabled(false);legacyOceanSuppressed_=true;}
        else if(legacyOceanSuppressed_){ocean->setEnabled(legacyOceanWasEnabled_);legacyOceanSuppressed_=false;}
    }
    synchronizeTerrainQuery();
}
void VoxelSceneFeature::synchronizeCompatibility(const earth::VoxelSceneSnapshotPtr& snapshot) {
    ensureCompatibilityLighting();
    if(compatibilityStale_) {
        resources_->prepare(snapshot,environment(*context_),config_,true,compatibilityOpening_);
        if(compatibilityOpening_&&resources_->mountPrepared(snapshot,true))radioOverlay_=nullptr;
        compatibilityOpening_=compatibilityStale_=false;
    }
    if(resources_->synchronize(snapshot))radioOverlay_=nullptr;
    synchronizeRadioValidation(*snapshot,true);
}

void VoxelSceneFeature::synchronizeRadioValidation(const earth::VoxelSceneSnapshot& state,bool mount) {
    using json=nlohmann::json;
    const auto packet=state.scenePresentation.is_object()?state.scenePresentation.value("radio_validation",json()):json();
    const bool valid=packet.is_object()&&packet.value("version",0)==1&&packet.value("tick","")==std::to_string(state.tick)&&
        packet.value("state_revision","")==std::to_string(state.revision)&&
        packet.value("content_revision","")==std::to_string(state.contentRevision);
    const bool unchanged=valid&&radioValidation_.is_object()&&
        radioValidation_.at("selection_revision")==packet.at("selection_revision")&&
        radioValidation_.at("content_revision")==packet.at("content_revision")&&radioValidation_.at("mode")==packet.at("mode");
    if(!resources_) {radioValidation_=valid?packet:json();return;}
    auto& children=resources_->chart()->children;
    if (!unchanged && radioOverlay_) {
        children.erase(std::remove(children.begin(),children.end(),radioOverlay_),children.end());
        radioOverlay_=nullptr;
    }
    radioValidation_=valid?packet:json();
    if (!valid||!mount) return;
    if (!radioOverlay_) {
        auto group=vsg::Group::create();
        const auto point=[](const json& row) {
            const auto v=row.get<std::array<double,3>>();
            return vsg::dvec3(v[0],v[1],v[2]);
        };
        const auto source=point(packet.at("from_m"));
        auto aim=point(packet.at("to_m"));
        std::optional<double> referenceSeaLevel;
        for (const auto& segment:packet.at("overlay")) {
            if (segment.at("kind")!="sea_reflection_incident") continue;
            aim=point(segment.at("to"));
            referenceSeaLevel=aim.y;
            break;
        }
        if (auto beam=makeRadioStudyBeam(state,source,aim,packet.value("beam_hpbw_deg",0.),referenceSeaLevel))
            group->addChild(beam);
        auto pathLines=vsg::Group::create();
        const double markerSize=std::clamp(vsg::length(aim-source)*.008,8.,40.);
        const auto dashes=[](std::vector<vsg::vec3>& points,const vsg::dvec3& a,const vsg::dvec3& b,
            double start,double period,double phase,double duty) {
            const double length=vsg::length(b-a);
            if (length<=0.) return;
            const auto axis=(b-a)/length;
            for (double edge=std::floor(start/period)*period+phase;edge<start+length;edge+=period) {
                const double lo=std::max(edge-start,0.);
                const double hi=std::min(edge+duty-start,length);
                if (hi<=lo) continue;
                points.emplace_back(a+axis*lo);
                points.emplace_back(a+axis*hi);
            }
        };
        for (const auto& segment:packet.at("overlay")) {
            const auto kind=segment.at("kind").get<std::string>();
            const auto a=point(segment.at("from")),b=point(segment.at("to"));
            std::vector<vsg::vec3> points;
            QColor color("#65e0c9");
            float width=3.f;
            if (kind=="reference"||kind=="air_ground_reference"||kind=="sea_direct_reference"||
                kind=="sea_reflection_outgoing") {
                color=kind=="sea_reflection_outgoing"?QColor("#f2ad68"):QColor("#becfdf");
                const double period=std::max(1.,vsg::length(b-a)/28.);
                dashes(points,a,b,0.,period,0.,period*.55);
            } else if (kind=="marker"||kind=="crest"||kind=="sea_reflection_point") {
                color=kind=="crest"?QColor("#ffd399"):QColor("#ffa843");
                const double size=kind=="crest"?markerSize*.77:markerSize;
                const vsg::dvec3 x(size,0,0),y(0,size,0),z(0,0,size);
                points={vsg::vec3(a-x),vsg::vec3(a+x),vsg::vec3(a),vsg::vec3(a+y*1.7),
                    vsg::vec3(a-z),vsg::vec3(a+z)};
            } else if (kind=="p840_liquid"||kind=="p838_rain") {
                const bool cloud=kind=="p840_liquid";
                color=cloud?QColor("#5bbbff"):QColor("#e797fa");
                const double period=std::max(1.,vsg::length(aim-source)/24.);
                dashes(points,a,b,vsg::length(a-source),period,cloud?0.:period*.5,period*.45);
                width=4.f;
            } else {
                if (kind=="terrestrial_horizon") color=QColor("#dd93fa");
                if (kind=="p676_gas") {
                    color=QColor("#ade5d9");
                    width=1.f;
                }
                points={vsg::vec3(a),vsg::vec3(b)};
            }
            if (auto line=gui::ViewportKit::makeLineSegments(points,color,{width,true,true})) {
                for (auto& command:line->stateCommands) {
                    if (auto pipeline=command.cast<vsg::BindGraphicsPipeline>())
                        for (auto& pipelineState:pipeline->pipeline->pipelineStates)
                            if (auto depth=pipelineState.cast<vsg::DepthStencilState>()) depth->depthWriteEnable=VK_FALSE;
                }
                pathLines->addChild(line);
            }
        }
        auto paths=vsg::Layer::create();
        paths->binNumber=2;
        paths->child=pathLines;
        group->addChild(paths);
        if (context_->viewer()&&context_->viewer()->compileManager) {
            auto compiled=context_->viewer()->compileManager->compile(group,context_->sceneCompileContexts());
            if (!compiled) throw std::runtime_error("radio validation overlay compile failed: "+compiled.message);
            context_->viewer()->publish(compiled);
        } else context_->requestCompile();
        radioOverlay_=group;
    }
    if (std::find(children.begin(),children.end(),radioOverlay_)==children.end()) resources_->chart()->addChild(radioOverlay_);
}
void VoxelSceneFeature::setCockpitOwnship(const std::string& objectId) {
    if(ownshipId_==objectId)return;
    ownshipId_=objectId;
    mountCockpitOwnship();
}
void VoxelSceneFeature::setPresentationHiddenObjects(std::set<std::string> ids) {
    if(ids==hiddenPresentation_)return;
    hiddenPresentation_=std::move(ids);
    mountCockpitOwnship();
}
void VoxelSceneFeature::mountCockpitOwnship() {
    if(!resources_)return;
    auto ids=hiddenPresentation_;
    if(!ownshipId_.empty())ids.insert(ownshipId_);
    resources_->setHiddenObjects(std::move(ids));
}

bool VoxelSceneFeature::cockpitOwnshipHidden() const { return resources_&&resources_->isHidden(ownshipId_); }

earth::VoxelSceneSnapshotPtr VoxelSceneFeature::presentedSnapshot() const {
    return preferNativeScene_?snapshot():(resources_?resources_->snapshot():nullptr);
}

const earth::VoxelSceneDisplay& VoxelSceneFeature::display() const {
    static const earth::VoxelSceneDisplay empty;
    return resources_?resources_->display():empty;
}

nlohmann::json VoxelSceneFeature::terrainAtlasReuseStats() const { return resources_?resources_->terrainAtlasReuseStats():nlohmann::json::object(); }
nlohmann::json VoxelSceneFeature::terrainDisplayPageStats() const { return resources_?resources_->terrainDisplayPageStats():nlohmann::json::object(); }
nlohmann::json VoxelSceneFeature::staticInstanceStats() const { return resources_?resources_->staticInstanceStats():nlohmann::json::object(); }
nlohmann::json VoxelSceneFeature::localIrradianceStats() const {
    return localIrradiance_?localIrradiance_->stats():nlohmann::json::object();
}
nlohmann::json VoxelSceneFeature::localReflectionStats() const {
    return localReflection_?localReflection_->stats():nlohmann::json::object();
}
uint64_t VoxelSceneFeature::devicePageRevision() const { return resources_?resources_->devicePageRevision():0; }
nlohmann::json VoxelSceneFeature::devicePageStats() const {
    return resources_?resources_->devicePageStats():nlohmann::json::object();
}
nlohmann::json VoxelSceneFeature::geometryPoolStats() const {
    return resources_?resources_->geometryPoolStats():nlohmann::json::object();
}
nlohmann::json VoxelSceneFeature::texturePoolStats() const {
    return resources_?resources_->texturePoolStats():nlohmann::json::object();
}
const nlohmann::json& VoxelSceneFeature::sceneGraphStats() const {
    static const nlohmann::json empty;
    return resources_?resources_->sceneGraphStats():empty;
}
const nlohmann::json& VoxelSceneFeature::gpuPageStats() const {
    static const nlohmann::json empty;
    return resources_?resources_->gpuPageStats():empty;
}

void VoxelSceneFeature::updateDevicePages() {
    if(!resources_)return;
    auto* widget=context_->widget();
    if(resources_->updateView(widget->lightingVisible(),widget->lightingPriority(),
                             config_.value("terrain_lod_error_pixels",.65f),config_.value("cluster_error_pixels",.65f)))
        emit widget->devicePagesChanged();
}

void VoxelSceneFeature::synchronizeTerrainQuery() {
    if(!context_||!snapshot())return;
    auto* map=context_->featureAs<EarthViewFeature>(EarthView::kId);if(!map)return;
    const auto s=snapshot();const bool unified=enabled_&&(s->ocean||std::any_of(s->objects.begin(),s->objects.end(),[](const auto& entry){return bool(entry.second.earth);}));
    if(unified&&!terrainQuery_)terrainQuery_=std::make_shared<SceneTerrainQuery>([this]{return snapshot();});
    if(!unified)terrainQuery_.reset();
    if(unified)map->setGeoAnchor(s->anchor);
    map->setSceneOcean(unified?s->ocean:std::shared_ptr<const earth::VoxelOcean>{});
    map->setSceneTerrainQuery(terrainQuery_);
}
void VoxelSceneFeature::prepareFrame(const FrameTick& tick) {
    if(preparing_&&preparing_->document.wait_for(std::chrono::milliseconds(0))==std::future_status::ready){
        auto definition=preparingConfig_;try{auto document=preparing_->document.get();preparing_.reset();load(definition,&document);}catch(const std::exception& error){preparing_.reset();lastError_=std::string("scene preparation failed: ")+error.what();spdlog::error("{}",lastError_);}
    }
    if(!snapshot()||!enabled_)return;
    try {
        // External simulation time is absolute; editor time advances only
        // while playing. Pausing never accrues wall-clock catch-up debt.
        if(runtime_&&!runtime_->paused()&&config_.value("advance_from_frames",true)) {
            if(tick.simulation_clock)targetSeconds_=tick.elapsed_sec;
            else {
                targetSeconds_=std::max(targetSeconds_,runtime_->snapshot()->timeSeconds());
                targetSeconds_+=std::max(0.,tick.dt_sec)*timeScale_;
            }
            runtime_->advanceTo(targetSeconds_);
        }
    } catch(const std::exception& error) {
        if(runtime_)runtime_->setPaused(true);
        lastError_=error.what();
        spdlog::error("Voxel scene advance failed at tick {}: {}",snapshot()->tick,lastError_);
    }
}

void VoxelSceneFeature::onFrame(ViewportContext&,const FrameTick&) {
    if(!snapshot()||!enabled_)return;
    try {
        synchronize();
        if(!preferNativeScene_&&resources_->needsTerrainBindings(config_)&&environment(*context_).surface) {
            prepare(snapshot(),true);
            synchronize();
        }
    } catch(const std::exception& error) {
        if(runtime_)runtime_->setPaused(true);
        lastError_=error.what();
        spdlog::error("Voxel scene synchronization failed at tick {}: {}",snapshot()->tick,lastError_);
    }
}

void VoxelSceneFeature::updateCompatibilityEnvironment(const FrameTick& tick) {
    if(!snapshot()||!enabled_||!resources_)return;
    try {
        if(preferNativeScene_||compatibilityStale_)synchronizeCompatibility(snapshot());
        auto* sky=context_->featureAs<SkyFeature>(SkyFeature::kId);
        const auto* lighting=sky ? sky->lightingFrame(*context_,tick) : nullptr;
        if(auto* ocean=resources_->ocean()) {
            vsg::dmat4 vp;vsg::dvec3 eye;gui::ViewportKit::cameraMatrices(context_->camera(),vp,eye);
            const auto light=lighting ? lighting->inLocalFrame(resources_->chart()->matrix) : rockyenv::AtmosphereState{};
            ocean->update(*snapshot(),vp*resources_->chart()->matrix,vsg::inverse(resources_->chart()->matrix)*eye,light,
                lighting&&lighting->displayAtmosphere,tick.simulation_clock?tick.elapsed_sec:-1.);
        }
        if(auto* map=context_->featureAs<EarthViewFeature>(EarthView::kId))if(const auto* weather=map->terrainWeather())
            {
                const auto horizon=lighting ? lighting->atmosphere.horizon_color : vsg::vec3(.60f,.72f,.83f);
                const auto zenith=lighting ? lighting->atmosphere.zenith_color : vsg::vec3(.20f,.42f,.72f);
                auto localWeather=*weather;
                if(!map->showsSceneContext()) {
                    // Hidden background weather does not advance. The local
                    // Earth surface still needs this frame's eye and light;
                    // using the stale zero/Earth-centre eye veils it white.
                    localWeather.clouds=false;vsg::dmat4 vp;
                    gui::ViewportKit::cameraMatrices(context_->camera(),vp,localWeather.eye);
                    if(lighting)lighting->apply(localWeather);
                }
                resources_->updateTerrainLighting(localWeather,horizon,zenith,localWeather.displayAtmosphere&&
                                                  config_.value("terrain_atmosphere",true),snapshot()->ocean.get());
            }
    } catch(const std::exception& error) {
        if(runtime_)runtime_->setPaused(true);
        lastError_=error.what();
        spdlog::error("Voxel scene view failed at tick {}: {}",snapshot()->tick,lastError_);
    }
}
void VoxelSceneFeature::setEnabled(bool enabled){enabled_=enabled;if(holder_)holder_->setAllChildren(enabled);if(resources_)resources_->setEnabled(enabled);synchronizeTerrainQuery();}
VSGVP_REGISTER_FEATURE(VoxelSceneFeature);
}
