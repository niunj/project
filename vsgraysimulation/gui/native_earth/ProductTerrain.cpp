#include "ProductViewport.h"
#include "TerrainAnalyzer.h"
#include <algorithm>
#include <cstring>

namespace vsgraysim::viewport3d {
namespace {
// Display-only terrain uses the editor's original diagonal, UVs and height samples.
// It has no rigid body. Never pass it to the simulation collision query.
class EditedSurface final : public earth::EarthSurfaceSnapshot {
public:
    EditedSurface(const TerrainSystem& terrain,const TerrainSystem::Surface& source,
                  double offset,uint64_t generation,int mode,bool water){
        revision=generation;
        resolution_m=terrain.cellSize();
        min_x=min_z=-offset;
        max_x=max_z=terrain.extent()-offset;
        terrain.heightRange(min_height,max_height);
        if(water)min_height=max_height=terrain.waterLevel();
        grid_size=water?0:terrain.grid();
        valid_samples=source.vertexCount;
        valid_.assign(valid_samples,1);
        vertices_.reserve(valid_samples);
        for(size_t i=0;i<valid_samples;++i)vertices_.push_back(glm::dvec3(source.positions[i])-glm::dvec3(offset,0,offset));
        indices_.assign(source.indices.begin(),source.indices.begin()+source.indexCount);
        imagery_uv.assign(source.uv.begin(),source.uv.begin()+valid_samples);
        surface_normals.assign(source.normals.begin(),source.normals.begin()+valid_samples);
        if(!mode||water){
            imagery_width=imagery_height=TerrainSystem::textureSize;
            imagery_rgba.resize(source.rgba.size()*4);
            std::memcpy(imagery_rgba.data(),source.rgba.data(),imagery_rgba.size());
            return;
        }
        using Analysis=gui::TerrainAnalyzer;
        const auto& h=terrain.heightsData();
        auto n=terrain.grid();
        std::vector<uint8_t> rgb;
        if(mode==1)rgb=Analysis::slopeColors(Analysis::slopeMap(h,n,terrain.extent()),n);
        else if(mode==2)rgb=Analysis::aspectColors(Analysis::aspectMap(h,n,terrain.extent()),n);
        else rgb=Analysis::materialColors(Analysis::materialMap(h,n,terrain.extent(),terrain.waterLevel()),n);
        imagery_width=imagery_height=n;
        imagery_rgba.reserve(size_t(n)*n*4);
        for(size_t i=0;i+2<rgb.size();i+=3)imagery_rgba.insert(imagery_rgba.end(),{rgb[i],rgb[i+1],rgb[i+2],255});
    }
};
}
void TerrainLayerFeature::notifyHeightsEdited(){
    loaded=true;++version;
    ++owner->scene.revision;owner->markActivity();
}
void TerrainLayerFeature::recenter(){offset=settings.value("centered",true)?data->extent()*.5:0.;}
void TerrainLayerFeature::clearTerrain(){
    data=std::make_unique<TerrainSystem>();recenter();loaded=false;
    ++owner->scene.revision;owner->markActivity();
}
void TerrainLayerFeature::publish(earth::VoxelSceneSnapshot& state,int mode){
    data->flushPending();
    auto append=[&](const TerrainSystem::Surface& source,const char* id,bool water){
        if(!source.indexCount)return;
        auto& o=state.objects[id];o.id=id;o.role="terrain";
        o.geometry=std::make_shared<EditedSurface>(*data,source,offset,state.revision,mode,water);
        o.material=o.provenance=Json::object();
        if(water)o.material["color_rgba"]={1.,1.,1.,.65};
    };
    append(data->terrainSurface(),"@editor-ground",false);
    append(data->waterSurface(),"@editor-water",true);
}
bool Viewport3DView::editTerrain(QPoint pixel,bool start){
    auto* layer=featureAs<TerrainLayerFeature>("terrain_layer");
    if(!layer||!layer->loaded||!layer->enabled()||feature("voxel_scene"))return false;
    auto* brush=featureAs<BrushEditFeature>("brush_edit");
    auto* analysis=featureAs<AnalysisOverlayFeature>("analysis_overlay");
    const auto mode=brush&&brush->enabled()?brush->settings.value("mode",0):0;
    const auto tool=analysis&&analysis->enabled()?analysis->settings.value("pick_tool",0):0;
    if(!mode&&!tool)return false;
    glm::dvec3 origin,dir;
    if(!mouseRay(pixel,origin,dir))return false;
    auto& t=*layer->terrain();
    const double offset=layer->offset;
    origin=simcore::geo::nativegeo::ecefToLocal(ctx_.anchor,origin)+glm::dvec3(offset,0.,offset);
    dir=glm::transpose(glm::dmat3(ctx_.contentModel()))*dir;
    double x,z;
    if(!t.pick(origin,dir,x,z)){
        if(tool&&start&&analysis->result)analysis->result({{"kind","pick_miss"}});
        return true;
    }
    if(mode){
        if(!editing_){if(brush->stroke)brush->stroke();t.resetPlateauCapture();}
        const auto& s=brush->settings;
        t.applyBrush(x,z,BrushMode(mode),s.value("radius",25.),s.value("strength_pct",25.)*.01,s.value("flatten_target",0.));
        t.touch();layer->notifyHeightsEdited();return true;
    }
    if(!start||!analysis->result)return true;
    auto& a=analysis->start;
    const double y=t.heightAtWorld(x,z);
    if(!a){
        a=glm::dvec3(x,y,z);
        analysis->result({{"kind","pick_start"},{"x",x-offset},{"h",y},{"z",z-offset}});
        return true;
    }
    auto p=*a;a.reset();
    const double horizontal=std::hypot(x-p.x,z-p.z);
    if(tool==1){
        const auto r=gui::TerrainAnalyzer::lineOfSight(t.heightsData(),t.grid(),t.extent(),p.x,p.z,x,z,1.7,1.7,256);
        analysis->result({{"kind","los"},{"visible",r.visible},{"eye_lift",1.7},{"blocker_t",r.blocker_t},
                          {"blocker_x",r.blocker_x-offset},{"blocker_z",r.blocker_z-offset},{"blocker_h",r.blocker_h}});
    }else if(tool==2){
        std::vector<double> distance,height;
        for(auto s:gui::TerrainAnalyzer::profile(t.heightsData(),t.grid(),t.extent(),p.x,p.z,x,z,200)){
            distance.push_back(s.dist);height.push_back(s.height);
        }
        if(analysis->profile)analysis->profile(distance,height,t.waterLevel());
        analysis->result({{"kind","profile"},{"length",horizontal},{"dh",y-p.y}});
    }else analysis->result({{"kind","distance"},{"horiz",horizontal},{"dy",y-p.y},{"direct",std::hypot(horizontal,y-p.y)}});
    return true;
}
}
