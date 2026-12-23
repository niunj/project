#include <vsgraysim/render/NativeMountedLight.h>
#include "NativeRadioOverlay.h"
#include "WorldSurfaceBinding.h"
#include <vsgraysim/earth/NativeEarthPick.h>
#include <vsgraysim/adapters/NatureProfile.h>
#include <limits>
#include <vsgraysim/earth/SceneWeather.h>
#include <vsgraysim/render/VoxelTaskScheduler.h>
#include <vsgraysim/earth/NativeEarthViewSession.h>
#include <vsgraysim/earth/VoxelExhaust.h>
#include <vsgraysim/earth/VoxelTerrainQueries.h>

#include <vsgraysim/earth/NativeEarthTileSource.h>
#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/render/NativeEnvironment.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace vsgraysim::earth {
namespace {
using Clock=std::chrono::steady_clock;
using TileSource=std::shared_ptr<render::NativeEarthTileSource>;
using Json=nlohmann::json;

// The two render adapters may have many viewports. Within a process their
// views coalesce identical source opens and read the same immutable tile
// cache, while retaining independent frame visibility and presentation.
class EarthCatalogs {
public:
    TileSource poll(const std::filesystem::path& path,bool& pending,std::string& error) {
        if(path.empty()) {error="Global Earth catalog is not configured";return {};}
        const std::lock_guard lock(mutex_);
        const auto now=Clock::now();
        for(auto& [key,entry]:entries_) {
            if(!entry.opening.valid()||entry.opening.wait_for(std::chrono::seconds(0))!=std::future_status::ready)
                continue;
            try {entry.ready=entry.opening.get();entry.error.clear();}
            catch(const std::exception& failure) {entry.error=failure.what();entry.retryAt=now+std::chrono::seconds(5);}
        }
        std::erase_if(entries_,[&](const auto& item) {
            const auto& entry=item.second;
            return item.first!=path&&!entry.opening.valid()&&entry.source.expired()&&
                now-entry.lastUse>std::chrono::seconds(15);
        });

        auto& entry=entries_[path];
        entry.lastUse=now;
        if(auto source=entry.source.lock())return source;
        if(entry.ready) {
            auto ready=std::move(entry.ready);
            entry.source=ready;
            return ready;
        }
        if(now<entry.retryAt) {error=entry.error;return {};}
        if(!entry.opening.valid()&&std::count_if(entries_.begin(),entries_.end(),[](const auto& item) {
            return item.second.opening.valid();
        })<2) {
            entry.opening=render::VoxelTaskScheduler::shared().submit(render::VoxelTaskScheduler::Kind::Terrain,
                [path]() -> TileSource {return openNativeEarthTileSource(path);});
        }
        pending=true;
        return {};
    }

private:
    struct Catalog {
        std::weak_ptr<render::NativeEarthTileSource> source;
        TileSource ready;
        std::future<TileSource> opening;
        Clock::time_point retryAt{},lastUse{};
        std::string error;
    };

