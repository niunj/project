#include "VoxelVisualRegion.h"
#include <vsgraysim/engine/Resources.h>
#include <vsgraysim/asset_runtime/Budget.h>
#include <vsgraysim/asset_runtime/File.h>
#include <vsgraysim/voxel/Snapshot.h>
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/world/WorldAssets.h>
#include <vsgraysim/earth/NativeSnapshotMath.h>
#include <vsgraysim/earth/VoxelLiveArchive.h>
#include <vsgraysim/earth/VoxelScenePackage.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include "VoxelTerrain.h"
#include "VoxelSensorMaterials.h"
#include "ScientificMaterial.h"
#include "VoxelModelWorker.h"
#include <vsgraysim/earth/SceneTasks.h>
#include <vsgraysim/task_runtime/InstanceTasks.h>
#include "VoxelTerrainPhysics.h"
#include "VoxelModelVoxelizer.h"
#include "VoxelDynamics.h"
#include "VoxelVisualSubdivision.h"
#include <vsgraysim/adapters/PhysicsVersion.h>
#include <vsgraysim/earth/VoxelSpatialMath.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <thread>
#include <mutex>
#include <deque>

namespace vsgraysim::earth {
namespace {
using json=nlohmann::json;namespace fs=std::filesystem;
constexpr uint64_t maxTick=voxel::Version::limit;
constexpr size_t maxObjects=asset::SceneBudget::objects,maxEvents=65536,maxSceneCells=16'000'000,maxSceneVertices=8'000'000;
uint64_t integer(const json& j,uint64_t maximum,const char* name) {
    if(!j.is_number_integer()||j.get<double>()<0||j.get<double>()>maximum)
        throw std::invalid_argument(std::string("invalid ")+name);
    return j.get<uint64_t>();
}
double number(const json& j,double lo,double hi,const char* name) {
    const double value=j.get<double>();
    if(!std::isfinite(value)||value<lo||value>hi)throw std::invalid_argument(std::string("invalid ")+name);
    return value;
}
json utcOrigin(const json& j) {
    const int year=int(integer(j.value("year",2026),9999,"UTC year"));
    const int month=int(integer(j.value("month",9),12,"UTC month"));
    const int day=int(integer(j.value("day",10),31,"UTC day"));
    const double hours=number(j.value("hours_utc",4.),0,std::nextafter(24.,0.),"UTC hours");
    const bool leap=year%4==0&&(year%100!=0||year%400==0);
    const int lengths[]={31,leap?29:28,31,30,31,30,31,31,30,31,30,31};
    if(year<1900||year>2200||month<1||day<1||day>lengths[month-1])throw std::invalid_argument("invalid UTC calendar date (supported years 1900..2200)");
    return {{"year",year},{"month",month},{"day",day},{"hours_utc",hours},
        {"time_scale",number(j.value("time_scale",1.),0,3600,"UTC time scale")}};
}
glm::dvec3 triple(const json& j,const char* name) {
    if(!j.is_array()||j.size()!=3)throw std::invalid_argument(std::string("invalid ")+name);
    return {number(j[0],-1e8,1e8,name),number(j[1],-1e8,1e8,name),number(j[2],-1e8,1e8,name)};
}
json visualPaint(const json& command) {
    const auto low=triple(command.at("min_m"),"paint minimum");
    const auto high=triple(command.at("max_m"),"paint maximum");
    for(size_t axis=0;axis<3;++axis)if(low[axis]>=high[axis])
        throw std::invalid_argument("empty visual material paint region");
    const auto color=triple(command.at("color_srgb"),"paint sRGB color");
    for(size_t axis=0;axis<3;++axis)if(color[axis]<0.||color[axis]>1.)
        throw std::invalid_argument("paint sRGB color must be in [0,1]");
    return {{"min_m",{low.x,low.y,low.z}},{"max_m",{high.x,high.y,high.z}},
        {"color_srgb",{color.x,color.y,color.z}},
        {"roughness",number(command.value("roughness",.65),0.,1.,"paint roughness")},
        {"metalness",number(command.value("metalness",0.),0.,1.,"paint metalness")}};
}

std::shared_ptr<const VoxelTerrain> voxelBoolean(const VoxelTerrain& current,const json& command) {
    const auto operation=command.at("operation").get<std::string>();
    if(operation!="union"&&operation!="subtract"&&operation!="intersect")
        throw std::invalid_argument("unknown voxel Boolean operation");
    const auto shape=command.at("shape");
    const auto type=shape.at("type").get<std::string>();
    const auto centre=triple(shape.at("center_m"),"voxel Boolean centre");
    const auto radius=type=="sphere"?number(shape.at("radius_m"),1.e-8,1.e8,"voxel Boolean radius"):0.;
    const auto half=type=="box"?triple(shape.at("half_extent_m"),"voxel Boolean half extent"):
        glm::dvec3(radius,radius,radius);
    if(half.x<=0.||half.y<=0.||half.z<=0.)throw std::invalid_argument("invalid voxel Boolean shape");
    voxel::Volume volume(current.grid(),current.cells());
    const auto op=operation=="union"?voxel::Operation::Union:
        operation=="subtract"?voxel::Operation::Subtract:voxel::Operation::Intersect;
    if(!volume.edit(op,type=="sphere"?voxel::Shape::Sphere:voxel::Shape::Box,centre,half))return {};
    return VoxelTerrain::fromPages(volume.grid(),volume.cells(),current.strict,current.appearance());
}
std::string identity(const json& j) {
    const auto value=j.get<std::string>();
    if(value.empty()||value.size()>128||value=="__earth_surface"||value.find_first_of("\r\n\t")!=value.npos)
        throw std::invalid_argument("invalid voxel object id");
    return value;
}
json material(const json& source) {return normalizeVoxelMaterial(source);}

glm::dmat4 pose(const json& object) {
    auto position=triple(object.value("position_m",json::array({0,0,0})),"position_m");
    auto rotation=triple(object.value("rotation_deg",json::array({0,0,0})),"rotation_deg");
    return spatial::translation(position)*spatial::rotation(simcore::bodyHeading(rotation.y,rotation.x,rotation.z));
}
json matrixJson(const glm::dmat4& matrix) {
    auto values=json::array();for(int c=0;c<4;++c)for(int r=0;r<4;++r)values.push_back(matrix[c][r]);return values;
}
glm::dmat4 matrix(const json& j) {
    if(!j.is_array()||j.size()!=16)throw std::invalid_argument("pose matrix requires 16 values");
    glm::dmat4 m;for(int c=0;c<4;++c)for(int r=0;r<4;++r)m[c][r]=number(j[c*4+r],-1e8,1e8,"pose matrix");
    for(int c=0;c<4;++c)if(std::abs(m[c][3]-(c==3?1.:0.))>1e-10)throw std::invalid_argument("non-affine voxel pose");
    glm::dvec3 axis[3];for(int c=0;c<3;++c)axis[c]={m[c][0],m[c][1],m[c][2]};
    for(int a=0;a<3;++a)for(int b=0;b<3;++b)
        if(std::abs(glm::dot(axis[a],axis[b])-(a==b?1.:0.))>1e-8)throw std::invalid_argument("voxel pose must be a rigid rotation");
    if(glm::dot(glm::cross(axis[0],axis[1]),axis[2])<.999999)throw std::invalid_argument("reflected voxel pose");
    return m;
}
struct TrackSample {
    glm::dmat4 pose;
    glm::dvec3 velocity{}, angularVelocity{};
};
TrackSample samplePoseTrack(const VoxelSceneObject& object,double seconds) {
    const auto& frames=*object.poseTrack;
    const auto hold=[](const VoxelPoseKeyframe& key){
        return TrackSample{spatial::translation(key.position)*spatial::rotation(key.rotation)};
    };
    if(seconds<frames.front().seconds)return hold(frames.front());
    const auto next=std::upper_bound(frames.begin(),frames.end(),seconds,
        [](double t,const VoxelPoseKeyframe& key){return t<key.seconds;});
    if(next==frames.end()) {
        const auto& end=frames.back();
        if(!end.loiterRadius)return hold(end);
        const auto& previous=frames[frames.size()-2];
        auto tangent=end.position-previous.position;
        tangent.y=0.;
        const double length=glm::length(tangent);
        const double speed=length/(end.seconds-previous.seconds);
        tangent/=length;
        const glm::dvec3 right{-tangent.z,0.,tangent.x};
        const double rate=speed/end.loiterRadius;
        const double angle=std::remainder(rate*(seconds-end.seconds),2.*glm::pi<double>());
        const double s=std::sin(angle),c=std::cos(angle);
        const auto position=end.position+end.loiterRadius*(s*tangent+(1.-c)*right);
        const auto rotation=spatial::rotation(-angle,glm::dvec3{0.,1.,0.})*spatial::rotation(end.rotation);
        return {spatial::translation(position)*rotation,speed*(c*tangent+s*right),{0.,-rate,0.}};
    }
    const auto& before=*std::prev(next);
    const double duration=next->seconds-before.seconds;
    const double u=(seconds-before.seconds)/duration;
    const auto translation=before.position*(1.-u)+next->position*u;
    const auto rotation=simcore::interpolateBodyRotation(before.rotation,next->rotation,u);
    // Mounted parts consume angular velocity in the scene frame (omega x offset).
    const auto angular=simcore::bodyAngularVelocity(before.rotation,next->rotation,duration);
    return {spatial::translation(translation)*spatial::rotation(rotation),(next->position-before.position)/duration,angular};
}
glm::dmat4 environmentalPose(const VoxelSceneSnapshot& scene,const VoxelSceneObject& object,double seconds,const TrackSample* prediction=nullptr){
    auto pose=prediction?prediction->pose:samplePoseTrack(object,seconds).pose;
    const auto bounds=object.localBounds();
    const auto extent=bounds.max-bounds.min;
    double roll=0.,pitch=0.;
    using D=glm::dvec3;
    if(object.motionResponse==VoxelMotionResponse::Waves&&scene.ocean){
        const auto& ocean=*scene.ocean;
        const auto center=(bounds.min+bounds.max)*.5;
        const auto world=pose*center;
        if(!ocean.contains(world.x,world.z))return pose;
        const double halfX=std::max(.5,extent.x*.33),halfZ=std::max(.5,extent.z*.33);
        const auto height=[&](const D& offset){
            const auto p=pose*(center+offset);
            const double datum=ocean.meanSurface(p.x,p.z).x;
            double sum=0.;
            for(double delay:{0.,.26,.58})sum+=ocean.surface(p.x,p.z,seconds-delay,false).height-datum;
            return sum/3.;
        };
        const double left=height({-halfX,0,0}),right=height({halfX,0,0});
        const double aft=height({0,0,-halfZ}),fore=height({0,0,halfZ});
        pose[3][1]+=.20*(left+right+aft+fore);
        roll=.11*std::tanh((right-left)/(2.*halfX*.11));
        pitch=-.085*std::tanh((fore-aft)/(2.*halfZ*.085));
    }else if(object.motionResponse==VoxelMotionResponse::Gusts&&scene.weather.enabled){
        const auto weather=scene.weather.sample(std::max(0.,seconds));
        const auto drift=scene.weather.windTravel(std::max(0.,seconds));
        const auto gust=[&](const D& offset){
            auto p=pose*offset;
            p.x-=drift[0];p.z+=drift[1];
            return .55*std::sin(.026*p.x+.017*p.z+.023*p.y+1.6*seconds)
                +.29*std::sin(-.081*p.x+.054*p.z+2.9*seconds+.6)
                +.16*std::cos(.14*p.x+.10*p.z+4.3*seconds);
        };
        const double wind=std::min(1.,weather.windSpeed/18.);
        const double dx=std::max(2.,extent.x*.4),dz=std::max(2.,extent.z*.4);
        const double energy=wind*(.78+.22*weather.precipitation());
        pose[3][1]+=.85*energy*gust({});
        roll=.076*energy*(gust({dx,0,0})-gust({-dx,0,0}));
        pitch=-.042*energy*(gust({0,0,dz})-gust({0,0,-dz}));
    }
    return pose*spatial::rotation(roll,D{0,0,1})*spatial::rotation(pitch,D{1,0,0});
}
void applyEnvironment(const VoxelSceneSnapshot& scene,const VoxelSceneObject& object,double time,TrackSample& sample) {
    const double lead=std::min(.01,scene.fixedStep*.5);
    const auto left=samplePoseTrack(object,time-lead), right=samplePoseTrack(object,time+lead);
    const auto base=glm::dmat3(sample.pose);
    sample.pose=environmentalPose(scene,object,time,&sample);
    const auto before=environmentalPose(scene,object,time-lead,&left);
    const auto after=environmentalPose(scene,object,time+lead,&right);
    // Difference only the local disturbance. The analytic trajectory already
    // supplies the correct one-sided velocity and turn rate at a waypoint.
    sample.velocity.y+=((after[3][1]-right.pose[3][1])-(before[3][1]-left.pose[3][1]))/(2.*lead);
    const auto a=glm::quat_cast(glm::transpose(glm::dmat3(left.pose))*glm::dmat3(before));
    const auto b=glm::quat_cast(glm::transpose(glm::dmat3(right.pose))*glm::dmat3(after));
    sample.angularVelocity+=base*simcore::bodyAngularVelocity(a,b,2.*lead);
}
void synchronizePoseTracks(VoxelSceneSnapshot& scene,tasks::InstanceTasks* executor=nullptr) {
    const double time=scene.timeSeconds();
    auto commit=[&](VoxelSceneObject& object,const TrackSample& sample) {
        object.basePose=sample.pose;
        object.motionOriginTick=scene.tick;
        object.velocity=sample.velocity;
        object.angularVelocity=sample.angularVelocity;
    };
    if(!executor) {
        for(auto& [id,object]:scene.objects)if(object.poseTrack) {
            auto sample=samplePoseTrack(object,time);
            if(object.motionResponse!=VoxelMotionResponse::None)applyEnvironment(scene,object,time,sample);
            commit(object,sample);
        }
        return;
    }
    // Workers may read the candidate, but only the scene owner writes poses.
    std::vector<VoxelSceneObject*> tracks;
    std::vector<size_t> responses;
    for(auto& [id,object]:scene.objects)if(object.poseTrack) {
        if(object.motionResponse!=VoxelMotionResponse::None)responses.push_back(tracks.size());
        tracks.push_back(&object);
    }
    std::vector<TrackSample> samples(tracks.size());
    executor->run(tasks::Stage::Motion,tracks.size(),[&](size_t i){
        samples[i]=samplePoseTrack(*tracks[i],time);
    });
    executor->run(tasks::Stage::Environment,responses.size(),[&](size_t k){
        const auto i=responses[k];
        applyEnvironment(scene,*tracks[i],time,samples[i]);
    });
    for(size_t i=0;i<tracks.size();++i)commit(*tracks[i],samples[i]);
}
bool staticStructure(const VoxelSceneObject& o) {
    return o.role=="structure" && o.body.motion=="static" && !o.earth;
}
void budgets(VoxelSceneSnapshot& scene) {
    asset::SceneBudget::count(scene.objects);
    for(const auto& [id,object]:scene.objects)
        if(object.poseTrack&&(object.body.motion!="prescribed"||object.earth||object.rotor||object.body.fracture))
            throw std::invalid_argument("pose_track requires a prescribed non-fracturing mesh or volume: "+id);
    for(const auto& [id,part]:scene.objects)if(part.rotor) {
        const auto carrier=scene.objects.find(part.rotor->carrier);
        if(carrier==scene.objects.end()||carrier->second.rotor||carrier->second.earth||
           part.earth||part.body.motion!="prescribed")
            throw std::invalid_argument("rotor_drive requires a prescribed rotor and a non-rotor model carrier: "+id);
        if(part.body.fracture)
            throw std::invalid_argument("rotor_drive cannot fracture the driven rotor itself: "+id);
    }
    synchronizePoseTracks(scene);
    synchronizeVoxelRotorPoses(scene);
    size_t cells=0,vertices=0,earthBytes=0,modelBytes=0,structureBytes=0,structureVertices=0;
    std::set<const VoxelEarthPatch*> patches;
    std::set<const EarthSurfaceSnapshot*> imagerySurfaces;
    for(auto& [id,o]:scene.objects) {
        refreshVoxelEarthObject(o);
        const auto& surface=o.surface();
        cells+=o.volume->cellCount();vertices+=surface.vertices().size();
        // Instances of the same immutable surface share its CPU imagery.
        // Static structures in a detailed region and the deployed vehicles have
        // separate budgets. Their physical cells still share a single hard cap.
        const bool structure=staticStructure(o);
        if(structure)structureVertices+=surface.vertices().size();
        if(imagerySurfaces.insert(&surface).second)
            (o.earth ? earthBytes : structure ? structureBytes : modelBytes)+=surface.imagery_rgba.size();
        if(modelBytes>128ULL*1024*1024 || structureBytes>128ULL*1024*1024)
            throw std::invalid_argument("voxel scene exceeds 128 MiB model or structure imagery budget at "+id+
                " ("+std::to_string(modelBytes)+", "+std::to_string(structureBytes)+" bytes)");
        if(o.earth&&patches.insert(o.earth.get()).second)earthBytes+=o.earth->residentBytes();
        if(earthBytes>128ULL*1024*1024)throw std::invalid_argument("voxel scene exceeds 128 MiB Earth height/imagery budget");
        if(!o.collision)o.collision=std::make_shared<VoxelTerrainPhysics>(o.volume);
        if(cells>maxSceneCells||vertices-structureVertices>maxSceneVertices||structureVertices>maxSceneVertices)throw std::invalid_argument(
            "voxel scene exceeds cell/mesh budget at "+id+": "+std::to_string(cells)+
            " cells, "+std::to_string(vertices)+" surface vertices");
        if(o.motionOriginTick>scene.tick)throw std::invalid_argument("motion epoch is in the future");
        matrix(matrixJson(o.pose(scene.tick,scene.fixedStep)));
        if(o.earth&&o.body.motion=="static"&&o.parentId.empty())for(int c=0;c<4;++c)for(int r=0;r<4;++r)
            if(std::abs(o.basePose[c][r]-(c==r?1.:0.))>1e-10)throw std::invalid_argument("georeferenced Earth roots must stay in the scene chart; change geo_anchor and reload data to relocate the working set");
        if(o.body.motion=="static"&&(glm::length(o.velocity)>0||glm::length(o.angularVelocity)>0))throw std::invalid_argument("static voxel body has velocity");
        if(o.body.motion=="dynamic"&&o.motionOriginTick!=scene.tick)throw std::invalid_argument("dynamic voxel pose must be at the current tick");
    }
}
using Cache=std::map<std::string,std::shared_ptr<const VoxelTerrain>>;
using EarthPatches=std::map<std::string,std::shared_ptr<const VoxelEarthPatch>>;
VoxelSceneObject objectImpl(const json& j,const fs::path& directory,Cache& cache,uint64_t tick,bool checkpoint,const simcore::geo::GeoAnchor& anchor,const EarthPatches& patches={},const json& appearances=json::object(),const json& policy=json::object(),
                       std::shared_ptr<const VoxelTerrain> liveVolume={}) {
    VoxelSceneObject result;result.id=identity(j.at("id"));result.role=j.value("role",std::string("target"));
    if(result.role!="target"&&result.role!="terrain"&&result.role!="structure")throw std::invalid_argument("unknown voxel object role");
    result.material=material(j.value("material",json::object()));result.basePose=checkpoint?matrix(j.at("base_pose")):pose(j);
    result.velocity=triple(j.value("velocity_mps",json::array({0,0,0})),"velocity_mps");
    result.angularVelocity=triple(j.value("angular_velocity_rad_s",json::array({0,0,0})),"angular velocity");
    result.motionOriginTick=checkpoint?integer(j.at("motion_origin_tick"),tick,"motion origin tick"):tick;
    if(checkpoint) {
        if(liveVolume)result.volume=std::move(liveVolume);
        else {
        const auto& volume=j.at("volume");
        if(volume.contains("surface_appearance_ref")) {
            const auto reference=identity(volume.at("surface_appearance_ref"));
            auto found=cache.find("appearance:"+reference);
            if(found==cache.end()){
                auto appearance=decodeVoxelSurfaceAppearance(appearances.at(reference),volume.at("cell_size_m").get<double>());
                result.volume=VoxelTerrain::decodeVolume(volume,std::move(appearance));
                cache["appearance:"+reference]=result.volume;
            }else result.volume=VoxelTerrain::decodeVolume(volume,found->second->appearance());
        } else result.volume=VoxelTerrain::decodeVolume(volume);
        }
        result.provenance=j.value("provenance",json::object());
        if(j.contains("earth_patch_ref"))result.earth=patches.at(j.at("earth_patch_ref").get<std::string>());
        else if(j.contains("earth_patch"))result.earth=VoxelEarthPatch::decode(j.at("earth_patch"));
        if(result.earth)result.terrainMode=j.at("terrain_mode").get<std::string>();
        validateVoxelBody(result,j,true);return result;
    }
    const auto& source=j.at("source");const auto type=source.at("type").get<std::string>();
    result.provenance=source;auto cacheKey=source.dump();
    if(type=="mesh") {
        VoxelModelConfig config;
        auto path=fs::path(source.at("path").get<std::string>());if(path.is_relative())path=directory/path;
        path=fs::weakly_canonical(path);if(!fs::is_regular_file(path))throw std::invalid_argument("missing voxel asset: "+path.string());
        result.provenance["path"]=path.string();result.provenance["size_bytes"]=fs::file_size(path);
        result.provenance["modified_time"]=fs::last_write_time(path).time_since_epoch().count();
        const auto resolved=fs::weakly_canonical(voxelMeshSourcePath(path.string()));
        if (resolved!=path) {
            result.provenance["resolved_path"]=resolved.string();
            result.provenance["resolved_size_bytes"]=fs::file_size(resolved);
            result.provenance["resolved_modified_time"]=fs::last_write_time(resolved).time_since_epoch().count();
        }
        if (source.contains("display_glass_map")) {
            const auto& mask=source.at("display_glass_map");
            auto maskPath=fs::path(mask.at("path").get<std::string>());
            if (maskPath.is_relative()) maskPath=directory/maskPath;
            maskPath=fs::weakly_canonical(maskPath);
            if (!fs::is_regular_file(maskPath)) throw std::invalid_argument("missing display glass mask: "+maskPath.string());
            config.displayGlass=VoxelDisplayGlassConfig{
                maskPath.string(),uint32_t(integer(mask.at("material_id"),65535,"display glass material ID")),
                float(number(mask.at("transmission"),0,1,"display glass transmission")),
                float(number(mask.at("roughness"),.04,1,"display glass roughness"))};
            auto& provenance=result.provenance["display_glass_map"];
            provenance["path"]=maskPath.string();
            provenance["size_bytes"]=fs::file_size(maskPath);
            provenance["modified_time"]=fs::last_write_time(maskPath).time_since_epoch().count();
        }
        config.maxDimension=int(integer(source.value("max_dimension",64),512,"max dimension"));
        config.voxelSize=number(source.value("voxel_size_m",0.),0,1e6,"voxel size");
        config.margin=number(source.value("margin_m",.02),0,1e6,"voxel margin");config.fillInterior=source.value("fill_interior",true);
        config.unitsToMetres=number(source.value("units_to_metres",1.),1e-9,1e9,"model unit scale");config.upAxis=source.value("up_axis",std::string("y"));
        const auto surface=source.value("surface_detail",std::string("corner"));if(surface!="corner"&&surface!="source_clipped")throw std::invalid_argument("unknown model surface_detail");config.sourceSurface=surface=="source_clipped";
        config.workers=unsigned(integer(source.value("import_workers",4),8,"import workers"));if(!config.workers)throw std::invalid_argument("import workers must be 1..8");
        config.sourceAtlasTile=unsigned(integer(source.value("source_atlas_tile_texels",10),
            VoxelSurfaceAppearance::maxSourceTileSize,"source atlas tile texels"));
        if(config.sourceAtlasTile<4)throw std::invalid_argument("source atlas tile texels must be at least 4");
        cacheKey=result.provenance.dump();
        // Do not open model payloads on the parent when using isolation.
        const bool isolated=source.value("isolate_import",policy.value("isolate_prepare",false));
        std::vector<std::string> sidecars;
        const auto generation=isolated?std::string():modelSourceVersion(resolved.string(),&sidecars);
        cacheKey+="|"+generation;
        if(config.displayGlass)cacheKey+="|"+asset::File(result.provenance.at("display_glass_map").at("path").get<std::string>()).version;
        auto found=cache.find(cacheKey);if(found!=cache.end()){result.volume=found->second;if(result.volume->appearance()&&!j.value("material",json::object()).contains("color_rgba"))result.material["color_rgba"]={1,1,1,1};validateVoxelBody(result,j,false);return result;}
        if(isolated){
            const auto timeout=unsigned(integer(source.value("import_timeout_ms",policy.value("timeout_ms",300000)),600000,"import timeout"));if(timeout<100)throw std::invalid_argument("import timeout must be 100..600000 ms");
            result.volume=isolatedVoxelModel(resolved.string(),config,source.value("import_worker",policy.value("worker",std::string())),timeout);
        }else {
            auto bake=[&]{return voxelizeFile(resolved.string(),config).terrain;};
            // Cache the immutable, unedited local volume only. Live occupancy,
            // per-instance materials and body state remain snapshot-owned.
            auto& resources=sdk::Resources::shared();
            if(result.role=="structure"&&resolved.extension()==".obj"&&resources.enabled()){
                sdk::Computation recipe{"voxel.building","obj-volume-cbor",cacheKey,1,{{"building",resolved}}};
                for(const auto& name:sidecars)
                    recipe.inputs.push_back({fs::path(name).extension()==".mtl"?"material":"texture",name});
                if(config.displayGlass)recipe.inputs.push_back({"texture",config.displayGlass->path});
                auto bytes=resources.reuse(recipe,[&]() -> sdk::Resources::Bytes {
                    result.volume=bake();
                    const auto& a=result.volume->appearance();
                    // Bound temporary checkpoint encoding for very large models.
                    if(result.volume->cellCount()>500000||(a&&(a->patches.size()>32000||
                       a->rgba.size()>(4u<<20)||a->corners.size()>50000)))return {};
                    return json::to_cbor(result.volume->encodeVolume());
                });
                if(!result.volume)result.volume=VoxelTerrain::decodeVolume(json::from_cbor(bytes));
            }else result.volume=bake();
            if(modelSourceVersion(resolved.string())!=generation)
                throw std::runtime_error("model dependencies changed during voxelization: "+resolved.string());
        }
        if(result.volume->appearance()&&!j.value("material",json::object()).contains("color_rgba"))result.material["color_rgba"]={1,1,1,1};
    } else if(type=="box") {
        const auto& n=source.at("dimensions");if(!n.is_array()||n.size()!=3)throw std::invalid_argument("box requires three grid dimensions");
        int dims[3];size_t count=1;
        for(int a=0;a<3;++a) {
            dims[a]=int(integer(n[a],4'000'000,"box dimension"));
            if(!dims[a]||count>4'000'000ULL/dims[a])throw std::invalid_argument("box exceeds 4M cells");count*=dims[a];
        }
        const auto origin=triple(source.value("origin_m",json::array({0,0,0})),"box origin");
        const double cell=number(source.at("cell_size_m"),1e-6,1e6,"cell size");
        auto found=cache.find(cacheKey);if(found!=cache.end()){result.volume=found->second;if(result.volume->appearance()&&!j.value("material",json::object()).contains("color_rgba"))result.material["color_rgba"]={1,1,1,1};validateVoxelBody(result,j,false);return result;}
        result.volume=VoxelTerrain::fromOccupancy(origin,cell,dims[0],dims[1],dims[2],std::vector<bool>(count,true),false);
    } else if(type=="earth") {
        if(policy.value("isolate_prepare",false))result.earth=VoxelEarthPatch::decode(isolatedSceneAsset("terrain",source,anchor,(directory/"scene.json").string(),policy.value("worker",std::string()),unsigned(policy.value("timeout_ms",300000))));
        else result.earth=VoxelEarthPatch::load(source,anchor,(directory/"scene.json").string());result.volume=result.earth->initialVolume();
        result.terrainMode=source.value("mode",std::string("hd"));result.role="terrain";
        result.provenance=result.earth->provenance();
        auto supplied=j;const auto& defaults=result.earth->materials();
        json mat={{"color_rgba",{1,1,1,1}},{"temperature_k",defaults.at("lwir_params").at("base_temp")},
            {"emissivity",defaults.at("lwir_params").at("emissivity")},{"rho_tv",defaults.at("vis_params").at("albedo")}};
        mat.update(j.value("material",json::object()));result.material=material(mat);
        if(!supplied.contains("physics"))supplied["physics"]={{"motion","static"},{"fracture",true},{"support","base"}};
        validateVoxelBody(result,supplied,false);return result;
    } else if(type=="volume")result.volume=VoxelTerrain::decodeVolume(source.at("volume"));
    else throw std::invalid_argument("unknown voxel source type: "+type);
    cache[cacheKey]=result.volume;validateVoxelBody(result,j,false);return result;
}
std::shared_ptr<const std::vector<VoxelPoseKeyframe>> parsePoseTrack(const json& keys) {
    if(!keys.is_array()||keys.size()<2||keys.size()>256)
        throw std::invalid_argument("pose_track requires 2..256 keys");
    auto track=std::make_shared<std::vector<VoxelPoseKeyframe>>();
    track->reserve(keys.size());
    for(const auto& key:keys){
        const double time=number(key.at("seconds"),0.,86400.,"pose key time");
        if(!track->empty()&&time-track->back().seconds<.001)
            throw std::invalid_argument("pose_track times must increase by at least 1 ms");
        const auto& q=key.at("rotation_xyzw");
        if(!q.is_array()||q.size()!=4)throw std::invalid_argument("pose key requires a quaternion");
        const glm::dquat rotation(number(q[3],-1.,1.,"pose key quaternion"),
            number(q[0],-1.,1.,"pose key quaternion"),number(q[1],-1.,1.,"pose key quaternion"),
            number(q[2],-1.,1.,"pose key quaternion"));
        if(std::abs(glm::length(rotation)-1.)>1e-6)
            throw std::invalid_argument("pose key quaternion must be normalized");
        const auto position=triple(key.at("position_m"),"pose key position");
        const double radius=number(key.value("loiter_radius_m",0.),0.,1.e6,"loiter radius");
        if(radius>0.){
            if(radius<1.||track->size()+1!=keys.size())throw std::invalid_argument("loiter requires a final key and radius >= 1 m");
            const auto delta=position-track->back().position;
            if(std::hypot(delta.x,delta.z)<1.e-6)throw std::invalid_argument("loiter requires a horizontal approach");
        }
        track->push_back({time,position,rotation,radius});
    }
    return track;
}
bool sameChart(const simcore::geo::GeoAnchor& a,const simcore::geo::GeoAnchor& b) {
    return a.lat_deg==b.lat_deg && a.lon_deg==b.lon_deg &&
           a.alt_m==b.alt_m && a.heading_deg==b.heading_deg;
}
VoxelSceneObject object(const json& j,const fs::path& directory,Cache& cache,uint64_t tick,bool checkpoint,const simcore::geo::GeoAnchor& anchor,const EarthPatches& patches={},const json& appearances=json::object(),const json& policy=json::object(),
                       std::shared_ptr<const VoxelTerrain> liveVolume={}) {
    auto out=objectImpl(j,directory,cache,tick,checkpoint,anchor,patches,appearances,policy,std::move(liveVolume));
    if(j.contains("glass_slab")) {
        const auto& slab=j.at("glass_slab");
        out.glassSlab.thicknessM=float(number(slab.at("thickness_m"),0.,1e6,"glass thickness"));
        if(slab.contains("attenuation_distance_m"))
            out.glassSlab.attenuationDistanceM=float(number(slab.at("attenuation_distance_m"),1.e-8,1.e8,"glass attenuation distance"));
        if(slab.contains("attenuation_color")) {
            const auto color=triple(slab.at("attenuation_color"),"glass attenuation color");
            if(color.x<0.||color.y<0.||color.z<0.||color.x>1.||color.y>1.||color.z>1.||
               out.glassSlab.attenuationDistanceM<=0.f)
                throw std::invalid_argument("glass attenuation color requires linear RGB in [0,1] and an attenuation distance");
            out.glassSlab.attenuationColor=glm::vec3(color);
        }
    }
    if(checkpoint)out.crushedAtTick=integer(j.value("crushed_at_tick",json(0)),tick,"crush tick");
    if(j.contains("rotor_drive")) {
        const auto& drive=j.at("rotor_drive");
        if(!drive.is_object())throw std::invalid_argument("invalid rotor_drive");
        const auto axis=triple(drive.at("axis"),"rotor axis");
        if(glm::length(axis)<1e-8)throw std::invalid_argument("rotor axis is zero");
        out.rotor=VoxelRotorDrive{identity(drive.at("carrier")),triple(drive.at("pivot_m"),"rotor pivot"),
            glm::normalize(axis),number(drive.at("rpm"),-12000.,12000.,"rotor RPM"),
            number(drive.value("phase_deg",0.),-360.,360.,"rotor phase"),
            number(drive.value("start_seconds",0.),0.,86400.,"rotor start time"),
            number(drive.value("spin_up_seconds",0.),0.,86400.,"rotor spin-up duration"),
            drive.value("water_jet",false)};
        out.rotor->stopSeconds=number(drive.value("stop_seconds",0.),0.,86400.,"rotor stop time");
        out.rotor->spinDownSeconds=number(drive.value("spin_down_seconds",0.),0.,86400.,"rotor spin-down duration");
        if(out.rotor->stopSeconds>0&&out.rotor->stopSeconds<out.rotor->startSeconds+out.rotor->spinUpSeconds)
            throw std::invalid_argument("rotor shutdown must follow spin-up");
    }
    if(j.contains("pose_track"))out.poseTrack=parsePoseTrack(j.at("pose_track"));
    const auto response=j.value("motion_response",std::string{});
    if(!response.empty()){
        if(!out.poseTrack||(response!="waves"&&response!="gusts"))
            throw std::invalid_argument("motion_response requires a pose track and waves or gusts");
        out.motionResponse=response=="waves"?VoxelMotionResponse::Waves:VoxelMotionResponse::Gusts;
    }
    if(!checkpoint) {
        out.provenance.erase("foliage_wind");
        out.provenance.erase("visual_voxel_subdivision");
        out.provenance.erase("visual_detail_region");
        out.provenance.erase("visual_detail_regions");
        out.provenance.erase("native_voxel_surface");
        out.provenance.erase("visual_surface_texels");
        out.provenance.erase("visual_surface_fine_texels");
    }
    const auto& visualMetadata=checkpoint?out.provenance:j;
    const auto opticalMedium=[&](const json& source) {
        if(!source.is_object())throw std::invalid_argument("optical_exhaust must be an object");
        const auto nozzle=triple(source.at("nozzle_local_m"),"exhaust nozzle");
        const auto axis=triple(source.at("axis_local"),"exhaust axis");
        if(glm::length(axis)<1e-8)throw std::invalid_argument("zero exhaust axis");
        auto clean=source;
        for(const auto& [name,low,high]:{std::tuple{"radius_m",.01,10.},std::tuple{"length_m",.1,100.},
            std::tuple{"temperature_k",300.,3000.},std::tuple{"speed_mps",1.,3000.},std::tuple{"power",0.,1.}})
            clean[name]=number(source.value(name,json(name==std::string("power")?1.:0.)),low,high,name);
        const auto& extinction=source.at("extinction_per_m");
        if(!extinction.is_array()||extinction.size()!=4)throw std::invalid_argument("exhaust requires four band extinction coefficients");
        for(const auto& value:extinction)number(value,0.,10.,"exhaust extinction");
        const auto kind=source.value("kind",std::string("jet"));
        if(kind!="jet"&&kind!="smoke"&&kind!="fire")throw std::invalid_argument("invalid optical medium kind");
        for(const auto* field:{"space","axis_space"})if(source.contains(field)&&source.at(field)!="scene"&&source.at(field)!="object")
            throw std::invalid_argument("invalid optical medium coordinate space");
        if(source.contains("drift_mps"))triple(source.at("drift_mps"),"optical drift");
        for(const auto* field:{"start_seconds","end_seconds","fade_seconds","cooling_seconds","growth_seconds"})
            if(source.contains(field))number(source.at(field),0.,86400.,field);
        if(source.value("end_seconds",86400.)<=source.value("start_seconds",0.))throw std::invalid_argument("invalid optical lifetime");
        if(source.contains("expansion_mps"))number(source.at("expansion_mps"),0.,10.,"medium expansion");
        if(source.contains("single_scattering_albedo"))number(source.at("single_scattering_albedo"),0.,1.,"smoke albedo");
        return clean;
    };
    if(visualMetadata.contains("optical_exhaust"))out.provenance["optical_exhaust"]=opticalMedium(visualMetadata.at("optical_exhaust"));
    if(visualMetadata.contains("optical_emitters")) {
        const auto source=visualMetadata.at("optical_emitters");
        if(!source.is_array()||source.size()>64)throw std::invalid_argument("invalid optical emitter list");
        auto clean=json::array();for(const auto& e:source)clean.push_back(opticalMedium(e));
        out.provenance["optical_emitters"]=std::move(clean);
    }

    if(visualMetadata.value("native_voxel_surface",false))
        out.provenance["native_voxel_surface"]=true;
    if(visualMetadata.value("visual_surface_texels",false)) {
        out.provenance["visual_surface_texels"]=true;
        if(visualMetadata.value("visual_surface_fine_texels",false))
            out.provenance["visual_surface_fine_texels"]=true;
    }
    if(visualMetadata.contains("visual_voxel_subdivision")) {
        const auto subdivision=uint32_t(integer(visualMetadata.at("visual_voxel_subdivision"),
            detail::maximumVisualVoxelSubdivision,"visual voxel subdivision"));
        const auto appearance=out.volume->appearance();
        if(!detail::validVisualVoxelSubdivision(subdivision)||(!checkpoint&&subdivision>1&&
           (out.role=="terrain"||!appearance||!appearance->detailed()||
            !detail::supportsVisualVoxelSubdivision(out.volume->dimensions(),subdivision))))
            throw std::invalid_argument("visual voxel subdivision requires a supported source-clipped grid and a factor of 1, 2, 4 or 8");
        out.provenance["visual_voxel_subdivision"]=subdivision;
    }
    if(visualMetadata.contains("visual_detail_region")||visualMetadata.contains("visual_detail_regions")) {
        detail::visualRegions(visualMetadata,out.volume->dimensions(),out.volume->gridOrigin(),
            out.volume->resolution_m,out.provenance.value("visual_voxel_subdivision",1u));
        const auto key=visualMetadata.contains("visual_detail_regions")?"visual_detail_regions":"visual_detail_region";
        out.provenance[key]=visualMetadata.at(key);
    }
    if(visualMetadata.contains("foliage_wind")) {
        const auto& wind=visualMetadata.at("foliage_wind");
        if(!wind.is_object()||out.role=="terrain"||out.body.motion!="static"||out.body.fracture)
            throw std::invalid_argument("foliage_wind requires a static, non-fracturing model part");
        for(const auto& field:wind.items())
            if(field.key()!="pivot_m"&&field.key()!="sway_deg"&&field.key()!="flutter_hz")
                throw std::invalid_argument("unknown foliage_wind field: "+field.key());
        const auto pivot=triple(wind.at("pivot_m"),"foliage pivot");
        out.provenance["foliage_wind"]={{"pivot_m",{pivot.x,pivot.y,pivot.z}},
            {"sway_deg",number(wind.value("sway_deg",4.),0.,35.,"foliage sway")},
            {"flutter_hz",number(wind.value("flutter_hz",1.2),0.,12.,"foliage flutter")}};
    }
    if(!checkpoint&&j.contains("scientific_material")) {
        const auto authored=j.value("material",json::object());
        const auto& mapping=j.at("scientific_material");
        if(mapping.contains("opaque_diffuse_ir")&&(authored.contains("eps_mwir")||authored.contains("eps_lwir")))
            throw std::invalid_argument("explicit band emissivity conflicts with opaque_diffuse_ir");
        if(mapping.contains("sample")&&authored.contains("rho_tv"))
            throw std::invalid_argument("explicit rho_tv conflicts with scientific_material");
        out.provenance["scientific_material"]=detail::bindReference(j.at("scientific_material"),
            out.material,!out.earth&&!out.volume->appearance()&&!j.value("material",json::object()).contains("color_rgba"));
    }
    if(!checkpoint&&j.contains("scientific_landcover")&&(!out.earth||j.contains("sensor_materials")))
        throw std::invalid_argument("scientific_landcover requires Earth without a custom sensor palette");
    if(j.contains("sensor_materials"))out.sensorMaterials=VoxelSensorMaterials::load(j.at("sensor_materials"),*out.volume,out.material,checkpoint);
    else if (!checkpoint && out.earth) {
        const auto mode = j.at("source").value("thermal_landcover",std::string());
        const bool spectral=j.contains("scientific_landcover");
        if (!mode.empty()||spectral) {
            if (!mode.empty() && mode != "rgb-inferred-v1" && mode != "rgb-inferred-v2") throw std::invalid_argument("unsupported Earth thermal classification");
            auto chart = out.earth->inferredThermalMaterials(*out.volume,out.material.at("temperature_k").get<double>());
            if(mode=="rgb-inferred-v2") {
                if(spectral) throw std::invalid_argument("subcell thermal inference cannot replace scientific landcover");
                // All subcell mixtures start at the same reference air temperature.
                // The five cover types differ in emissivity, solar gain, inertia and drying.
                for(auto& entry:chart.at("palette")) entry["temperature_k"]=out.material.at("temperature_k");
            }
            if(spectral) {
                const auto& rules=j.at("scientific_landcover");
                if(!rules.is_object()||rules.empty())throw std::invalid_argument("missing scientific landcover rules");
                auto& records=out.provenance["scientific_landcover"];
                for(auto& item:chart.at("palette")) {
                    const auto label=item.at("name").get<std::string>();
                    if(mode.empty())item=json{{"name",label}};
                    if(rules.contains(label)) {
                        if(rules.at(label).contains("opaque_diffuse_ir")&&!item.contains("temperature_k"))
                            item["temperature_k"]=out.material.at("temperature_k");
                        records[label]=detail::bindReference(rules.at(label),item,false);
                        records[label]["assignment"]="rgb-inferred-v1";
                    }
                }
                if(records.size()!=rules.size())throw std::invalid_argument("unknown scientific landcover class");
            }
            out.sensorMaterials = VoxelSensorMaterials::load(chart,*out.volume,out.material);
            if(!mode.empty())out.provenance["thermal_classification"] = mode;
        }
    }
    const auto paint=checkpoint?out.provenance.value("visual_paint",json::array()):j.value("visual_paint",json::array());
    if(!paint.is_array()||paint.size()>128)throw std::invalid_argument("invalid visual paint list");
    if(!paint.empty()) {
        auto normalized=json::array();
        for(const auto& entry:paint)normalized.push_back(visualPaint(entry));
        out.provenance["visual_paint"]=std::move(normalized);
    }
    return out;
}
json encodedObject(const VoxelSceneObject& o,const std::string& earthRef) {
    json result={{"id",o.id},{"role",o.role},{"base_pose",matrixJson(o.basePose)},
        {"velocity_mps",{o.velocity.x,o.velocity.y,o.velocity.z}},{"motion_origin_tick",o.motionOriginTick},
        {"angular_velocity_rad_s",{o.angularVelocity.x,o.angularVelocity.y,o.angularVelocity.z}},
        {"physics",encodeVoxelBody(o)},{"anchor_cells",o.anchors()},{"broken_bonds",o.brokenBonds},{"parent_id",o.parentId},
        {"material",o.material},{"provenance",o.provenance}};
    if(o.glassSlab.thicknessM>0.f) {
        auto& slab=result["glass_slab"];
        slab["thickness_m"]=o.glassSlab.thicknessM;
        if(o.glassSlab.attenuationDistanceM>0.f) {
            slab["attenuation_distance_m"]=o.glassSlab.attenuationDistanceM;
            const auto& c=o.glassSlab.attenuationColor;
            slab["attenuation_color"]={c.r,c.g,c.b};
        }
    }
    if(o.sensorMaterials)result["sensor_materials"]=o.sensorMaterials->encode();
    if(o.crushedAtTick)result["crushed_at_tick"]=o.crushedAtTick;
    if(o.poseTrack){
        auto& keys=result["pose_track"]=json::array();
        for(const auto& key:*o.poseTrack)
            keys.push_back({{"seconds",key.seconds},{"position_m",{key.position.x,key.position.y,key.position.z}},
                {"rotation_xyzw",{key.rotation.x,key.rotation.y,key.rotation.z,key.rotation.w}}});
    }
    if(o.poseTrack&&o.poseTrack->back().loiterRadius)
        result["pose_track"].back()["loiter_radius_m"]=o.poseTrack->back().loiterRadius;
    if(o.rotor) {
        const auto& d=*o.rotor;
        result["rotor_drive"]={{"carrier",d.carrier},{"pivot_m",{d.pivot.x,d.pivot.y,d.pivot.z}},
            {"axis",{d.axis.x,d.axis.y,d.axis.z}},{"rpm",d.rpm},{"phase_deg",d.phaseDeg}};
        if(d.startSeconds>0.)result["rotor_drive"]["start_seconds"]=d.startSeconds;
        if(d.spinUpSeconds>0.)result["rotor_drive"]["spin_up_seconds"]=d.spinUpSeconds;
        if(d.waterJet)result["rotor_drive"]["water_jet"]=true;
        if(d.stopSeconds>0.)result["rotor_drive"]["stop_seconds"]=d.stopSeconds;
        if(d.spinDownSeconds>0.)result["rotor_drive"]["spin_down_seconds"]=d.spinDownSeconds;
    }
    if(o.motionResponse!=VoxelMotionResponse::None)
        result["motion_response"]=o.motionResponse==VoxelMotionResponse::Waves?"waves":"gusts";
    if(o.earth){result["earth_patch_ref"]=earthRef;result["terrain_mode"]=o.terrainMode;}
    return result;
}
struct Event {uint64_t tick,sequence;json value;};
Event event(const json& j,const VoxelSceneSnapshot& scene,uint64_t sequence) {
    Event result{integer(j.at("tick"),maxTick,"event tick"),sequence,j};
    result.value["sequence"]=sequence;
    if(result.tick<=scene.tick)throw std::invalid_argument("voxel events must be in the future");
    const auto id=identity(j.at("object"));if(!scene.objects.count(id))throw std::invalid_argument("unknown voxel event object: "+id);
    const auto kind=j.at("kind").get<std::string>();
    if(kind=="damage") {
        triple(j.at("point_m"),"damage point");
        const auto space=j.value("space",std::string("scene"));if(space!="scene"&&space!="object")throw std::invalid_argument("invalid damage space");
        const double energy=number(j.value("energy_j",0.),0,1e18,"damage energy");
        const double radius=number(j.value("radius_m",0.),0,1e6,"damage radius");
        number(j.value("blast_impulse_ns",0.),0,1e12,"blast impulse");
        if(energy==0&&radius==0)throw std::invalid_argument("damage requires energy or explicit radius");
    } else if(kind=="fracture"||kind=="impulse") {
        triple(j.at("point_m"),"event point");
        const auto space=j.value("space",std::string("object"));if(space!="scene"&&space!="object")throw std::invalid_argument("invalid event space");
        if(kind=="fracture") {
            const auto normal=triple(j.at("normal"),"fracture normal");if(glm::length(normal)<1e-12)throw std::invalid_argument("zero fracture normal");
            number(j.at("radius_m"),1e-6,1e6,"fracture radius");number(j.at("energy_j"),1e-12,1e18,"fracture energy");
            if(!scene.objects.at(id).body.fracture)throw std::invalid_argument("target does not enable face-bond fracture");
        } else triple(j.at("impulse_ns"),"impulse");
    } else if(kind=="terrain_mode") {
        const auto& object=scene.objects.at(id);const auto mode=j.at("mode").get<std::string>();
        if(!object.earth||(mode!="hd"&&mode!="voxel"))throw std::invalid_argument("terrain_mode requires Earth terrain and hd/voxel mode");
        if(mode=="hd"&&object.body.motion!="static")throw std::invalid_argument("moving terrain fragments require voxel mode");
    } else if(kind=="settle") {
        const auto& body=scene.objects.at(id).body;
        if(body.motion!="prescribed"||body.fracture)throw std::invalid_argument("rigid voxel bodies settle through contact physics, not column compaction");
    } else throw std::invalid_argument("unknown voxel event kind: "+kind);
    return result;
}
void sort(std::vector<Event>& events){std::sort(events.begin(),events.end(),[](const auto& a,const auto& b){return std::tie(a.tick,a.sequence)<std::tie(b.tick,b.sequence);});}
}

glm::dmat4 VoxelSceneObject::pose(uint64_t tick,double step) const {
    if(tick<motionOriginTick||!std::isfinite(step)||step<=0)throw std::invalid_argument("invalid voxel motion time");
    auto result=basePose;const auto displacement=velocity*(double(tick-motionOriginTick)*step);
    result[3][0]+=displacement.x;result[3][1]+=displacement.y;result[3][2]+=displacement.z;return result;
}
glm::dmat4 voxelTrackPose(const VoxelSceneSnapshot& scene,const VoxelSceneObject& object,double seconds) {
    if(object.motionResponse==VoxelMotionResponse::None)return samplePoseTrack(object,seconds).pose;
    return environmentalPose(scene,object,seconds);
}
double VoxelRotorDrive::rpmAt(double seconds) const {
    if(stopSeconds>0.&&seconds>=stopSeconds) {
        if(spinDownSeconds<=0.)return 0.;
        const double u=std::clamp((seconds-stopSeconds)/spinDownSeconds,0.,1.);
        return rpm*(1.-u*u*(3.-2.*u));
    }
    if(startSeconds==0.&&spinUpSeconds==0.)return rpm;
    if(seconds<startSeconds)return 0.;
    if(spinUpSeconds==0.)return rpm;
    const double u=std::min((seconds-startSeconds)/spinUpSeconds,1.);
    return rpm*u*u*(3.-2.*u);
}
double VoxelRotorDrive::angleAt(double seconds) const {
    double elapsed=seconds;
    if(startSeconds>0.||spinUpSeconds>0.)elapsed=std::max(0.,seconds-startSeconds);
    if(spinUpSeconds>0.){
        const double u=std::min(elapsed/spinUpSeconds,1.);
        // Integral of u²(3−2u), followed by constant speed.
        elapsed=spinUpSeconds*u*u*u*(1.-.5*u)+std::max(0.,elapsed-spinUpSeconds);
    }
    if(stopSeconds>0.&&seconds>stopSeconds) {
        const double since=seconds-stopSeconds;
        if(spinDownSeconds>0.) {
            const double u=std::min(since/spinDownSeconds,1.);
            elapsed-=spinDownSeconds*u*u*u*(1.-.5*u)+std::max(0.,since-spinDownSeconds);
        } else elapsed-=since;
    }
    const double turns=rpm==0.?0.:std::fmod(elapsed,60./std::abs(rpm))*rpm/60.;
    return glm::radians(phaseDeg)+turns*(2.*glm::pi<double>());
}
glm::dmat4 drivenVoxelRotorPose(const VoxelSceneSnapshot& scene,const VoxelSceneObject& part,double leadSeconds) {
    const auto& drive=*part.rotor;
    const auto& carrier=scene.objects.at(drive.carrier);
    const double time=scene.timeSeconds()+leadSeconds;
    auto frame=carrier.poseTrack?voxelTrackPose(scene,carrier,time):carrier.pose(scene.tick,scene.fixedStep);
    const auto advance=carrier.poseTrack?glm::dvec3{}:carrier.velocity*leadSeconds;
    for(int i=0;i<3;++i)frame[3][i]+=advance[i];
    return frame*spatial::translation(drive.pivot)*spatial::rotation(drive.angleAt(time),drive.axis);
}
void synchronizeVoxelRotorPoses(VoxelSceneSnapshot& scene) {
    for(auto& [id,part]:scene.objects) {
        if(!part.rotor)continue;
        const auto& drive=*part.rotor;
        const auto& carrier=scene.objects.at(drive.carrier);
        part.basePose=drivenVoxelRotorPose(scene,part);
        part.motionOriginTick=scene.tick;
        const auto offset=(part.basePose*glm::dvec3{})-(carrier.pose(scene.tick,scene.fixedStep)*glm::dvec3{});
        part.velocity=carrier.velocity+glm::cross(carrier.angularVelocity,offset);
        const auto axis=part.basePose*glm::dvec4(drive.axis,0.);
        part.angularVelocity=carrier.angularVelocity+glm::dvec3(axis.x,axis.y,axis.z)*(drive.rpmAt(scene.timeSeconds())*glm::pi<double>()/30.);
    }
}
VoxelBounds VoxelSceneObject::localBounds() const {
    const auto& s=surface();return {{s.min_x,s.min_height,s.min_z},{s.max_x,s.max_height,s.max_z}};
}
const EarthSurfaceSnapshot& VoxelSceneObject::surface()const{return geometry?*geometry:*volume;}
double VoxelSceneObject::massKg() const {const auto cell=volume->resolution_m;return double(volume->occupiedCount())*cell*cell*cell*material.at("density_kg_m3").get<double>()+body.ballastMassKg;}
struct VoxelScene::Impl {
    voxel::SnapshotStore<VoxelSceneSnapshot> publications;
    std::vector<Event> pending;uint64_t nextSequence=1;bool paused=true;
    fs::path directory;Cache assets;
    std::thread::id owner=std::this_thread::get_id();
    std::function<void(VoxelSceneSnapshotPtr)> prepare;bool preparing=false;
    VoxelDynamics dynamics;
    std::map<std::string,std::function<void(VoxelSceneSnapshotPtr)>> participants;
    void own() const {if(std::this_thread::get_id()!=owner)throw std::logic_error("voxel scene mutations require the owner thread");if(preparing)throw std::logic_error("voxel publication callback cannot mutate the scene");}
    void publish(std::shared_ptr<VoxelSceneSnapshot> next) {
        budgets(*next);
        if(next->revision>maxTick||next->contentRevision>maxTick)throw std::overflow_error("voxel scene revision exhausted");
        publications.publish(std::move(next),[this](const VoxelSceneSnapshotPtr& pending) {
            preparing=true;
            try {
                if(prepare)prepare(pending);
                for(const auto& [key,participant]:participants)participant(pending);
            } catch(...) {preparing=false;throw;}
            preparing=false;
        });
    }
};
VoxelScene::VoxelScene():impl_(std::make_unique<Impl>()){}
VoxelScene::~VoxelScene()=default;
VoxelScene::ImportPreparation VoxelScene::prepareImportAsync(const json& document,unsigned timeoutMs){
    if(timeoutMs<100||timeoutMs>600000||document.dump().size()>12000)throw std::invalid_argument("invalid import job budget");
    ImportPreparation result;const auto cancellation=result.cancellation;const auto path=(fs::current_path()/"import.vscene.json").string();
    result.snapshot=std::async(std::launch::async,[document,path,timeoutMs,cancellation]{auto prepared=isolatedAsset({{"kind","scene-definition"},{"document",document},{"document_path",path}},std::string(),timeoutMs,cancellation);if(cancellation->load())throw std::runtime_error("asset import cancelled");return VoxelScene::load(prepared,path)->snapshot();});return result;
}
VoxelScene::Preparation VoxelScene::prepareFileAsync(const std::string& path,unsigned timeoutMs){
    if(timeoutMs<100||timeoutMs>600000)throw std::invalid_argument("scene preparation timeout must be 100..600000 ms");Preparation result;const auto cancellation=result.cancellation;const auto absolute=fs::absolute(path).string();
    result.document=std::async(std::launch::async,[absolute,timeoutMs,cancellation]{return isolatedAsset({{"kind","scene"},{"path",absolute}},std::string(),timeoutMs,cancellation);});return result;
}
std::unique_ptr<VoxelScene> VoxelScene::open(const std::string& path) {
    const auto bytes=fs::file_size(path);
    if(bytes>VoxelLiveArchiveReader::revisionBytes)throw std::invalid_argument("voxel document exceeds revision budget");
    std::ifstream input(path);if(!input)throw std::runtime_error("cannot open voxel scene: "+path);
    json document;input>>document;
    if(bytes>256ULL*1024*1024&&document.value("format",std::string())!="voxel-scene-checkpoint-v1")
        throw std::invalid_argument("voxel document exceeds 256 MiB");
    if(document.value("format",std::string())==VoxelScenePackage::format)document=VoxelScenePackage::checkpoint(path);return load(document,fs::absolute(path).string());
}
struct VoxelScene::LiveGeometry {
    EarthPatches patches;
    Cache volumes;
    VoxelSceneSnapshotPtr previous;
};
std::unique_ptr<VoxelScene> VoxelScene::load(const json& document,const std::string& path) {
    return load(document,path,nullptr);
}
std::unique_ptr<VoxelScene> VoxelScene::load(const json& document,const std::string& path,const LiveGeometry* live) {
    auto scene=std::unique_ptr<VoxelScene>(new VoxelScene);auto& state=*scene->impl_;
    state.directory=path.empty()?fs::current_path():fs::absolute(path).parent_path();
    const auto format=document.at("format").get<std::string>();const bool checkpoint=format=="voxel-scene-checkpoint-v1";
    if(!checkpoint&&format!="voxel-scene-v1")throw std::invalid_argument("unsupported voxel scene format");
    const auto dynamics=document.value("dynamics_model",std::string("face-bonds-bullet-v1"));
    if(dynamics!="face-bonds-bullet-v1"&&dynamics!="face-bonds-bullet-earth-v1")throw std::invalid_argument("unsupported voxel dynamics model");
    if(document.contains("bullet_version")&&integer(document.at("bullet_version"),100000,"Bullet version")!=vsgraysim::adapters::bulletVersion())throw std::invalid_argument("checkpoint Bullet version differs from this build");
    if(document.value("coordinates",std::string("east-up-south-metres"))!="east-up-south-metres")throw std::invalid_argument("unsupported voxel coordinate convention");
    auto next=std::make_shared<VoxelSceneSnapshot>();next->fixedStep=number(document.value("fixed_step_seconds",.02),.001,.1,"fixed step");
    next->visualAssets=world::WorldAssets::resolve(path,document.value("world_assets",std::string{}));
    next->utcOrigin=utcOrigin(document.value("utc_origin",json::object()));
    next->weather=SceneWeather::load(document.value("weather",json()));
    next->gravity=detail::snapshotVector(triple(document.value("gravity_mps2",json::array({0,-9.81,0})),"gravity"));
    next->nextFragment=integer(document.value("next_fragment",1),maxTick,"next fragment");if(!next->nextFragment)throw std::invalid_argument("invalid fragment sequence");
    const auto anchor=document.value("geo_anchor",json::object());next->anchor.lat_deg=number(anchor.value("lat",0.),-90,90,"anchor latitude");
    next->anchor.lon_deg=number(anchor.value("lon",0.),-180,180,"anchor longitude");next->anchor.alt_m=number(anchor.value("alt",0.),-10000,1e6,"anchor altitude");
    next->anchor.heading_deg=number(anchor.value("heading_deg",0.),-360,360,"anchor heading");

    next->tick=checkpoint?integer(document.at("tick"),maxTick,"scene tick"):0;
    next->revision=checkpoint?integer(document.at("revision"),maxTick,"scene revision"):1;
    next->contentRevision=checkpoint?integer(document.at("content_revision"),maxTick,"content revision"):1;
    if(!next->revision||!next->contentRevision||next->contentRevision>next->revision)throw std::invalid_argument("invalid voxel scene revisions");
    if(document.contains("preparation_diagnostics")){next->loadDiagnostics=document.at("preparation_diagnostics");if(!next->loadDiagnostics.is_array()||next->loadDiagnostics.size()>maxObjects+1)throw std::invalid_argument("invalid scene preparation diagnostics");}
    EarthPatches patches=live?live->patches:EarthPatches{};
    if(document.contains("earth_patches")) {
        const auto& values=document.at("earth_patches");if(!checkpoint||!values.is_object()||values.size()>maxObjects)throw std::invalid_argument("invalid Earth checkpoint patch table");
        size_t bytes=0;
        for(const auto& entry:values.items()) {auto patch=VoxelEarthPatch::decode(entry.value());bytes+=patch->residentBytes();if(bytes>128ULL*1024*1024)throw std::invalid_argument("Earth checkpoint exceeds 128 MiB data budget");patches.emplace(identity(entry.key()),std::move(patch));}
    }
    const auto emptyAppearances=json::object();
    const auto& appearances=document.contains("surface_appearances")?document.at("surface_appearances"):emptyAppearances;
    if(!appearances.is_object()||appearances.size()>maxObjects)throw std::invalid_argument("invalid surface appearance table");
    const auto& objects=document.at("objects");if(!objects.is_array()||objects.size()>(checkpoint?maxObjects:asset::SceneBudget::roots))throw std::invalid_argument("invalid voxel objects");
    if(checkpoint){
        if(document.contains("ocean"))next->ocean=VoxelOcean::load(document.at("ocean"),&next->anchor,(state.directory/"scene.json").string());
        for(const auto& item:objects) {
            auto volume=live?live->volumes.at(item.at("id").get<std::string>()):nullptr;
            if(item.contains("shared_volume_of")) {
                if(live||item.contains("volume"))throw std::invalid_argument("ambiguous worker voxel volume");
                const auto source=next->objects.find(identity(item.at("shared_volume_of")));
                if(source==next->objects.end())throw std::invalid_argument("worker voxel volume must reference an earlier object");
                volume=source->second.volume;
            }
            auto o=object(item,state.directory,state.assets,next->tick,true,next->anchor,patches,appearances,{},std::move(volume));
            if(live&&live->previous) {
                const auto old=live->previous->objects.find(o.id);
                if(old!=live->previous->objects.end()) {
                    if(old->second.earth==o.earth)o.geometry=old->second.geometry;
                    if(old->second.volume==o.volume)o.collision=old->second.collision;
                }
            }
            if(!next->objects.emplace(o.id,std::move(o)).second)throw std::invalid_argument("duplicate voxel object");
        }
    }else{
    const auto loading=document.value("loading",json::object());if(!loading.is_object())throw std::invalid_argument("loading must be an object");
    for(const auto& entry:loading.items())if(entry.key()!="workers"&&entry.key()!="target_jobs"&&entry.key()!="isolate_prepare"&&entry.key()!="worker"&&entry.key()!="timeout_ms")throw std::invalid_argument("unknown loading field: "+entry.key());
    const auto prepareTimeout=unsigned(integer(loading.value("timeout_ms",300000),600000,"prepare timeout"));if(prepareTimeout<100)throw std::invalid_argument("prepare timeout must be 100..600000 ms");loading.value("isolate_prepare",false);loading.value("worker",std::string());
    const unsigned workers=unsigned(integer(loading.value("workers",1),8,"loading workers")),targets=unsigned(integer(loading.value("target_jobs",1),8,"target loading jobs"));SceneTasks tasks(workers,targets);
    std::future<std::shared_ptr<const VoxelOcean>> ocean;auto oceanPreparationMs=std::make_shared<double>(0);
    if(document.contains("ocean")){const auto definition=document.at("ocean");const auto directory=state.directory;const auto anchor=next->anchor;ocean=tasks.submit(SceneTaskKind::Ocean,[definition,directory,anchor,loading,prepareTimeout,oceanPreparationMs]{const auto start=std::chrono::steady_clock::now();std::shared_ptr<const VoxelOcean> water;if(loading.value("isolate_prepare",false))water=VoxelOcean::load(isolatedSceneAsset("ocean",definition,anchor,(directory/"scene.json").string(),loading.value("worker",std::string()),prepareTimeout));else water=VoxelOcean::load(definition,&anchor,(directory/"scene.json").string());*oceanPreparationMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();return water;});}
    struct Prepared{VoxelSceneObject object;Cache cache;double ms=0;};
    std::map<std::string,std::shared_future<Prepared>> jobs;std::vector<std::shared_future<Prepared>> ordered;std::set<std::string> identities;
    for(const auto& item:objects){const auto id=identity(item.at("id"));if(!identities.insert(id).second)throw std::invalid_argument("duplicate voxel object: "+id);
        const auto type=checkpoint?std::string("checkpoint"):item.at("source").at("type").get<std::string>();
        const auto key=type=="mesh"||type=="box"?"asset:"+item.at("source").dump():"object:"+id;
        auto found=jobs.find(key);if(found!=jobs.end()){ordered.push_back(found->second);continue;}
        const auto directory=state.directory;const auto tick=next->tick;const auto anchor=next->anchor;const auto kind=type=="earth"?SceneTaskKind::Terrain:SceneTaskKind::Target;
        auto future=tasks.submit(kind,[item,directory,tick,checkpoint,anchor,loading,&patches,&appearances]{Prepared p;const auto start=std::chrono::steady_clock::now();p.object=object(item,directory,p.cache,tick,checkpoint,anchor,patches,appearances,loading);p.ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();return p;}).share();jobs.emplace(key,future);ordered.push_back(future);
    }
    for(size_t i=0;i<objects.size();++i){const auto& item=objects[i];const auto id=item.at("id").get<std::string>();try{const auto& p=ordered[i].get();for(const auto& entry:p.cache)state.assets.emplace(entry);
        auto o=id==p.object.id?p.object:object(item,state.directory,state.assets,next->tick,checkpoint,next->anchor,patches,appearances,loading);
        next->objects.emplace(o.id,std::move(o));next->loadDiagnostics.push_back({{"id",id},{"status","ready"},{"prepare_wall_ms",p.ms}});
      }catch(const std::exception& error){next->loadDiagnostics.push_back({{"id",id},{"status","failed"},{"message",error.what()}});if(checkpoint||item.value("required",true))throw std::runtime_error("required scene object "+id+": "+error.what());}}
    if(ocean.valid()){next->ocean=ocean.get();next->loadDiagnostics.push_back({{"id","@ocean"},{"status","ready"},{"prepare_wall_ms",*oceanPreparationMs}});}
    }
    if(checkpoint) {
        next->journal=document.at("journal");if(!next->journal.is_array()||next->journal.size()>maxEvents)throw std::invalid_argument("invalid voxel event journal");
        state.nextSequence=integer(document.at("next_sequence"),maxTick,"next event sequence");if(!state.nextSequence)throw std::invalid_argument("invalid event sequence");
        state.paused=document.at("paused").get<bool>();
    }
    budgets(*next);
    const auto events=document.value(checkpoint?"pending_events":"events",json::array());
    if(!events.is_array()||events.size()+next->journal.size()>maxEvents)throw std::invalid_argument("voxel event budget exceeded");
    std::set<uint64_t> sequences;
    uint64_t lastTick=0,lastSequence=0;
    for(const auto& record:next->journal) {
        const auto seq=integer(record.at("sequence"),maxTick,"journal sequence");
        const auto tick=integer(record.at("tick"),next->tick,"journal tick");
        if(!seq||seq>=state.nextSequence||!sequences.insert(seq).second||
           tick<lastTick||(tick==lastTick&&seq<=lastSequence))throw std::invalid_argument("invalid voxel journal ordering/sequence");
        integer(record.at("removed_voxels"),4'000'000,"removed voxel count");
        integer(record.at("settled_voxels"),4'000'000,"settled voxel count");
        const auto& entry=record.at("event");identity(entry.at("object"));
        if(integer(entry.at("tick"),maxTick,"journal event tick")!=tick)throw std::invalid_argument("journal event timestamp mismatch");
        const auto kind=entry.at("kind").get<std::string>();if(kind!="damage"&&kind!="settle"&&kind!="fracture"&&kind!="impulse"&&kind!="terrain_mode")throw std::invalid_argument("invalid journal event kind");
        lastTick=tick;lastSequence=seq;
    }
    for(const auto& item:events) {
        uint64_t seq=checkpoint?integer(item.at("sequence"),maxTick,"event sequence"):state.nextSequence++;
        if(!seq||!sequences.insert(seq).second||seq>=state.nextSequence)throw std::invalid_argument("invalid/duplicate event sequence");
        state.pending.push_back(event(item,*next,seq));
    }
    sort(state.pending);state.publications.publish(std::move(next));return scene;
}
VoxelSceneSnapshotPtr VoxelScene::snapshot() const {return impl_->publications.current();}
bool VoxelScene::paused() const {impl_->own();return impl_->paused;}
void VoxelScene::setPaused(bool paused){impl_->own();impl_->paused=paused;}
void VoxelScene::setPreparePublication(std::function<void(VoxelSceneSnapshotPtr)> prepare){impl_->own();impl_->prepare=std::move(prepare);}
void VoxelScene::addPublicationParticipant(const std::string& key,std::function<void(VoxelSceneSnapshotPtr)> participant) {
    impl_->own();if(key.empty()||!participant||impl_->participants.count(key))throw std::invalid_argument("invalid/duplicate voxel publication participant");
    impl_->participants.emplace(key,std::move(participant));
}
void VoxelScene::removePublicationParticipant(const std::string& key){impl_->own();impl_->participants.erase(key);}
std::vector<VoxelSceneSnapshotPtr> VoxelScene::history()const {
    return impl_->publications.history();
}
VoxelSceneSnapshotPtr VoxelScene::sample(double seconds)const {return sampleVoxelSceneHistory(history(),seconds);}
VoxelSceneReader readVoxelScene(VoxelScene& scene){return {[&scene]{return scene.snapshot();},[&scene](double t){return scene.sample(t);},[&scene]{return scene.history();},[&scene](const std::string& key,std::function<void(VoxelSceneSnapshotPtr)> prepare){scene.addPublicationParticipant(key,std::move(prepare));},[&scene](const std::string& key){scene.removePublicationParticipant(key);}};}
VoxelSceneSnapshotPtr sampleVoxelSceneHistory(const std::vector<VoxelSceneSnapshotPtr>& states,double seconds) {
    if(!std::isfinite(seconds)||seconds<0)throw std::invalid_argument("invalid voxel measurement time");
    if(states.empty()||seconds<states.front()->timeSeconds()-1e-10||seconds>states.back()->timeSeconds()+1e-10)throw std::out_of_range("voxel measurement time outside retained truth history");
    auto upper=std::lower_bound(states.begin(),states.end(),seconds,[](const auto& state,double t){return state->timeSeconds()<t;});
    if(upper==states.end())return states.back();
    if(std::abs((*upper)->timeSeconds()-seconds)<1e-10)return *upper;
    if(upper==states.begin())return *upper;
    const auto& left=**std::prev(upper);const auto& right=**upper;const double u=(seconds-left.timeSeconds())/(right.timeSeconds()-left.timeSeconds());
    auto interpolated=std::make_shared<VoxelSceneSnapshot>(left);interpolated->sampleTime=seconds;interpolated->contacts.clear();
    for(auto& [id,o]:interpolated->objects) {
        const auto found=right.objects.find(id);if(found==right.objects.end())throw std::logic_error("missing voxel trajectory endpoint");
        if(o.poseTrack)continue;
        glm::dvec3 a,b,scale;glm::dquat qa,qb;
        spatial::decompose(o.pose(left.tick,left.fixedStep),a,qa,scale);spatial::decompose(found->second.pose(right.tick,right.fixedStep),b,qb,scale);
        o.basePose=spatial::translation(a*(1-u)+b*u)*spatial::rotation(simcore::interpolateBodyRotation(qa,qb,u));o.motionOriginTick=left.tick;
    }
    synchronizePoseTracks(*interpolated);
    synchronizeVoxelRotorPoses(*interpolated);
    return interpolated;
}
void VoxelScene::edit(const json& commands,uint64_t revision,VoxelSceneSnapshotPtr prepared) {
    impl_->own();if(!impl_->paused)throw std::logic_error("pause voxel simulation before authoring");
    const auto current=snapshot();if(current->revision!=revision)throw std::logic_error("stale voxel scene revision");
    if(!commands.is_array()||commands.size()>256||(commands.empty()&&!prepared))
        throw std::invalid_argument("invalid voxel edit transaction");
    auto next=std::make_shared<VoxelSceneSnapshot>(*current);auto cache=impl_->assets;bool topology=false;
    if(prepared) {
        if(prepared->objects.empty()||!sameChart(current->anchor,prepared->anchor))
            throw std::invalid_argument("empty import or prepared asset geodetic chart mismatch");
        for(const auto& [id,source]:prepared->objects) {
            auto imported=source;
            imported.basePose=source.pose(prepared->tick,prepared->fixedStep);
            imported.motionOriginTick=current->tick;
            if(!next->objects.emplace(id,std::move(imported)).second)
                throw std::invalid_argument("duplicate imported object: "+id);
        }
        topology=true;
    }
    for(const auto& command:commands) {
        const auto kind=command.at("kind").get<std::string>();
        if(kind=="environment") {
            if(command.contains("utc_origin"))next->utcOrigin=utcOrigin(command.at("utc_origin"));
            if(command.contains("weather"))next->weather=SceneWeather::load(command.at("weather"));
            continue;
        }
        if(kind=="add") {
            auto o=object(command.at("object"),impl_->directory,cache,current->tick,false,next->anchor);
            if(!next->objects.emplace(o.id,o).second)throw std::invalid_argument("duplicate voxel object: "+o.id);budgets(*next);topology=true;continue;
        }
        if(kind=="ocean"){next->ocean=VoxelOcean::load(command.at("ocean"),&next->anchor,(impl_->directory/"scene.json").string());topology=true;continue;}
        const auto id=identity(command.at("object"));auto found=next->objects.find(id);
        if(found==next->objects.end())throw std::invalid_argument("unknown voxel edit object: "+id);
        if(kind=="remove"){next->objects.erase(found);topology=true;}
        else if(kind=="scientific_material") {
            auto& o=found->second;
            if(o.sensorMaterials)throw std::invalid_argument("uniform scientific binding conflicts with a spatial palette");
            auto record=detail::bindReference(command.at("binding"),o.material,!o.earth&&!o.volume->appearance());
            o.provenance["scientific_material"]=std::move(record);
            o.provenance["sensor_properties_source"]="scientific-reference";
            topology=true;
        }
        else if(kind=="place" || kind=="material" || kind=="sensor_materials" || kind=="target_properties") {
            auto& object = found->second;
            const bool targetProperties = kind=="target_properties";
            if (targetProperties && (!object.parentId.empty() || (object.role!="target" && object.role!="structure")))
                throw std::invalid_argument("target properties require a root target or structure");
            if (kind=="place" || (targetProperties && command.contains("pose"))) {
                if(object.poseTrack)throw std::invalid_argument("edit the pose_track to move a playback object");
                object.basePose = command.contains("pose") ? matrix(command.at("pose")) : pose(command);
                object.motionOriginTick = current->tick;
            }
            if (kind=="place") {
                object.velocity = triple(command.value("velocity_mps",json::array({0,0,0})),"velocity_mps");
                const auto& angular = object.angularVelocity;
                object.angularVelocity = triple(command.value("angular_velocity_rad_s",
                    json::array({angular.x,angular.y,angular.z})),"angular velocity");
            }
            if (kind=="material" || (targetProperties && command.contains("material"))) {
                auto values=command.at("material");
                if(kind=="material"&&command.value("merge",false)){
                    auto merged=object.material;
                    merged.update(values);
                    values=std::move(merged);
                }
                object.material = material(values);
                if(object.provenance.contains("scientific_material")){
                    auto& binding=object.provenance["scientific_material"];
                    if(object.material.at("rho_tv")!=binding.at("rho_tv")){
                        object.provenance.erase("scientific_material");
                        object.provenance["sensor_properties_source"]="user-authored";
                    } else if(command.at("material").contains("color_rgba")||!command.value("merge",false)){
                        binding.erase("illuminant");
                        binding["display_color"]=false;
                    }
                }
                topology = true;
            }
            if (kind=="sensor_materials" || (targetProperties && command.contains("sensor_materials"))) {
                const auto& value = command.at("sensor_materials");
                object.provenance.erase("scientific_landcover");
                object.provenance.erase("thermal_classification");
                object.sensorMaterials = value.is_null() ? nullptr :
                    VoxelSensorMaterials::load(value, *object.volume, object.material);
                topology = true;
            }
        }
        else if(kind=="pose_track") {
            found->second.poseTrack=parsePoseTrack(command.at("keys"));
            if(command.contains("motion_response")) {
                const auto response=command.at("motion_response").get<std::string>();
                if(response!="waves"&&response!="gusts"&&response!="none")
                    throw std::invalid_argument("unknown track environment response");
                found->second.motionResponse=response=="waves"?VoxelMotionResponse::Waves:
                    response=="gusts"?VoxelMotionResponse::Gusts:VoxelMotionResponse::None;
            }
        }
        else if(kind=="sensor_paint") {
            auto& o=found->second;
            const auto patches=command.contains("patches") ? command.at("patches")
                : json::array({{{"material",command.at("material")},{"region",command.at("region")}}});
            if (!patches.is_array() || patches.empty() || patches.size()>1025)
                throw std::invalid_argument("invalid spectral paint batch");
            bool radarEdited=false;
            for (const auto& entry : patches) {
                const auto& patch=entry.at("material");
                if (!patch.is_object() || patch.empty() || patch.contains("density_kg_m3") || patch.contains("color_rgba"))
                    throw std::invalid_argument("spectral paint requires optical/thermal/radar properties only");
                radarEdited|=patch.contains("radar");
            }
            const auto initialMaterial=o.material;
            auto base=o.material;
            json radarFallback;
            if(o.earth && radarEdited){
                const auto& parameters=o.earth->materials();
                const auto& radar=parameters.at("radar_x_params");
                radarFallback={{"dielectric_real",radar.at("dielectric_real")},
                    {"dielectric_imag",radar.at("dielectric_imag")},{"surface_rough",radar.at("surface_rough")},
                    {"sigma0_db",parameters.at("sar_c_params").at("sigma0_db")}};
                if(!base.contains("radar"))base["radar"]=radarFallback;
            }
            // Keep the object defaults and the per-cell chart in agreement.
            // Whole-object edits update both; local edits never leak into defaults.
            for(const auto& entry:patches)if(entry.at("region").is_null()){
                const auto& patch=entry.at("material");
                auto merged=base;
                merged.update(patch);
                if(base.contains("radar")&&patch.contains("radar")){
                    auto radar=base.at("radar");
                    radar.update(patch.at("radar"));
                    merged["radar"]=std::move(radar);
                }
                o.material=material(merged);
                base=o.material;
                if(patch.contains("rho_tv"))o.provenance.erase("scientific_material");
            }
            if(o.sensorMaterials || patches.size()!=1 || !patches[0].at("region").is_null()) {
                auto chart=o.sensorMaterials?o.sensorMaterials:VoxelSensorMaterials::load(
                    {{"palette",json::array({json::object()})}},*o.volume,initialMaterial);
                o.sensorMaterials=chart->paint(*o.volume,patches,radarFallback);
                for(const auto& entry:patches)if(entry.at("material").contains("rho_tv"))
                    o.provenance.erase("scientific_landcover");
            }
            o.provenance["sensor_properties_source"]="user-authored";
            topology=true;
        }
        else if(kind=="terrain_brush") {
            auto& o=found->second;if(!o.earth||o.body.motion!="static"||!o.parentId.empty())throw std::invalid_argument("terrain brush requires a static Earth root");
            auto result=o.earth->sculpt(o.volume,command.at("brush"));o.earth=std::move(result.patch);o.volume=std::move(result.volume);pruneVoxelBodyTopology(o);o.collision.reset();o.geometry.reset();o.provenance["authored_height_edits"]=true;topology=true;
        }
        else if(kind=="voxel_boolean") {
            auto& o=found->second;
            if(o.earth)throw std::invalid_argument("georeferenced terrain uses the terrain brush");
            if(auto volume=voxelBoolean(*o.volume,command)) {
                o.volume=std::move(volume);
                pruneVoxelBodyTopology(o);
                o.collision.reset();
                o.geometry.reset();
                topology=true;
            }
        }
        else if(kind=="visual_paint") {
            auto& paint=found->second.provenance["visual_paint"];
            if(paint.is_null())paint=json::array();
            if(paint.size()>=128)throw std::invalid_argument("visual paint region limit exceeded");
            paint.push_back(visualPaint(command));
            topology=true;
        }
        else if(kind=="terrain_mode") {
            auto& o=found->second;if(!o.earth)throw std::invalid_argument("terrain_mode requires an Earth object");
            o.terrainMode=command.at("mode").get<std::string>();topology=true;
        }
        else if(kind=="physics") {
            auto& o=found->second;o.basePose=o.pose(current->tick,current->fixedStep);o.motionOriginTick=current->tick;
            auto input=command;input["anchor_cells"]=o.anchors();input["broken_bonds"]=o.brokenBonds;input["parent_id"]=o.parentId;
            if(command.value("merge",false)){
                auto configured=encodeVoxelBody(o);
                configured.update(command.at("physics"));
                if(configured.contains("crush")&&configured.at("crush").is_null())configured.erase("crush");
                input["physics"]=std::move(configured);
            }
            const auto bonds=o.brokenBonds;o.brokenBonds.clear();
            const bool resetSupport=command.at("physics").contains("support");validateVoxelBody(o,input,!resetSupport);
            if(resetSupport)o.brokenBonds=bonds;topology=true;
        }
        else throw std::invalid_argument("unknown voxel edit kind: "+kind);
    }
    for(const auto& queued:impl_->pending)if(!next->objects.count(queued.value.at("object").get<std::string>()))
        throw std::invalid_argument("cancel pending events before deleting their object");
    voxel::advance(*next,false,topology);
    // A same-tick weather publication does not invalidate physical contacts.
    if(prepared||commands.size()!=1||commands.front().at("kind")!="environment")next->contacts.clear();
    // Retain only assets used by the published scene; repeated imports/deletes
    // must not retain every historical volume for the lifetime of the editor.
    std::set<const VoxelTerrain*> used;for(const auto& [id,o]:next->objects)used.insert(o.volume.get());
    for(auto i=cache.begin();i!=cache.end();)if(!used.count(i->second.get()))i=cache.erase(i);else ++i;
    impl_->publish(next);impl_->assets.swap(cache);
}
uint64_t VoxelScene::schedule(const json& value) {
    impl_->own();if(impl_->nextSequence>=maxTick)throw std::overflow_error("voxel event sequence exhausted");if(impl_->pending.size()+snapshot()->journal.size()>=maxEvents)throw std::invalid_argument("voxel event budget exceeded");
    auto e=event(value,*snapshot(),impl_->nextSequence);impl_->pending.push_back(e);sort(impl_->pending);return impl_->nextSequence++;
}
void VoxelScene::cancel(uint64_t sequence) {
    impl_->own();auto& pending=impl_->pending;auto found=std::find_if(pending.begin(),pending.end(),[&](const auto& e){return e.sequence==sequence;});
    if(found==pending.end())throw std::invalid_argument("unknown pending voxel event");pending.erase(found);
}
VoxelScene::Advance VoxelScene::advanceTo(double seconds,uint32_t budget) {
    return advanceTo(seconds,budget,nullptr);
}
VoxelScene::Advance VoxelScene::advanceTo(double seconds,uint32_t budget,tasks::InstanceTasks* executor,const MotionStep& motion) {
    impl_->own();if(!std::isfinite(seconds)||seconds<0||!budget||budget>1024)throw std::invalid_argument("invalid voxel advance target/budget");
    const auto initial=snapshot();const double ticks=std::floor(seconds/initial->fixedStep+1e-8);
    if(ticks>maxTick||ticks<double(initial->tick))throw std::invalid_argument("voxel scene cannot rewind; restore a checkpoint");
    const uint64_t target=uint64_t(ticks);Advance result;
    const auto elapsed=[](const auto begin){return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();};
    if(impl_->paused){result.pendingSteps=target-initial->tick;return result;}
    while(result.steps<budget&&snapshot()->tick<target) {
        auto next=std::make_shared<VoxelSceneSnapshot>(*snapshot());voxel::advance(*next,true,false);
        synchronizePoseTracks(*next,executor);
        if(motion)motion(*snapshot(),*next);
        auto physics=[&](size_t){impl_->dynamics.step(*snapshot(),*next);};
        if(executor)executor->run(tasks::Stage::Physics,1,physics);
        else physics(0);
        result.buoyancyMs+=impl_->dynamics.buoyancyMs;result.waterDragMs+=impl_->dynamics.waterDragMs;result.waterMs+=impl_->dynamics.waterMs;
        synchronizeVoxelRotorPoses(*next);
        size_t consumed=0;bool changed=false;
        for(const auto& e:impl_->pending) {
            if(e.tick>next->tick)break;
            const auto id=e.value.at("object").get<std::string>();auto& targetObject=next->objects.at(id);
            size_t removed=0,moved=0;VoxelFractureResult fracture;
            const auto kind=e.value.at("kind").get<std::string>();
            if(kind=="damage"||kind=="settle") {
                VoxelTerrainPhysics physics(targetObject.volume);
                if(kind=="damage") {
                    const auto begin=std::chrono::steady_clock::now();
                    auto point=triple(e.value.at("point_m"),"damage point");
                    if(e.value.value("space",std::string("scene"))=="scene")point=glm::inverse(targetObject.pose(next->tick,next->fixedStep))*point;
                    removed=physics.damage({point,{0,0,0},e.value.value("energy_j",0.),e.value.value("radius_m",0.)});
                    result.damageCarveMs+=elapsed(begin);
                } else {moved=physics.collapse();if(moved&&targetObject.sensorMaterials)targetObject.sensorMaterials=targetObject.sensorMaterials->settled(*targetObject.volume);}
                if(removed||moved) {
                    const auto begin=std::chrono::steady_clock::now();
                    targetObject.volume=physics.commit();targetObject.collision.reset();changed=true;
                    if(removed)result.damageVolumeMs+=elapsed(begin);
                    if(!targetObject.volume->occupiedCount()){targetObject.velocity=glm::dvec3{};targetObject.angularVelocity=glm::dvec3{};}
                    fracture=fractureVoxelObject(*next,id);
                    const double impulse=e.value.value("blast_impulse_ns",0.);
                    if(kind=="damage"&&impulse>0.) {
                        auto origin=triple(e.value.at("point_m"),"blast origin");
                        if(e.value.value("space",std::string("scene"))=="object")
                            origin=targetObject.pose(next->tick,next->fixedStep)*origin;
                        auto ids=fracture.fragments;ids.push_back(id);
                        double mass=0.;
                        for(const auto& piece:ids) {
                            const auto& body=next->objects.at(piece);
                            if(body.body.motion=="dynamic")mass+=body.massKg();
                        }
                        for(const auto& piece:ids) {
                            auto& body=next->objects.at(piece);
                            if(body.body.motion!="dynamic"||body.massKg()<=0.)continue;
                            const auto centre=body.pose(next->tick,next->fixedStep)*body.localCentreOfMass();
                            auto direction=centre-origin;
                            direction=glm::length(direction)>.001 ? glm::normalize(direction) : glm::dvec3(0,1,0);
                            impl_->dynamics.impulse(body,next->tick,next->fixedStep,centre,
                                                   direction*(impulse*body.massKg()/mass));
                        }
                    }
                }
            } else if(kind=="fracture") {const auto mode=targetObject.terrainMode;fracture=fractureVoxelObject(*next,id,&e.value);changed=changed||!fracture.fragments.empty()||mode!=targetObject.terrainMode;}
            else if(kind=="terrain_mode") {
                const auto mode=e.value.at("mode").get<std::string>();
                if(mode=="hd"&&targetObject.body.motion!="static")throw std::invalid_argument("moving terrain fragments require voxel mode");
                changed=changed||targetObject.terrainMode!=mode;targetObject.terrainMode=mode;
            }
            else {
                auto point=triple(e.value.at("point_m"),"impulse point");auto impulse=triple(e.value.at("impulse_ns"),"impulse");
                if(e.value.value("space",std::string("object"))=="object") {
                    const auto placement=targetObject.pose(next->tick,next->fixedStep);point=placement*point;
                    const auto direction=placement*glm::dvec4(impulse,0);impulse={direction.x,direction.y,direction.z};
                }
                impl_->dynamics.impulse(targetObject,next->tick,next->fixedStep,point,impulse);
            }
            next->journal.push_back({{"sequence",e.sequence},{"tick",next->tick},{"event",e.value},{"removed_voxels",removed},{"settled_voxels",moved},
                {"broken_bonds",fracture.brokenBonds},{"fracture_energy_j",fracture.spentEnergy},{"fragments",fracture.fragments}});++consumed;
        }
        std::optional<std::chrono::steady_clock::time_point> crushBegin;
        if(!impl_->dynamics.impacts.empty()){
            size_t cells=0,meshCounts[2]={};
            for(const auto& [id,o]:next->objects){
                cells+=o.volume->cellCount();
                meshCounts[staticStructure(o)]+=o.surface().vertices().size();
            }
            for(const auto& [id,impact]:impl_->dynamics.impacts){
                if(impact.impulse<=0.)continue;
                auto& o=next->objects.at(id);
                if(o.volume!=snapshot()->objects.at(id).volume)continue;
                if(!crushBegin)crushBegin=std::chrono::steady_clock::now();
                auto& vertices=meshCounts[staticStructure(o)];
                const auto beforeCells=o.volume->cellCount(),beforeVertices=o.surface().vertices().size();
                if(cells>maxSceneCells||vertices>maxSceneVertices)continue;
                if(crushVoxelObject(o,next->tick,next->fixedStep,impact,maxSceneCells-cells+beforeCells,
                                     maxSceneVertices-vertices+beforeVertices)){
                    cells=cells-beforeCells+o.volume->cellCount();
                    vertices=vertices-beforeVertices+o.surface().vertices().size();
                    ++result.crushedBodies;changed=true;
                }
            }
        }
        if(changed){
            const auto begin=std::chrono::steady_clock::now();
            budgets(*next);
            const auto previous=snapshot();
            for(const auto& [id,object]:next->objects)if(object.earth&&object.geometry) {
                const auto old=previous->objects.find(id);
                if(old!=previous->objects.end()&&old->second.geometry==object.geometry)continue;
                const auto stats=voxelEarthMeshStats(object.surface());
                result.terrainMeshMs+=stats.ms;result.terrainMeshStitchMs+=stats.stitchMs;
                result.terrainMeshRebuilt+=stats.rebuilt;result.terrainMeshReused+=stats.reused;
            }
            const auto collisionBegin=std::chrono::steady_clock::now();
            result.topologyRefreshMs+=std::chrono::duration<double,std::milli>(collisionBegin-begin).count();
            const auto terrain=impl_->dynamics.detect(*next,.001,previous.get());
            result.terrainBvhMs+=terrain.ms;
            result.terrainBvhRebuilt+=terrain.rebuilt;
            result.terrainBvhReused+=terrain.reused;
            result.collisionRefreshMs+=elapsed(collisionBegin);
        }
        if(crushBegin)result.crushMs+=std::chrono::duration<double,std::milli>(
            std::chrono::steady_clock::now()-*crushBegin).count();
        if(changed)++next->contentRevision;
        impl_->publish(next);
        impl_->pending.erase(impl_->pending.begin(),impl_->pending.begin()+consumed);
        ++result.steps;result.events+=consumed;
    }
    result.pendingSteps=target-snapshot()->tick;return result;
}
void VoxelScene::importPrepared(VoxelSceneSnapshotPtr prepared,uint64_t revision){
    if(!prepared)throw std::invalid_argument("empty prepared import");
    edit(json::array(),revision,std::move(prepared));
}
void VoxelScene::restoreAuthored(VoxelSceneSnapshotPtr before,uint64_t revision) {
    impl_->own();
    const auto current=snapshot();
    if(!impl_->paused||!before||current->revision!=revision||before->tick!=current->tick||
       before->fixedStep!=current->fixedStep||!sameChart(before->anchor,current->anchor))
        throw std::logic_error("cannot undo across another edit or simulation step");
    for(const auto& event:impl_->pending)
        if(!before->objects.count(event.value.at("object").get<std::string>()))
            throw std::invalid_argument("cancel pending events before undoing their object");
    auto restored=std::make_shared<VoxelSceneSnapshot>(*before);
    restored->revision=current->revision;
    restored->contentRevision=current->contentRevision;
    voxel::advance(*restored,false,true);
    impl_->publish(restored);
    impl_->assets.clear();
}
namespace {
json checkpointHeader(const VoxelSceneSnapshotPtr& current) {
    const auto& a=current->anchor;
    uint64_t nextSequence=1;for(const auto& e:current->journal)nextSequence=std::max(nextSequence,e.at("sequence").get<uint64_t>()+1);
    json result={{"format","voxel-scene-checkpoint-v1"},{"coordinates","east-up-south-metres"},{"fixed_step_seconds",current->fixedStep},
        {"dynamics_model",std::any_of(current->objects.begin(),current->objects.end(),[](const auto& pair){return bool(pair.second.earth);})?"face-bonds-bullet-earth-v1":"face-bonds-bullet-v1"},{"bullet_version",vsgraysim::adapters::bulletVersion()},
        {"gravity_mps2",{current->gravity.x,current->gravity.y,current->gravity.z}},{"next_fragment",current->nextFragment},
        {"utc_origin",current->utcOrigin},{"weather",current->weather.encode()},{"geo_anchor",{{"lat",a.lat_deg},{"lon",a.lon_deg},{"alt",a.alt_m},{"heading_deg",a.heading_deg}}},
        {"revision",current->revision},{"content_revision",current->contentRevision},{"tick",current->tick},
        {"paused",true},{"next_sequence",nextSequence},{"journal",current->journal},{"pending_events",json::array()}};
    if(current->ocean)result["ocean"]=current->ocean->encode();
    return result;
}
}
namespace {
json encodeVoxelCheckpoint(VoxelSceneSnapshotPtr current,bool shareVolumes) {
    if(!current)throw std::invalid_argument("empty scene snapshot");auto objects=json::array();
    json patches=json::object(),appearances=json::object();std::map<const VoxelSurfaceAppearance*,std::string> appearanceRefs;std::map<const VoxelEarthPatch*,std::string> references;
    std::map<const VoxelTerrain*,std::string_view> volumeOwners;
    for(const auto& [id,o]:current->objects) {
        std::string ref;
        if(o.earth) {
            auto found=references.find(o.earth.get());
            if(found==references.end()) {ref="earth-patch-"+std::to_string(references.size()+1);references.emplace(o.earth.get(),ref);patches[ref]=o.earth->encode();}
            else ref=found->second;
        }
        auto encoded=encodedObject(o,ref);
        if(shareVolumes) {
            const auto [owner,inserted]=volumeOwners.emplace(o.volume.get(),id);
            if(!inserted) {
                encoded["shared_volume_of"]=owner->second;
                objects.push_back(std::move(encoded));
                continue;
            }
        }
        encoded["volume"]=o.volume->encodeVolume(false);
        if(const auto source=o.volume->appearance()) {
            auto [entry,inserted]=appearanceRefs.emplace(source.get(),"surface-"+std::to_string(appearanceRefs.size()+1));
            if(inserted)appearances[entry->second]=encodeVoxelSurfaceAppearance(*source);encoded["volume"]["surface_appearance_ref"]=entry->second;
        }
        objects.push_back(std::move(encoded));
    }
    auto result=checkpointHeader(current);result["objects"]=std::move(objects);
    if(!appearances.empty())result["surface_appearances"]=std::move(appearances);
    if(!patches.empty())result["earth_patches"]=std::move(patches);return result;
}
}
json encodeVoxelSceneSnapshot(VoxelSceneSnapshotPtr current) {
    return encodeVoxelCheckpoint(std::move(current),false);
}
namespace {
constexpr uint64_t liveRevisionBudget = VoxelLiveArchiveReader::revisionBytes;
constexpr uint64_t liveHistoryBudget = 2 * liveRevisionBudget;

void removeLiveFile(const fs::path& path) {
    std::error_code error;
    fs::remove(path,error);
}
uint64_t writeLiveFile(const fs::path& path,const json& value) {
    const auto data=value.dump();
    if(data.size()>256ULL*1024*1024)throw std::runtime_error("live voxel geometry exceeds document budget");
    auto temporary=path;
    temporary += ".pending";
    try {
        std::ofstream stream(temporary,std::ios::binary);
        stream.write(data.data(),data.size());
        stream.close();
        if(!stream)throw std::runtime_error("cannot write live voxel geometry");
        fs::rename(temporary,path);
    } catch(...) {
        removeLiveFile(temporary);
        throw;
    }
    return data.size();
}
fs::path componentPath(const fs::path& root,uint64_t key) {
    return root/("component-"+std::to_string(key)+".json");
}
}

struct VoxelLiveArchiveWriter::Impl {
    struct Component {
        fs::path path;
        uint64_t key=0,bytes=0;
        ~Component(){removeLiveFile(path);}
    };
    struct Revision {
        std::weak_ptr<const VoxelSceneSnapshot> snapshot;
        fs::path path;
        uint64_t bytes=0;
        std::map<uint64_t,std::shared_ptr<const Component>> components;
    };
    fs::path directory;
    uint64_t next=0;
    std::map<std::weak_ptr<const void>,std::weak_ptr<const Component>,std::owner_less<>> cache;
    std::deque<Revision> revisions;

