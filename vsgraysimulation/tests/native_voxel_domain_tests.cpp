#include "../src/earth/VoxelTerrainPhysics.h"
#include "../src/earth/VoxelSensorMaterials.h"
#include <vsgraysim/earth/VoxelScene.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace vsgraysim::earth;
using Json = nlohmann::json;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void surfaceBounds() {
    struct Triangle final : EarthSurfaceSnapshot {
        Triangle() {
            vertices_={{0.,0.,0.},{1.,0.,0.},{0.,0.,1.}};
            indices_={0,1,2};
        }
        void shift() {
            for(auto& p:vertices_)p.x+=100.;
            invalidateRayIndex();
        }
    } triangle;
    const auto hits=[&](double x) {
        glm::dvec3 hit,normal;
        return triangle.intersectLocal({x,1.,.25},{0.,-1.,0.},2.,hit,normal);
    };
    require(!hits(100.25) && hits(.25),"ray root rejected original surface");
    triangle.shift();
    require(hits(100.25) && !hits(.25),"stale ray bounds after geometry change");
}

void motion() {
    // Rotate about world Y after a nontrivial X rotation. A body-space
    // angular velocity or an XYZW/WXYZ swap cannot pass this projection.
    const auto a = glm::angleAxis(.65,glm::dvec3(1,0,0));
    const auto b = glm::angleAxis(.9,glm::dvec3(0,1,0))*a;
    const auto key = [](double time,const glm::dquat& q) {
        return Json{{"seconds",time},{"position_m",{12.+time,3.,-1.}},
                    {"rotation_xyzw",{q.x,q.y,q.z,q.w}}};
    };
    auto object = Json::parse(R"({"id":"test","source":{"type":"box","dimensions":[4,3,2],"cell_size_m":0.5},
        "material":{"density_kg_m3":500},"physics":{"motion":"prescribed"}})");
    object["pose_track"] = Json::array({key(0.,a),key(1.,b)});
    auto scene = VoxelScene::load({{"format","voxel-scene-v1"},{"fixed_step_seconds",.02},{"objects",{object}}});
    const auto before=scene->snapshot();
    scene->setPaused(false);
    scene->advanceTo(.5,32);
    scene->setPaused(true);
    const auto state=scene->snapshot();
    const auto& body=state->objects.at("test");
    require(state->tick==25 && body.volume==before->objects.at("test").volume,"motion replaced occupancy");
    const glm::dvec3 p(.3,.2,.1);
    const auto expected=glm::dvec3(12.5,3.,-1.)+glm::angleAxis(.45,glm::dvec3(0,1,0))*(a*p);
    require(glm::length(body.pose(state->tick,state->fixedStep)*p-expected)<1e-10,"pose interpolation");
    require(glm::length(body.angularVelocity-glm::dvec3(0.,.9,0.))<1e-10,"angular velocity must use world axes");
    const auto saved=scene->checkpoint();
    const auto restored=VoxelScene::load(saved);
    require(restored->checkpoint()==saved,"checkpoint changed pose-track quaternion order");
}