    std::mutex mutex_;
    std::map<std::filesystem::path,Catalog> entries_;
};

auto& earthCatalogs() {static EarthCatalogs catalogs;return catalogs;}

std::array<double,4> nativeAnchor(const simcore::geo::GeoAnchor& anchor) {
    return {anchor.lat_deg,anchor.lon_deg,anchor.alt_m,anchor.heading_deg};
}

render::NativeVoxelView makeView(const NativeEarthCamera& camera,const std::array<double,4>& anchor) {
    if(!camera.width||!camera.height)throw std::invalid_argument("Native Earth view extent must be nonzero");
    const auto chart=render::nativeEarthChart(anchor);
    const auto narrow=[](const render::NativeEarthVector& p){return render::NativeVec3{float(p[0]),float(p[1]),float(p[2])};};
    const auto dot=[&](const auto& a){return a[0]*camera.up[0]+a[1]*camera.up[1]+a[2]*camera.up[2];};
    const auto up=narrow({dot(chart.east),dot(chart.up),dot(chart.south)});
    return render::nativePerspectiveView(narrow(chart.toLocal(camera.eye)),narrow(chart.toLocal(camera.target)),up,
        camera.verticalFovRadians,float(camera.width)/camera.height,float(camera.nearM),float(camera.farM));
}

void copyWorldTime(render::NativeVoxelScene& scene,const VoxelSceneSnapshot& snapshot) {
    scene.revision=snapshot.revision;scene.contentRevision=snapshot.contentRevision;
    scene.tick=snapshot.tick;scene.timeSeconds=snapshot.timeSeconds();
    scene.weather=nativeSceneWeather(snapshot,scene.timeSeconds);
}

uint64_t addRevision(uint64_t seed,uint64_t value) {return seed^(value+0x9e3779b97f4a7c15ULL+(seed<<6)+(seed>>2));}

constexpr size_t maxSceneOutlineLines=render::maxNativeVoxelOverlayLines/2;

struct ReferenceGridKey {
    std::array<double,4> anchor;
    uint64_t contentRevision,groundRevision;
    double centreEast,centreSouth,minor,major;
    bool operator==(const ReferenceGridKey&) const=default;
};

std::vector<render::NativeVoxelOverlayLine> referenceGrid(const VoxelSceneSnapshot& scene,const ReferenceGridKey& key) {
    constexpr int half=16, side=2*half+1;
    std::array<std::optional<render::NativeVec3>,side*side> points;
    std::vector<TerrainHeightProbe> probes(side*side);
    for(int row=0;row<side;++row)for(int column=0;column<side;++column) {
        probes[row*side+column]={key.centreEast+(column-half)*key.minor,
                                key.centreSouth+(row-half)*key.minor,std::nullopt};
    }
    const bool terrain=sampleVoxelTerrainHeights(scene,probes);
    for(size_t i=0;i<probes.size();++i) {
        const auto& p=probes[i];
        if(terrain&&!p.height)continue;
        points[i]=render::NativeVec3{float(p.east),terrain?float(*p.height+.35):.05f,float(p.south)};
    }
    const auto majorInterval=std::max(1l,std::lround(key.major/key.minor));
    const auto majorLine=[&](double centre,int index) {
        return (std::lround(centre/key.minor)+index-half)%majorInterval==0;
    };
    std::vector<render::NativeVoxelOverlayLine> lines;
    lines.reserve(2*side*(side-1));
    const auto append=[&](const auto& from,const auto& to,bool major) {
        if(!from||!to)return;
        constexpr std::array majorColor{.45f,.53f,.69f,.64f},minorColor{.27f,.34f,.46f,.45f};
        lines.push_back({*from,*to,major?majorColor:minorColor,major?1.2f:.8f});
    };
    for(int row=0;row<side;++row)for(int column=0;column<side;++column) {
        const auto index=row*side+column;
        if(column+1<side)append(points[index],points[index+1],majorLine(key.centreSouth,row));
        if(row+1<side)append(points[index],points[index+side],majorLine(key.centreEast,column));
    }
    return lines;
}

void appendPoseTracks(const VoxelSceneSnapshot& scene,std::vector<render::NativeVoxelOverlayLine>& lines) {
    constexpr size_t limitPerObject=256;
    constexpr std::array color{.085f,.72f,.90f,.9f};
    const auto point=[](const VoxelPoseKeyframe& key) {
        return render::NativeVec3{float(key.position.x),float(key.position.y),float(key.position.z)};
    };
    for(const auto& entry:scene.objects) {
        const auto& track=entry.second.poseTrack;
        if(!track||track->size()<2)continue;
        const auto count=std::min({track->size()-1,limitPerObject,maxSceneOutlineLines-lines.size()});
        if(!count)return;
        auto from=point(track->front());
        for(size_t i=1;i<=count;++i) {
            const auto to=point(track->at(i*(track->size()-1)/count));
            if(from!=to)lines.push_back({from,to,color,2.1f});
            from=to;
        }
    }
}

class ObservedTracks {
public:
    void append(const VoxelSceneSnapshot& scene,std::vector<render::NativeVoxelOverlayLine>& lines) {
        const auto stamp=scene.timeSeconds();
        const auto anchor=nativeAnchor(scene.anchor);
        if(stamp<time_||anchor!=anchor_) samples_.clear();
        anchor_=anchor;
        for(auto it=samples_.begin();it!=samples_.end();) {
            if(!scene.objects.contains(it->first)||it->second.back().time<stamp-life_) it=samples_.erase(it);
            else ++it;
        }

        // Read the state already published by the simulation. Changing the
        // overlay never advances the clock or queries collision geometry.
        const auto* rowSet=scene.scenePresentation.is_object()&&
            scene.scenePresentation.value("tick",uint64_t(-1))==scene.tick&&
            scene.scenePresentation.contains("platforms")?&scene.scenePresentation.at("platforms"):nullptr;
        std::map<std::string, const Json*> bindings;
        if(rowSet&&rowSet->is_array()) for(const auto& row:*rowSet)
            if(row.is_object()&&row.contains("scene_object")&&row.at("scene_object").is_string()&&
               row.contains("flight_trail")&&row.at("flight_trail").is_object())
                bindings.emplace(row.at("scene_object").get<std::string>(),&row.at("flight_trail"));
        for(const auto& [id,object]:scene.objects) {
            if(object.role!="target"||!object.parentId.empty()||object.rotor||object.body.motion=="static"||!object.volume)
                continue;
            const auto binding=bindings.find(id);
            const auto option=object.provenance.find("visual_flight_trail");
            const bool authored=option!=object.provenance.end()&&option->is_boolean();
            bool visible=authored?option->get<bool>():bool(object.poseTrack);
            glm::dvec3 mount(0.);
            if(binding!=bindings.end()) {
                const auto& data=*binding->second;
                if(!authored||data.value("configured",false)) visible=data.value("enabled",false);
                if(const auto value=data.find("mount_local_m");value!=data.end()&&value->is_array()&&value->size()==3&&
                   std::all_of(value->begin(),value->end(),[](const auto& component){return component.is_number();}))
                    mount={value->at(0).get<double>(),value->at(1).get<double>(),value->at(2).get<double>()};
            }
            if(!visible) {samples_.erase(id);continue;}
            if(samples_.size()>=64&&!samples_.contains(id))continue;
            const auto position=detail::transformPosition(detail::snapshotPose(object.pose(scene.tick,scene.fixedStep)),mount);
            if(!std::isfinite(position.x)||!std::isfinite(position.y)||!std::isfinite(position.z))continue;
            auto& track=samples_[id];
            bool connected=false;
            if(!track.empty()) {
                const auto dt=stamp-track.back().time;
                const auto distance=glm::length(position-track.back().position);
                if(dt<.08&&distance<25.) continue;
                connected=dt>=.08&&dt<=2.&&distance<=std::max(25.,glm::length(detail::snapshotVector(object.velocity))*dt*2.5+10.);
                if(dt==0.)track.pop_back();
            }
            track.push_back({position,stamp,connected});
            while(track.size()>226||track.front().time<stamp-life_)track.pop_front();
        }
        time_=stamp;
        const auto point=[](const glm::dvec3& p){return render::NativeVec3{float(p.x),float(p.y),float(p.z)};};
        for(const auto& [id,track]:samples_) {
            for(size_t i=1;i<track.size();++i) {
                if(lines.size()>=render::maxNativeVoxelOverlayLines-1024)return;
                const auto& from=track[i-1];
                const auto& to=track[i];
                if(!to.connected||to.time<stamp-life_||glm::length(to.position-from.position)<.02)continue;
                const float alpha=.83f*float(std::clamp(1.-(stamp-to.time)/life_,0.,1.));
                lines.push_back({point(from.position),point(to.position),{.11f,.72f,.96f,alpha},2.f});
            }
        }
    }

private:
    struct Sample {glm::dvec3 position;double time;bool connected;};
    static constexpr double life_=18.;
    std::array<double,4> anchor_{};
    double time_=-1.;
    std::map<std::string,std::deque<Sample>> samples_;
};

}