    explicit Impl(std::string path):directory(std::move(path)) {}

    uint64_t store(Revision& revision,const std::shared_ptr<const void>& identity,
                   const std::function<json()>& encode) {
        auto& entry=cache[identity];
        auto component=entry.lock();
        if(!component) {
            auto created=std::make_shared<Component>();
            created->key=++next;
            created->path=componentPath(directory,created->key);
            created->bytes=writeLiveFile(created->path,encode());
            entry=component=std::move(created);
        }
        revision.components.emplace(component->key,component);
        return component->key;
    }
    void trim() {
        auto bytes=[&]{
            uint64_t total=0;
            std::set<uint64_t> counted;
            for(const auto& revision:revisions) {
                total+=revision.bytes;
                for(const auto& [key,component]:revision.components)
                    if(counted.insert(key).second)total+=component->bytes;
            }
            return total;
        };
        while(revisions.size()>8||bytes()>liveHistoryBudget) {
            removeLiveFile(revisions.front().path);
            revisions.pop_front();
        }
        for(auto it=cache.begin();it!=cache.end();)
            if(it->second.expired())it=cache.erase(it);else ++it;
    }
};

VoxelLiveArchiveWriter::VoxelLiveArchiveWriter(std::string directory):impl_(std::make_unique<Impl>(std::move(directory))) {}
VoxelLiveArchiveWriter::~VoxelLiveArchiveWriter()=default;
std::string VoxelLiveArchiveWriter::publish(VoxelSceneSnapshotPtr snapshot) {
    auto& writer=*impl_;
    if(!writer.revisions.empty()&&writer.revisions.back().snapshot.lock()==snapshot)
        return writer.revisions.back().path.string();
    Impl::Revision revision;
    revision.snapshot=snapshot;
    auto document=checkpointHeader(snapshot);
    document["objects"]=json::array();
    auto earthRefs=json::object();
    for(const auto& [id,object]:snapshot->objects) {
        std::string patch;
        if(object.earth) {
            const auto key=writer.store(revision,object.earth,[&]{return object.earth->encode();});
            patch="earth-"+std::to_string(key);
            earthRefs[patch]=key;
        }
        auto item=encodedObject(object,patch);
        // Optional broad phase for immutable, independently pageable objects.
        // Include both the occupied grid and any overhanging reconstructed skin.
        if(snapshot->ocean && object.body.motion=="static" && object.parentId.empty() &&
           !object.poseTrack && !object.rotor && (object.role=="structure"||object.role=="terrain")) {
            auto low=object.volume->gridOrigin();
            const auto n=object.volume->dimensions();
            auto high=low+glm::dvec3(n[0],n[1],n[2])*object.volume->resolution_m;
            for(const auto& point:object.surface().vertices()) {
                low=glm::min(low,point);
                high=glm::max(high,point);
            }
            item["query_extent"]={low.x,low.y,low.z,high.x,high.y,high.z};
        }
        item["volume_ref"]=writer.store(revision,object.volume,[&]{return object.volume->encodeVolume(false);});
        if(const auto appearance=object.volume->appearance())
            item["appearance_ref"]=writer.store(revision,appearance,[&]{return encodeVoxelSurfaceAppearance(*appearance);});
        document["objects"].push_back(std::move(item));
    }
    revision.path=writer.directory/("geometry-"+std::to_string(snapshot->contentRevision)+"-"+std::to_string(++writer.next)+".json");
    revision.bytes=writeLiveFile(revision.path,{{"format",VoxelLiveArchiveReader::format},
        {"checkpoint",std::move(document)},{"earth_refs",std::move(earthRefs)}});
    uint64_t total=revision.bytes;
    for(const auto& [key,component]:revision.components)total+=component->bytes;
    if(total>liveRevisionBudget) {
        removeLiveFile(revision.path);
        throw std::runtime_error("live voxel geometry exceeds revision budget");
    }
    writer.revisions.push_back(std::move(revision));
    writer.trim();
    return writer.revisions.back().path.string();
}

struct VoxelLiveArchiveReader::Impl {
    fs::path directory;
    std::map<uint64_t,std::weak_ptr<const VoxelTerrain>> volumes;
    std::map<uint64_t,std::weak_ptr<const VoxelSurfaceAppearance>> appearances;
    std::map<uint64_t,std::weak_ptr<const VoxelEarthPatch>> patches;