// Never write back to the survey. Exercise the same publication path as an
// editor, then consume one event on the simulation owner thread.
void surveyEdit(VoxelScene& scene) {
    scene.setPaused(true);
    const auto survey=scene.snapshot();
    bool sawSplit=false;
    for(const auto& [id,obj]:survey->objects) {
        const auto before=scene.snapshot();
        if(!obj.earth||obj.role!="terrain"||obj.volume->occupiedCount()<2)continue;
        const auto grid=obj.volume->grid();
        const auto [nx,ny,nz]=grid.dimensions();
        const auto& mask=obj.volume->cells();
        size_t index=mask.size();
        for(int z=nz/4;z<nz&&index==mask.size();++z)
            for(int y=ny-1;y>=0&&index==mask.size();--y)
                for(int x=nx/4;x<nx;++x)if(mask[grid.index(x,y,z)]){index=grid.index(x,y,z);break;}
        if(index==mask.size())continue;
        const int x=int(index%nx),y=int(index/nx%ny),z=int(index/nx/ny);
        const auto p=grid.centre(x,y,z);
        if(sawSplit) {
            // After verifying a real split, choose a connected patch where
            // this edit needs no additional body slots.
            auto probe=mask;
            probe.set(index,false);
            if(vsgraysim::voxel::partition(grid,probe,obj.brokenBonds).pieces.size()!=1)continue;
        }
        const auto paint=Json::array({{{"kind","sensor_paint"},{"object",id},
            {"region",{{"cell",{x,y,z}}}},{"material",{{"temperature_k",311.25}}}}});
        scene.setPreparePublication([](auto){throw std::runtime_error("prepared change rejected");});
        bool rejected=false;
        try {scene.edit(paint,before->revision);}
        catch(const std::runtime_error& e){rejected=std::string(e.what())=="prepared change rejected";}
        require(rejected&&before==scene.snapshot(),"failed transaction mutated the scene");
        scene.setPreparePublication({});
        scene.edit(paint,before->revision);
        const auto painted=scene.snapshot();
        const auto& updated=painted->objects.at(id);
        require(updated.volume==obj.volume&&updated.sensorMaterials&&
            updated.sensorMaterials->at(p).at("temperature_k")==311.25,"paint changed volume or lost physical material");
        scene.restoreAuthored(before,painted->revision);
        const auto restored=scene.snapshot();
        require(restored->objects.at(id).sensorMaterials==obj.sensorMaterials,"undo kept painted partition");
        scene.schedule({{"kind","damage"},{"object",id},{"tick",restored->tick+1},{"space","object"},
            {"point_m",{p.x,p.y,p.z}},{"radius_m",grid.cellSize()*.25}});
        scene.setPaused(false);
        const auto result=scene.advanceTo((restored->tick+1)*restored->fixedStep);
        scene.setPaused(true);
        const auto final=scene.snapshot();
        const auto& after=final->objects.at(id);
        require(result.events==1&&final->contentRevision==restored->contentRevision+1,"damage version");
        const size_t fragments=final->objects.size()-restored->objects.size();
        auto combined=after.volume->cells();
        require(after.volume->dimensions()==obj.volume->dimensions(),"terrain root was reindexed");
        for(const auto& [key,piece]:final->objects)if(!restored->objects.count(key)) {
            require(piece.parentId==id&&piece.collision,"detached object identity or collision");
            const auto child=piece.volume->grid();
            piece.volume->cells().visitOccupied([&](size_t i){
                const auto centre=child.centre(i);
                const auto at=grid.locate(centre);
                require(at&&combined.set(grid.index((*at)[0],(*at)[1],(*at)[2]),true),"fragment outside chart or duplicated");
                require(piece.collision->occupiedLocal(centre.x,centre.y,centre.z)==true,"missing fragment collision cell");
            });
        }
        size_t changed=0,detached=0;
        combined.visitChanges(mask,[&](size_t i){require(i==index,"wrong dirty cell");++changed;});
        for(size_t page=0;page<mask.pageCount();++page)
            detached+=!after.volume->cells().sharesPage(mask,page);
        require(changed==1&&(fragments||detached==1)&&mask[index]&&!combined[index],"damage page isolation");
        require(after.collision&&after.collision->occupiedLocal(p.x,p.y,p.z)==false,"collision kept old occupancy");
        const auto reopened=VoxelTerrain::decodeVolume(after.volume->encodeVolume());
        require(reopened->occupancy()==after.volume->occupancy(),"damaged checkpoint changed after reopening");
        std::cout<<Json{{"object",id},{"page_count",mask.pageCount()},{"detached_pages",detached},
            {"fragments",fragments},{"objects",final->objects.size()},{"dirty_cells",changed},{"damage_carve_ms",result.damageCarveMs},{"damage_volume_ms",result.damageVolumeMs},
            {"cell_m",grid.cellSize()},{"tick",final->tick}}.dump()<<'\n';
        if(!fragments)return;
        sawSplit=true;
    }
    throw std::runtime_error("no connected survey terrain");
}

// This explicit mode uses an existing local survey. CI does not download data.
void survey(const char* path) {
    auto scene=VoxelScene::open(path);
    const auto state=scene->snapshot();
    size_t tiles=0, rays=0, hits=0, mismatches=0, terrainHits=0;
    double maxError=0.;
    for(const auto& [id,object]:state->objects) {
        if(!object.earth || object.role!="terrain") continue;
        ++tiles;
        const auto bounds=object.localBounds();
        const auto pose=object.pose(state->tick,state->fixedStep);
        for(unsigned z=0;z<4;++z)for(unsigned x=0;x<4;++x) {
            // Avoid lattice and triangle boundaries without relying on region coordinates.
            const glm::dvec3 p{glm::mix(bounds.min.x,bounds.max.x,(x+.371)/4.),
                bounds.max.y+120.,glm::mix(bounds.min.z,bounds.max.z,(z+.613)/4.)};
            const auto origin=pose*p;
            const auto down=glm::dvec3(pose*glm::dvec4(0.,-1.,0.,0.));
            const double limit=bounds.max.y-bounds.min.y+140.;
            const auto a=scene->raycast(origin,down,limit);
            const auto b=scene->rigidRaycast(origin,down,limit);
            ++rays;
            if(bool(a)!=bool(b)) {++mismatches;continue;}
            if(!a) continue;
            ++hits;
            if(a->object==id)++terrainHits;
            const double error=glm::length(a->position-b->position);
            if(a->object!=b->object || !std::isfinite(error) || error>=.002) {
                if(mismatches<4)std::cerr << id << " hit " << a->object << " / " << b->object << " error " << error << '\n';
                ++mismatches;
            }
            maxError=std::max(maxError,error);
        }
    }
    std::cout << Json{{"tiles",tiles},{"rays",rays},{"hits",hits},{"terrain_hits",terrainHits},
                      {"mismatches",mismatches},{"max_position_error_m",maxError}}.dump() << '\n';
    require(tiles && terrainHits && !mismatches,"survey hit parity");
    surveyEdit(*scene);
}
}

int main(int argc,char** argv) try {
    if(argc==2)survey(argv[1]);
    else if(argc==1) {surfaceBounds();motion();}
    else throw std::invalid_argument("expected optional scene path");
    return 0;
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
