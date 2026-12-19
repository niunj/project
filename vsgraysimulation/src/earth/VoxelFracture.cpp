#include <vsgraysim/asset_runtime/Budget.h>
#include "VoxelDynamics.h"
#include "VoxelTerrain.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <limits>
#include <vsgraysim/earth/VoxelSpatialMath.h>
#include <stdexcept>
namespace vsgraysim::earth {
namespace {
using json=nlohmann::json;
double field(const json& j,const char* key,double fallback,double low,double high) {
    const double value=j.value(key,fallback);
    if(!std::isfinite(value)||value<low||value>high)throw std::invalid_argument(std::string("invalid physics ")+key);
    return value;
}
struct BodyGrid : voxel::Grid {
    explicit BodyGrid(const VoxelTerrain& v):voxel::Grid(v.grid()),cells(v.cells()){}
    bool solid(uint32_t i)const{return i<cells.size()&&cells[i];}
private:
    const voxel::Occupancy& cells;
};
bool containsBallast(const VoxelSceneObject& o){if(o.body.ballastMassKg<=0)return false;const auto p=(o.body.ballastPosition-o.volume->gridOrigin())/o.volume->resolution_m;const auto n=o.volume->dimensions();int i[3];for(int a=0;a<3;++a){i[a]=int(std::floor(p[a]));if(i[a]<0||i[a]>=n[a])return false;}return o.volume->cells()[(size_t(i[2])*n[1]+i[1])*n[0]+i[0]];}

}
void validateVoxelBody(VoxelSceneObject& object,const json& source,bool checkpoint) {
    const auto value=source.value("physics",json::object());
    if(!value.is_object())throw std::invalid_argument("physics must be an object");
    const std::set<std::string> allowed{"motion","fracture","support","fracture_energy_j_m2","friction","restitution","linear_damping","angular_damping","ballast","crush"};
    for(auto it=value.begin();it!=value.end();++it)if(!allowed.count(it.key()))throw std::invalid_argument("unknown physics field: "+it.key());
    auto& b=object.body;b.motion=value.value("motion",std::string("prescribed"));
    if(b.motion!="prescribed"&&b.motion!="static"&&b.motion!="dynamic")throw std::invalid_argument("invalid voxel motion mode");
    b.fracture=value.value("fracture",false);
    b.fractureEnergyPerArea=field(value,"fracture_energy_j_m2",1000,1e-6,1e12);
    b.friction=field(value,"friction",.6,0,2);b.restitution=field(value,"restitution",.1,0,1);
    b.linearDamping=field(value,"linear_damping",.02,0,1);b.angularDamping=field(value,"angular_damping",.02,0,1);
    b.crushRadius=0.;
    if(value.contains("crush")){
        const auto& crush=value.at("crush");
        if(!crush.is_object())throw std::invalid_argument("physics.crush must be an object");
        for(const auto& entry:crush.items())
            if(entry.key()!="radius_m"&&entry.key()!="yield_speed_mps"&&entry.key()!="max_strain")
                throw std::invalid_argument("unknown impact deformation option: "+entry.key());
        if(object.role!="target"||object.earth)throw std::invalid_argument("impact deformation requires a solid target");
        b.crushRadius=field(crush,"radius_m",2.,.05,50.);
        b.crushYieldSpeed=field(crush,"yield_speed_mps",4.,.1,100.);
        b.crushMaxStrain=field(crush,"max_strain",.65,.05,.85);
    }
    if(value.contains("ballast")){const auto& q=value.at("ballast");if(!q.is_object())throw std::invalid_argument("ballast must be an object");for(const auto& item:q.items())if(item.key()!="mass_kg"&&item.key()!="position_m")throw std::invalid_argument("unknown ballast field");b.ballastMassKg=field(q,"mass_kg",0,0,1e12);const auto& p=q.at("position_m");if(!p.is_array()||p.size()!=3)throw std::invalid_argument("ballast position needs three values");for(int a=0;a<3;++a){b.ballastPosition[a]=p[a].get<double>();if(!std::isfinite(b.ballastPosition[a])||std::abs(b.ballastPosition[a])>1e8)throw std::invalid_argument("invalid ballast position");}if(b.ballastMassKg>0&&!containsBallast(object))throw std::invalid_argument("ballast must be inside an occupied voxel");}
    BodyGrid grid(*object.volume);
    const auto declaredSupport=value.value("support",std::string("none"));
    if(declaredSupport!="none"&&declaredSupport!="base"&&declaredSupport!="all")throw std::invalid_argument("invalid voxel support policy");
    b.anchorAll=declaredSupport=="all";
    std::set<uint32_t> anchorCells;
    if(checkpoint) {
        const auto anchors=source.value("anchor_cells",json::array()),bonds=source.value("broken_bonds",json::array());
        if(!anchors.is_array()||anchors.size()>object.volume->cellCount()||!bonds.is_array()||bonds.size()>object.volume->cellCount()*3)throw std::invalid_argument("invalid voxel bond/anchor arrays");
        for(const auto& a:anchors) {
            if(!a.is_number_unsigned()&&!a.is_number_integer())throw std::invalid_argument("invalid anchor index");
            if(a.get<double>()<0||a.get<double>()>=object.volume->cellCount())throw std::invalid_argument("anchor out of range");
            const auto index=a.get<uint32_t>();
            if(!grid.solid(index)||!anchorCells.insert(index).second)throw std::invalid_argument("duplicate or empty anchor cell");
        }
        for(const auto& b:bonds) {
            if(!b.is_number_integer()||b.get<double>()<0||b.get<double>()>=object.volume->cellCount()*3)throw std::invalid_argument("invalid bond index");
            const auto key=b.get<uint64_t>();const int next=grid.neighbour(uint32_t(key/3),int(key%3),1);
            if(next<0||!grid.solid(uint32_t(key/3))||!grid.solid(uint32_t(next))||!object.brokenBonds.insert(key).second)throw std::invalid_argument("invalid/duplicate broken face bond");
        }
        object.parentId=source.value("parent_id",std::string());
    } else {
        const auto support=value.value("support",std::string("none"));
        if(support!="none"&&support!="base"&&support!="all")throw std::invalid_argument("invalid voxel support policy");
        if(support=="all"||(support=="base"&&grid.dimensions()[1]==1))b.anchorAll=true;
        if(support=="base"&&!b.anchorAll)for(uint32_t i=0;i<object.volume->cellCount();++i)
            if(grid.coordinates(i)[1]==0&&grid.solid(i))anchorCells.emplace_hint(anchorCells.end(),i);
    }
    if((!anchorCells.empty()||b.anchorAll)&&b.motion!="static")throw std::invalid_argument("anchored voxels require static motion");
    if(b.motion=="static"&&(glm::length(object.velocity)>0||glm::length(object.angularVelocity)>0))throw std::invalid_argument("static voxel body cannot have velocity");
    if(b.motion=="prescribed"&&glm::length(object.angularVelocity)>0&&
       !object.rotor&&!object.poseTrack&&
       !(checkpoint&&(source.contains("rotor_drive")||source.contains("pose_track"))))
        throw std::invalid_argument("angular motion requires a rotor drive, pose track or dynamic mode");
    object.replaceAnchors(std::move(anchorCells));
}
json encodeVoxelBody(const VoxelSceneObject& o) {
    const auto& b=o.body;
    json encoded={{"motion",b.motion},{"fracture",b.fracture},{"support",b.anchorAll?"all":"none"},{"fracture_energy_j_m2",b.fractureEnergyPerArea},
        {"friction",b.friction},{"restitution",b.restitution},{"linear_damping",b.linearDamping},{"angular_damping",b.angularDamping}};
    if(b.ballastMassKg>0)encoded["ballast"]={{"mass_kg",b.ballastMassKg},{"position_m",{b.ballastPosition.x,b.ballastPosition.y,b.ballastPosition.z}}};
    if(b.crushRadius>0.)encoded["crush"]={{"radius_m",b.crushRadius},
        {"yield_speed_mps",b.crushYieldSpeed},{"max_strain",b.crushMaxStrain}};
    return encoded;
}
glm::dvec3 VoxelSceneObject::localCentreOfMass()const {const double ballast=body.ballastMassKg;if(ballast<=0)return volume->centreOfMass();const double mass=massKg();return (volume->centreOfMass()*(mass-ballast)+body.ballastPosition*ballast)/mass;}

void pruneVoxelBodyTopology(VoxelSceneObject& original) {
    if(original.body.ballastMassKg>0&&!containsBallast(original))original.body.ballastMassKg=0;
    BodyGrid grid(*original.volume);
    const auto& anchors=original.anchors();
    const auto invalid=std::find_if(anchors.begin(),anchors.end(),[&](auto i){return !grid.solid(i);});
    if(invalid!=anchors.end()) {
        std::set<uint32_t> retained(anchors.begin(),invalid);
        for(auto i=std::next(invalid);i!=anchors.end();++i)
            if(grid.solid(*i))retained.emplace_hint(retained.end(),*i);
        original.replaceAnchors(std::move(retained));
    }
    for(auto it=original.brokenBonds.begin();it!=original.brokenBonds.end();) {
        const auto key=*it;const int next=grid.neighbour(uint32_t(key/3),int(key%3),1);
        if(next<0||!grid.solid(uint32_t(key/3))||!grid.solid(uint32_t(next)))it=original.brokenBonds.erase(it);else ++it;
    }
}
VoxelFractureResult fractureVoxelObject(VoxelSceneSnapshot& scene,const std::string& id,const json* event) {
    auto& original=scene.objects.at(id);VoxelFractureResult result;
    pruneVoxelBodyTopology(original);BodyGrid grid(*original.volume);
    if(!original.body.fracture) {if(event)throw std::invalid_argument("enable physics.fracture before breaking face bonds");return result;}
    if(event) {
        auto vector=[](const json& j){return glm::dvec3(j[0].get<double>(),j[1].get<double>(),j[2].get<double>());};
        auto point=vector(event->at("point_m")),normal=vector(event->at("normal"));
        if(event->value("space",std::string("object"))=="scene") {
            const auto inverse=glm::inverse(original.pose(scene.tick,scene.fixedStep));point=inverse*point;
            const auto direction=inverse*glm::dvec4(normal,0);normal=glm::dvec3(direction.x,direction.y,direction.z);
        }
        normal=glm::normalize(normal);const double radius=event->at("radius_m").get<double>();
        const double cost=original.body.fractureEnergyPerArea*std::pow(original.volume->resolution_m,2);
        std::vector<std::pair<double,uint64_t>> candidates;
        original.volume->cells().visitOccupied([&](uint32_t i){
            for(int axis=0;axis<3;++axis) {
                const int next=grid.neighbour(i,axis,1);const uint64_t bond=uint64_t(i)*3+axis;
                if(next<0||!grid.solid(uint32_t(next))||original.brokenBonds.count(bond))continue;
                const auto a=grid.centre(i)-point,b=grid.centre(uint32_t(next))-point;
                const double da=glm::dot(a,normal),db=glm::dot(b,normal);
                if((da<0)==(db<0)||da==db)continue;
                const auto crossing=a+(b-a)*(-da/(db-da));const double d2=glm::dot(crossing,crossing);
                if(d2<=radius*radius)candidates.emplace_back(d2,bond);
            }
        });
        std::sort(candidates.begin(),candidates.end());
        const double energy=event->at("energy_j").get<double>();
        for(const auto& candidate:candidates) {
            if(double(result.brokenBonds+1)*cost>energy*(1+1e-12))break;
            original.brokenBonds.insert(candidate.second);++result.brokenBonds;
        }
        result.spentEnergy=double(result.brokenBonds)*cost;
        if(!result.brokenBonds)return result;
    }
    voxel::Components components;
    try {
        components=voxel::partition(original.volume->grid(),original.volume->cells(),original.brokenBonds,
                                    1+asset::SceneBudget::count(scene.objects).availableFragments());
    } catch(const std::length_error&) {
        throw std::runtime_error("fracture exceeds the dynamic fragment budget; no fragments were discarded");
    }
    auto& pieces=components.pieces;
    const auto& labels=components.labels;
    if(pieces.empty())return result;
    auto anchored=[&](const auto& cells){return original.body.anchorAll||std::any_of(cells.begin(),cells.end(),[&](auto i){return original.anchors().count(i);});};
    std::stable_sort(pieces.begin(),pieces.end(),[&](const auto& a,const auto& b){if(anchored(a)!=anchored(b))return anchored(a);return a.size()>b.size();});
    const auto parent=original;const auto placement=original.pose(scene.tick,scene.fixedStep);
    for(size_t p=0;p<pieces.size();++p) {
        auto piece=parent;piece.basePose=placement;piece.motionOriginTick=scene.tick;
        const bool fixed=parent.body.anchorAll||std::any_of(pieces[p].begin(),pieces[p].end(),[&](auto i){return parent.anchors().count(i);});
        piece.body.motion=fixed?"static":"dynamic";
        if(piece.earth&&!fixed)piece.terrainMode="voxel";
        if(pieces.size()>1&&!p&&fixed&&parent.earth&&parent.parentId.empty()) {
            // Keep the georeferenced root on its original chart. Cropping it
            // would invalidate every column and the shared imagery coordinates.
            auto retained=parent.volume->cells();
            for(size_t other=1;other<pieces.size();++other)
                for(auto i:pieces[other])retained.set(i,false);
            auto root=VoxelTerrain::fromPages(grid,std::move(retained),parent.volume->strict,parent.volume->appearance());
            root->revision=parent.volume->revision;
            piece.volume=std::move(root);
            piece.collision.reset();
            pruneVoxelBodyTopology(piece);
        } else if(pieces.size()>1) {
            std::array<int,3> low=grid.dimensions(),high{0,0,0};
            for(const auto i:pieces[p]){const auto at=grid.coordinates(i);for(int a=0;a<3;++a){low[a]=std::min(low[a],at[a]);high[a]=std::max(high[a],at[a]);}}
            const std::array<int,3> n{high[0]-low[0]+1,high[1]-low[1]+1,high[2]-low[2]+1};
            auto remap=[&](uint32_t i){const auto xyz=grid.coordinates(i);return (uint32_t(xyz[2]-low[2])*n[1]+xyz[1]-low[1])*n[0]+xyz[0]-low[0];};
            voxel::Occupancy occupied(size_t(n[0])*n[1]*n[2]);piece.brokenBonds.clear();
            std::set<uint32_t> anchors;
            for(const auto i:pieces[p]){occupied.set(remap(i),true);if(parent.anchors().count(i))anchors.insert(remap(i));}
            piece.replaceAnchors(std::move(anchors));
            for(const auto key:parent.brokenBonds)if(labels[key/3]==labels[pieces[p][0]]) {
                const int next=grid.neighbour(uint32_t(key/3),int(key%3),1);
                if(next>=0&&labels[next]==labels[pieces[p][0]])piece.brokenBonds.insert(uint64_t(remap(uint32_t(key/3)))*3+key%3);
            }
            const voxel::Grid chart(grid.origin()+glm::dvec3(low[0],low[1],low[2])*grid.cellSize(),
                                    grid.cellSize(),n);
            piece.volume=VoxelTerrain::fromPages(chart,std::move(occupied),false,parent.volume->appearance());
            piece.collision.reset();
        }
        if(piece.body.ballastMassKg>0&&!containsBallast(piece))piece.body.ballastMassKg=0;
        if(p) {
            do{if(scene.nextFragment>=1'000'000'000'000ULL)throw std::overflow_error("fragment sequence exhausted");piece.id="fragment-"+std::to_string(scene.nextFragment++);}while(scene.objects.count(piece.id));
            piece.parentId=parent.id;result.fragments.push_back(piece.id);scene.objects.emplace(piece.id,std::move(piece));
        } else original=std::move(piece);
    }
    // A driven attachment stays with the separated piece nearest its authored
    // mount, instead of keeping a tail rotor on the now distant main fuselage.
    if(!result.fragments.empty())for(auto& [partId,part]:scene.objects) {
        if(!part.rotor||part.rotor->carrier!=id)continue;
        auto nearest=id;double best=std::numeric_limits<double>::max();
        auto candidates=result.fragments;candidates.push_back(id);
        for(const auto& candidate:candidates) {
            const auto& volume=*scene.objects.at(candidate).volume;
            const auto dims=volume.dimensions();
            const VoxelBounds bounds{volume.gridOrigin(),volume.gridOrigin()+
                glm::dvec3(dims[0],dims[1],dims[2])*volume.resolution_m};
            const auto mount=part.rotor->pivot;
            double distance=0.;
            for(int axis=0;axis<3;++axis) {
                const double d=mount[axis]-std::clamp(mount[axis],bounds.min[axis],bounds.max[axis]);
                distance+=d*d;
            }
            if(distance<best){best=distance;nearest=candidate;}
        }
        part.rotor->carrier=nearest;
    }
    return result;
}
}