struct NativeEarthViewSession::State {
    std::filesystem::path catalog;
    Json sky=Json::object();
    Json previewOrigin;
    render::NativeSceneWeather previewWeather;
    bool drawClouds=true,drawOcean=true;
    float oceanHalfExtent=0.f;
    nature::Profile nature;
    std::optional<render::NativeCloudLayer> stratus;
    NativeVoxelPublication publication;
    WorldSurfaceBinding surfaces;
    TileSource tileSource;
    render::NativeEarth globe;
    std::vector<render::NativeEarthSettings::ChartSurface> terrainBoundaries;
    std::vector<render::NativeMountedLight> pointLights;
    std::optional<ReferenceGridKey> gridKey;
    std::vector<render::NativeVoxelOverlayLine> grid;
    std::weak_ptr<const VoxelSceneSnapshot> radioWorld;
    std::vector<render::NativeVoxelOverlayLine> radioLines;
    ObservedTracks tracks;
};

NativeEarthViewSession::NativeEarthViewSession():state_(std::make_unique<State>()) {configure({});}
NativeEarthViewSession::~NativeEarthViewSession()=default;

void NativeEarthViewSession::configure(std::filesystem::path catalog,const Json& sky,const Json& clouds,const Json& ocean) {
    const auto profile=ocean.contains("nature")?adapters::natureProfile(ocean.at("nature")):nature::Profile{};
    // Decode host settings once. Preview values never modify the simulated
    // weather, water volume, or its collision and sensor representation.
    const auto field=[&](const char* name)->const Json* {
        for(const auto* source:{&clouds,&sky})
            if(source->contains(name))return &source->at(name);
        return nullptr;
    };
    auto number=[&](const char* name,float fallback,float lo,float hi) {
        const auto* value=field(name);
        if(!value)return fallback;
        const float v=value->get<float>();
        if(!std::isfinite(v))throw std::invalid_argument("invalid preview weather");
        return std::clamp(v,lo,hi);
    };
    render::NativeSceneWeather preview;
    preview.cloudCover=number("cover",number("cloud_cover",preview.cloudCover,0,1),0,1);
    preview.rainMmHour=number("rain_mm_h",40*number("rain",0,0,1),0,200);
    preview.snowMmHour=number("snow_water_mm_h",8*number("snow",0,0,1),0,30);
    preview.humidity=number("relative_humidity",preview.humidity,0,1);
    preview.visibilityM=number("visibility_m",number("visibility",preview.visibilityM,50,200000),50,200000);
    preview.windSpeedMps=number("wind_speed_mps",number("wind_speed",preview.windSpeedMps,0,75),0,75);
    preview.windAzimuthDegrees=number("wind_azimuth_deg",number("wind_az",preview.windAzimuthDegrees,0,360),0,360);
    preview.cloudBaseM=number("cloud_base_m",number("cumulus_altitude",number("cloud_base",preview.cloudBaseM,50,18000),50,18000),50,18000);
    preview.cloudTopM=number("cloud_top_m",std::max(preview.cloudTopM,preview.cloudBaseM+800),preview.cloudBaseM+1,20000);
    preview.fogHeightM=number("fog_height_m",preview.fogHeightM,10,5000);
    preview.surfaceWetness=number("surface_wetness",0,0,1);
    preview.snowCover=number("snow_cover",0,0,1);
    preview.lightningActivity=number("lightning_activity",0,0,1);
    if(const auto* value=field("overcast"))
        preview.overcast=value->is_boolean()?float(value->get<bool>()):number("overcast",0,0,1);
    const float sheet=number("stratus_altitude",0,0,18000);
    std::vector<render::NativeMountedLight> pointLights;
    if(sky.is_object()&&sky.contains("point_lights")) {
        const auto& entries=sky.at("point_lights");
        if(!entries.is_array()||entries.size()>render::NativeVoxelView::maxPointLights)
            throw std::invalid_argument("invalid number of native point lights");
        for(const auto& entry:entries) {
            const auto position=entry.at("position_m").get<render::NativeVec3>();
            const auto intensity=entry.at("intensity_linear_rgb").get<render::NativeVec3>();
            const float radius=entry.value("radius_m",.08f),range=entry.value("range_m",25.f);
            if(!std::all_of(position.begin(),position.end(),[](float x){return std::isfinite(x);})||
               !std::all_of(intensity.begin(),intensity.end(),[](float x){return std::isfinite(x)&&x>=0.f;})||
               !std::isfinite(radius)||!std::isfinite(range)||radius<=0.f||range<=radius)
                throw std::invalid_argument("invalid native point light");
            pointLights.push_back({entry.value("object",std::string{}),{position,intensity,radius,range}});
        }
    }
    if(!catalog.empty())catalog=std::filesystem::absolute(catalog).lexically_normal();
    if(state_->catalog!=catalog) {
        state_->catalog=std::move(catalog);
        state_->tileSource.reset();
    }
    state_->sky=sky.is_object()?sky:Json::object();
    state_->previewWeather=preview;
    state_->previewOrigin={{"year",state_->sky.value("year",preview.utcDate[0])},
        {"month",state_->sky.value("month",preview.utcDate[1])},{"day",state_->sky.value("day",preview.utcDate[2])},
        {"hours_utc",state_->sky.value("hours_utc",preview.utcHours)},{"time_scale",state_->sky.value("time_scale",1.)}};
    state_->drawClouds=!clouds.is_object()||clouds.value("enabled",true);
    state_->nature=profile;
    state_->drawOcean=!ocean.is_object()||ocean.value("enabled",true);
    state_->oceanHalfExtent=ocean.is_object()?.5f*std::max(0.f,ocean.value("ocean_size",ocean.value("size",0.f))):0.f;
    state_->stratus.reset();
    if(sheet>0 && (sheet>preview.cloudTopM || sheet+400<preview.cloudBaseM))
        state_->stratus=render::NativeCloudLayer{sheet,sheet+400,preview.cloudCover};
    state_->pointLights=std::move(pointLights);
}

