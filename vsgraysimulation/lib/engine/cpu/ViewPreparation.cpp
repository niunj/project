#include "ViewPreparation.h"
#include <vsgraysim/earth/NativeEarthPick.h>
#include <vsgraysim/earth/EarthSurface.h>
#include <unordered_set>

namespace vsgraysim::engine {
void prepareCamera(earth::NativeEarthViewRequest& request,ViewCache& cache,bool earthFixed) {
    request.publication=&cache.publication;
    request.sharedTerrain=&cache.terrain;
    request.terrainGroup=cache.group;
    auto& camera=request.camera;
    if(!earthFixed) {
        const auto& a=request.snapshot->anchor;
        const auto chart=render::nativeEarthChart({a.lat_deg,a.lon_deg,a.alt_m,a.heading_deg});
        camera.eye=chart.toEcef(camera.eye);
        camera.target=chart.toEcef(camera.target);
        const auto up=camera.up;
        for(int i=0;i<3;++i)
            camera.up[i]=chart.east[i]*up[0]+chart.up[i]*up[1]+chart.south[i]*up[2];
    }
}

PickResult pickFrame(const earth::NativeEarthViewFrame& frame,const earth::NativeEarthCamera& camera,
                     const earth::VoxelSceneSnapshot& snapshot,ViewPoint point) {
    const auto ray=earth::nativeEarthPickRay(frame,camera,point.x,point.y);
    engine::PickResult result{engine::PickResult::Status::Miss,frame.scene.revision,{}};
    if(!ray)return result;
    double limit=ray->farDistance;
    if(const auto hit=earth::pickNativeEarthSolid(frame,camera,point.x,point.y)) {
        limit=hit->distance;
        result={engine::PickResult::Status::Hit,frame.scene.revision,
                frame.scene.solids.at(hit->instance).object,hit->coordinate,hit->cap,hit->cell.rgba};
    }
    // Never consult the current world here. An edit can land between
    // delivery and clicking. Use the displayed poses, including wind.
    std::unordered_set<std::string_view> visited;
    if(frame.view.traceSolidVoxels) {
        for(auto& solid:frame.scene.solids)visited.insert(solid.object);
        for(auto& id:frame.solidFallbackObjects)visited.erase(id);
    }
    const auto& o=ray->origin;
    const auto& d=ray->direction;
    const glm::dvec3 dir(d[0],d[1],d[2]);
    const auto start=glm::dvec3(o[0],o[1],o[2])+double(ray->nearDistance)*dir;
    const auto& objects=snapshot.objects;
    for(auto& draw:frame.scene.draws) {
        if(!visited.insert(draw.object).second)continue;
        const auto it=objects.find(draw.object);
        if(it==objects.end())continue;
        glm::dmat4 pose;
        for(int i=0;i<16;++i)pose[i/4][i%4]=draw.pose[i];
        const auto inverse=glm::inverse(pose);
        const glm::dvec3 local=inverse*glm::dvec4(start,1.);
        const glm::dvec3 direction=inverse*glm::dvec4(dir,0.);
        glm::dvec3 p,n;
        const double range=limit-ray->nearDistance;
        const auto& obj=it->second;
        if(range<=0||!obj.surface().intersectLocal(local,direction,range,p,n))continue;
        limit=glm::dot(p-local,direction)+ray->nearDistance;
        result={engine::PickResult::Status::Hit,frame.scene.revision,draw.object,
                {UINT32_MAX,UINT32_MAX,UINT32_MAX}};
        if(obj.volume)if(auto cell=earth::pickVoxelSurfaceCell(obj,local,direction,range))
            for(unsigned i=0;i<3;++i)result.cell[i]=unsigned(cell->index[i]);
    }
    return result;
}
}