    template<class Asset,class Decode>
    std::shared_ptr<const Asset> resolve(std::map<uint64_t,std::weak_ptr<const Asset>>& cache,uint64_t key,Decode decode) {
        auto& entry=cache[key];
        if(auto cached=entry.lock())return cached;
        const auto path=componentPath(directory,key);
        std::ifstream stream(path,std::ios::binary);
        if(!stream)throw std::runtime_error("missing live voxel component: "+path.string());
        auto asset=decode(json::parse(stream));
        entry=asset;
        return asset;
    }
};

VoxelLiveArchiveReader::VoxelLiveArchiveReader():impl_(std::make_unique<Impl>()) {}
VoxelLiveArchiveReader::~VoxelLiveArchiveReader()=default;
VoxelSceneSnapshotPtr VoxelLiveArchiveReader::read(const json& manifest,const std::string& path,VoxelSceneSnapshotPtr previous) {
    if(manifest.at("format")!=format)throw std::invalid_argument("unsupported live voxel geometry format");
    auto& reader=*impl_;
    const auto directory=fs::path(path).parent_path();
    if(reader.directory!=directory) {
        reader=Impl{};
        reader.directory=directory;
        previous.reset();
    }
    VoxelScene::LiveGeometry assets;
    assets.previous=std::move(previous);
    std::map<uint64_t,uint64_t> sizes;
    uint64_t total=fs::file_size(path);
    auto component=[&](const json& entry){
        const auto key=integer(entry,maxTick,"live voxel component");
        if(!key)throw std::invalid_argument("invalid live voxel component key");
        if(!sizes.count(key)) {
            const auto file=componentPath(directory,key);
            const auto size=fs::file_size(file);
            if(size>liveRevisionBudget-total)throw std::invalid_argument("live voxel geometry exceeds revision budget");
            total+=size;
            sizes.emplace(key,size);
        }
        return key;
    };
    const auto& refs=manifest.at("earth_refs");
    const auto& checkpoint=manifest.at("checkpoint");
    const auto& objects=checkpoint.at("objects");
    if(checkpoint.at("format")!="voxel-scene-checkpoint-v1"||!refs.is_object()||refs.size()>maxObjects||
       !objects.is_array()||objects.size()>maxObjects||total>liveRevisionBudget)
        throw std::invalid_argument("invalid live voxel geometry manifest");
    for(const auto& [name,entry]:refs.items())
        assets.patches.emplace(identity(name),reader.resolve(reader.patches,component(entry),VoxelEarthPatch::decode));
    for(const auto& item:objects) {
        const auto key=component(item.at("volume_ref"));
        const auto appearance=item.contains("appearance_ref")?component(item.at("appearance_ref")):0;
        auto volume=reader.resolve(reader.volumes,key,[&](const json& document){
            const auto surface=appearance?reader.resolve(reader.appearances,appearance,[&](const json& encoded){
                return decodeVoxelSurfaceAppearance(encoded,document.at("cell_size_m").get<double>());
            }):nullptr;
            return VoxelTerrain::decodeVolume(document,surface);
        });
        assets.volumes.emplace(identity(item.at("id")),std::move(volume));
    }
    auto result=VoxelScene::load(checkpoint,path,&assets)->snapshot();
    auto prune=[](auto& cache){
        for(auto it=cache.begin();it!=cache.end();)
            if(it->second.expired())it=cache.erase(it);else ++it;
    };
    prune(reader.volumes);
    prune(reader.appearances);
    prune(reader.patches);
    return result;
}
json VoxelScene::checkpoint() const {
    return checkpoint(false);
}
json VoxelScene::checkpointForWorker() const {
    return checkpoint(true);
}
json VoxelScene::checkpoint(bool shareVolumes) const {
    impl_->own();auto result=encodeVoxelCheckpoint(snapshot(),shareVolumes);result["paused"]=impl_->paused;result["next_sequence"]=impl_->nextSequence;
    for(const auto& e:impl_->pending){auto value=e.value;value["sequence"]=e.sequence;result["pending_events"].push_back(std::move(value));}return result;
}
void VoxelScene::saveCheckpoint(const std::string& filename) const {
    const auto document=checkpoint();const auto destination=fs::absolute(filename);
    if(!fs::is_directory(destination.parent_path()))throw std::invalid_argument("checkpoint parent directory does not exist");
    static std::atomic<uint64_t> nonce{0};
    const auto temporary=destination.string()+".tmp-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(nonce++);
    try {
        // Whitespace can multiply a detailed model atlas/corner checkpoint size.
        // A self-contained checkpoint holds the entire live revision.
        const auto bytes=document.dump();if(bytes.size()+1>VoxelLiveArchiveReader::revisionBytes)throw std::runtime_error("voxel checkpoint exceeds revision budget");
        {std::ofstream out(temporary,std::ios::binary|std::ios::trunc);if(!out)throw std::runtime_error("cannot create checkpoint temporary file");out<<bytes<<'\n';out.flush();if(!out)throw std::runtime_error("checkpoint write failed");out.close();if(!out)throw std::runtime_error("checkpoint close failed");}
        fs::rename(temporary,destination);
    } catch(...) {std::error_code error;fs::remove(temporary,error);throw;}
}
std::optional<VoxelSceneHit> VoxelScene::raycast(const glm::dvec3& origin,const glm::dvec3& direction,double distance)const {
    return raycastVoxelScene(*snapshot(),origin,direction,distance);
}
static glm::dvec3 checkedRayDirection(const glm::dvec3& origin,const glm::dvec3& direction,double distance) {
    const double length=glm::length(direction);
    if(!std::isfinite(glm::length(origin))||!std::isfinite(length)||length<1e-12||!std::isfinite(distance)||distance<0)
        throw std::invalid_argument("invalid scene ray");
    return direction/length;
}
std::optional<VoxelSceneHit> VoxelScene::rigidRaycast(const glm::dvec3& origin,const glm::dvec3& direction,double distance) {
    impl_->own();
    return impl_->dynamics.raycast(*snapshot(),origin,checkedRayDirection(origin,direction,distance),distance);
}
std::optional<VoxelSceneHit> raycastVoxelScene(const VoxelSceneSnapshot& current,const glm::dvec3& origin,const glm::dvec3& direction,double distance,bool terrainOnly,std::string_view objectId) {
    std::optional<VoxelSceneHit> result;const auto ray=checkedRayDirection(origin,direction,distance);
    const auto visit=[&](const auto& id,const auto& o) {
        if(terrainOnly&&o.role!="terrain")return;
        const auto pose=o.pose(current.tick,current.fixedStep),inverse=glm::inverse(pose);
        const auto d=inverse*glm::dvec4(ray,0.);glm::dvec3 point,normal;
        const bool hit=o.earth?o.surface().intersectLocal(inverse*origin,{d.x,d.y,d.z},distance,point,normal):
            o.collision->intersectLocal(inverse*origin,{d.x,d.y,d.z},distance,point,normal);
        if(!hit)return;
        const auto world=pose*point;const double along=glm::dot(world-origin,ray);
        if(result&&along>=result->distance)return;
        const auto n=pose*glm::dvec4(normal,0.);result=VoxelSceneHit{id,along,world,{n.x,n.y,n.z}};
    };
    if(objectId.empty())for(const auto& [id,o]:current.objects)visit(id,o);
    else if(const auto it=current.objects.find(std::string(objectId));it!=current.objects.end())visit(it->first,it->second);
    return result;
}
std::optional<VoxelSurfaceCell> pickVoxelSurfaceCell(const VoxelSceneObject& object,const glm::dvec3& localOrigin,
                                                    const glm::dvec3& localDirection,double localRange) {
    const auto& surface=object.surface();
    const auto& owners=surface.triangleCells();
    if (owners.size()*3!=surface.indices().size()) return {};
    glm::dvec3 hit,normal;
    uint32_t triangle;
    if (!surface.intersectLocal(localOrigin,localDirection,localRange,hit,normal,&triangle)) return {};
    const auto owner=owners[triangle];
    const auto& volume=*object.volume;
    if (owner>=volume.cellCount() || !volume.cells()[owner]) return {};
    const auto n=volume.dimensions();
    const auto area=uint32_t(n[0]*n[1]);
    const int x=int(owner%n[0]),y=int(owner/n[0]%n[1]),z=int(owner/area);
    const double size=volume.resolution_m;
    return VoxelSurfaceCell{{x,y,z},volume.gridOrigin()+glm::dvec3(x+.5,y+.5,z+.5)*size,size};
}
}