bool lateLatchNativeCamera(NativeEarthViewFrame& frame,const NativeEarthCamera& a,const NativeEarthCamera& b) {
    if(!frame.drawable||!frame.navigating||frame.view.section||!frame.view.overlayLines.empty()||
       a.frame!=NativeEarthCameraFrame::EarthFixed||b.frame!=a.frame||a.width!=b.width||a.height!=b.height||
       a.verticalFovRadians!=b.verticalFovRadians||a.nearM!=b.nearM||a.farM!=b.farM)return false;
    auto dist=[](const auto& p,const auto& q){
        return std::hypot(p[0]-q[0],p[1]-q[1],p[2]-q[2]);
    };
    const double range=dist(a.eye,a.target);
    // Small translations only. Do not carry tile selections through a cut,
    // a camera roll or a material change in observer altitude.
    const double limit=std::min(32.,range*.045);
    if(!(range>0. && limit>0. && dist(a.eye,b.eye)<=limit && dist(a.target,b.target)<=limit &&
         dist(a.up,b.up)<.045 && dist(b.eye,b.target)>.95*range))return false;
    const auto pose=makeView(b,frame.scene.anchor);
    frame.view.eye=pose.eye;
    frame.view.viewProjection=pose.viewProjection;
    sortOpticalMedia(frame.view.exhaustMedia,frame.view.eye);
    frame.pendingTiles=true;
    return true;
}

void NativeEarthViewSession::waitForSurfacePrewarm() const {
    state_->surfaces.waitForPrewarm();
}
NativeEarthViewFrame NativeEarthViewSession::prepare(const NativeEarthViewRequest& request) {
    auto& state=*state_;
    NativeEarthViewFrame frame;
    const auto* world=request.snapshot.get();
    const auto anchor=nativeAnchor(world?world->anchor:request.fallbackAnchor);
    frame.scene.anchor=anchor;
    auto camera=request.camera;
    if(!world) {
        frame.scene.timeSeconds=request.simulationSeconds;
        const auto utc=sceneUtc(state.previewOrigin,frame.scene.timeSeconds);
        frame.scene.weather.utcDate={utc.year,utc.month,utc.day};
        frame.scene.weather.utcHours=utc.hours;
    }
    if(camera.frame==NativeEarthCameraFrame::MeanEquatorialOfDate) {
        if(world)copyWorldTime(frame.scene,*world);
        const auto& clock=frame.scene.weather;
        const auto celestial=render::nativeCelestialFrame(clock.utcDate,clock.utcHours);
        camera.eye=celestial.toEarthFixed(camera.eye);
        camera.target=celestial.toEarthFixed(camera.target);
        camera.up=celestial.toEarthFixed(camera.up);
    }
    frame.view=makeView(camera,anchor);
    frame.navigating=request.navigating&&!request.section;
    // Keep the existing residency cut on a short orbit. Repeated budget
    // changes evict pages which the stationary follow-up must upload again.
    if(frame.navigating)frame.view.geometricErrorPixels=1.5f;
    frame.view.nature=request.natureOverride.value_or(state.nature);
    nature::validate(frame.view.nature);
    if(request.waterAppearance&&!request.globeOnly) {
        if(request.waterAppearance->anchor!=anchor)
            throw std::invalid_argument("water appearance belongs to another Earth chart");
        frame.view.waterAppearance=request.waterAppearance;
    }
    frame.view.section=request.section;


    render::NativeEarthSettings settings;
    bool localTerrain=false;
    if(world&&!request.globeOnly) {
        if(frame.view.section&&frame.view.section->object.empty()) {
            const auto first=std::find_if(world->objects.begin(),world->objects.end(),[](const auto& item) {
                return item.second.role!="terrain"&&bool(item.second.volume);
            });
            if(first!=world->objects.end())frame.view.section->object=first->first;
        }
        auto& publication=request.publication?*request.publication:state.publication;
        frame.scene=publication.update(request.snapshot,
            frame.view.section?std::string_view(frame.view.section->object):std::string_view{});
        frame.publication=publication.stats();
        state.surfaces.apply(frame,request);
        if(request.imagery&&!request.section) {
            // Work on the private presentation copy, never on the immutable
            // publication consumed by physics, sensors or another camera.
            frame.imagery=request.imagery->apply(frame.scene,frame.view,camera.width,camera.height,
                true,request.imageryBudgetBytes);
        }
        frame.drawable=true;
        if(request.includeGlobalContext) {
            auto* shared=request.sharedTerrain;
            if(shared&&shared->snapshot.lock()==request.snapshot)settings=shared->settings;
            else {
                settings=nativeEarthSurroundingTerrain(*world,state.terrainBoundaries);
                if(shared)*shared={request.snapshot,settings};
            }
            state.terrainBoundaries=settings.localTerrain;
            if(frame.imagery&&!request.section) {
                if(request.imagery)request.imagery->configureBackdrop(settings);
                else state.surfaces.configureBackdrop(settings);
            }
        }
        for(const auto& [id,object]:world->objects) {
            (void)id;
            if(object.role!="terrain"||object.surface().indices().empty())continue;
            localTerrain=true;
            frame.groundRevision=addRevision(frame.groundRevision,object.surface().revision);
        }
    } else if(world)copyWorldTime(frame.scene,*world);
    if(!request.globeOnly)render::appendNativeLights(frame.view,frame.scene,state.pointLights);

    if(request.globeOnly||(request.includeGlobalContext&&(!localTerrain||!settings.localTerrain.empty()))) {
        if(!state.tileSource)state.tileSource=earthCatalogs().poll(state.catalog,frame.pendingTiles,frame.terrainError);
        if(state.tileSource) {
            const render::NativeEarthView earthView{frame.view.viewProjection,frame.view.eye,
                camera.height,camera.verticalFovRadians};
            settings.voxelColumns=request.voxelColumns&&frame.view.traceSolidVoxels;
            settings.activationBudget=frame.navigating?12:96;
            state.globe.setGroup(request.terrainGroup);
            frame.tiles=state.globe.append(frame.scene,*state.tileSource,earthView,settings);
            frame.pendingTiles|=frame.tiles->requests>0||frame.tiles->residentFallbacks>0||frame.tiles->deferredSplits>0;
            frame.groundRevision=addRevision(frame.groundRevision,state.tileSource->generation());
            frame.drawable|=frame.tiles->tiles>0||!frame.pendingTiles;
        }
    }
    if(!frame.drawable)return frame;

    if(frame.imagery) {
        frame.pendingTiles|=frame.imagery->pendingPages!=0;
        if(frame.imagery->failedPages&&frame.terrainError.empty())
            frame.terrainError="terrain imagery unavailable, retaining resident cover";
    }
    if(!state.drawOcean)frame.scene.ocean.reset();
    else if(frame.scene.ocean)frame.view.minimumOceanRenderHalfExtentM=state.oceanHalfExtent;
    const bool authored=world&&world->weather.enabled;
    if(!authored) {
        const auto clock=frame.scene.weather;
        frame.scene.weather=state.previewWeather;
        frame.scene.weather.utcDate=clock.utcDate;
        frame.scene.weather.utcHours=clock.utcHours;
    }
    auto atmosphere=render::nativeEnvironmentInput(frame.scene,state.sky.value("exposure",1.f));
    atmosphere.aerosolTurbidity=state.sky.value("turbidity",atmosphere.aerosolTurbidity);
    atmosphere.drawClouds=state.drawClouds;
    atmosphere.hasPublishedCloud=world && world->publishedCloud && !request.globeOnly;
    atmosphere.planetaryContext=frame.tiles.has_value();
    const auto& eye=camera.eye;
    atmosphere.observerHeightM=float(simcore::geo::nativegeo::ecefToGeodetic(eye[0],eye[1],eye[2]).z);
    if(authored)atmosphere.windTravelEastNorthM=world->weather.windTravel(frame.scene.timeSeconds);
    else {
        atmosphere.authoredOvercast=false;
        if(state.stratus)atmosphere.additionalCloudLayers.push_back(*state.stratus);
    }
    render::applyNativeEnvironment(frame.view,render::evaluateNativeEnvironment(atmosphere));
    if(world && frame.view.clouds && !request.globeOnly)frame.view.publishedCloud=world->publishedCloud;
    if(world&&!request.globeOnly&&atmosphere.observerHeightM<30000.f) {
        const auto& overlays=request.overlays;
        if(overlays.referenceGrid) {
            if(!std::isfinite(overlays.minorStepM)||!std::isfinite(overlays.majorStepM))
                throw std::invalid_argument("invalid native reference grid spacing");
            const double minor=std::clamp(overlays.minorStepM,.1f,10000.f);
            const double major=std::clamp(double(overlays.majorStepM),minor,100000.);
            const ReferenceGridKey key{anchor,world->contentRevision,frame.groundRevision,
                std::round(frame.view.eye[0]/minor)*minor,std::round(frame.view.eye[2]/minor)*minor,minor,major};
            if(state.gridKey!=key) {
                state.grid=referenceGrid(*world,key);
                state.gridKey=key;
            }
            frame.view.overlayLines=state.grid;
        }
        if(overlays.poseTracks)appendPoseTracks(*world,frame.view.overlayLines);
        if(overlays.observedTracks)state.tracks.append(*world,frame.view.overlayLines);
        if(const auto* packet=radioPresentation(*world)) {
            // Panning and paused redraws can reuse the terrain-clipped envelope.
            if(state.radioWorld.lock()!=request.snapshot) {
                std::vector<render::NativeVoxelOverlayLine> lines;
                appendRadioOverlay(*world,lines);
                state.radioLines=std::move(lines);
                state.radioWorld=request.snapshot;
            }
            auto& out=frame.view.overlayLines;
            const auto available=render::maxNativeVoxelOverlayLines-std::min(out.size(),render::maxNativeVoxelOverlayLines);
            out.insert(out.end(),state.radioLines.begin(),state.radioLines.begin()+std::min(available,state.radioLines.size()));
            for(const auto& [key,value]:packet->items())
                if(key!="overlay"&&key!="options"&&key!="from_m"&&key!="to_m"&&key!="geometry_prepare_ms")
                    frame.radioValidation[key]=value;
        }
    }
    if(world&&!request.globeOnly) {
        frame.view.exhaustMedia=sampleVoxelExhaust(*world);
        sortOpticalMedia(frame.view.exhaustMedia,frame.view.eye);
    }
    return frame;
}

std::optional<render::NativeVoxelQueryRay> nativeEarthPickRay(
    const NativeEarthViewFrame& frame,const NativeEarthCamera& camera,double x,double y) {
    if(x<0.||x>1.||y<0.||y>1.||!std::isfinite(x)||!std::isfinite(y)||!camera.width||!camera.height)return std::nullopt;
    const auto& matrix=frame.view.viewProjection;
    const auto unit=[](const render::NativeVec3& v) {
        const auto length=std::hypot(v[0],v[1],v[2]);
        return render::NativeVec3{v[0]/length,v[1]/length,v[2]/length};
    };
    const auto ndc=[](double n,uint32_t size) {
        return float(2.*(std::min(uint32_t(n*size),size-1)+.5)/size-1.);
    };
    const auto forward=unit({matrix[3],matrix[7],matrix[11]});
    const auto right=unit({matrix[0],matrix[4],matrix[8]});
    const auto down=unit({matrix[1],matrix[5],matrix[9]});
    const float scale=std::tan(camera.verticalFovRadians*.5f);
    const float h=ndc(x,camera.width)*scale*float(camera.width)/float(camera.height);
    const float v=ndc(y,camera.height)*scale;
    render::NativeVec3 direction{};
    for(size_t i=0;i<3;++i)direction[i]=forward[i]+h*right[i]+v*down[i];
    const float cosine=1.f/std::hypot(direction[0],direction[1],direction[2]);
    for(auto& component:direction)component*=cosine;
    return render::NativeVoxelQueryRay{frame.view.eye,direction,float(camera.nearM/cosine),float(camera.farM/cosine)};
}

std::optional<render::NativeVoxelQueryHit> pickNativeEarthSolid(
    const NativeEarthViewFrame& frame,const NativeEarthCamera& camera,double x,double y) {
    if(!frame.view.traceSolidVoxels)return {};
    const auto ray=nativeEarthPickRay(frame,camera,x,y);
    if(!ray)return {};
    std::optional<render::NativeVoxelQuerySection> section;
    if(frame.view.section)if(const auto* target=render::nativeSectionTarget(frame.scene,*frame.view.section)) {
        const auto plane=render::nativeSectionPlane(*target,*frame.view.section);
        section=render::NativeVoxelQuerySection{target->object,{plane[0],plane[1],plane[2]},plane[3],frame.view.section->occupancy};
    }
    return render::nativeQuerySolid(frame.scene,*ray,section,frame.solidFallbackObjects);
}

}
