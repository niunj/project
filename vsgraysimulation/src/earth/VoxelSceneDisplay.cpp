#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsgraysim/earth/VoxelSceneDisplay.h>
#include <vsgraysim/earth/TerrainDisplay.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/earth/SurfaceMesh.h>
#include "VoxelTerrain.h"
#include <vsg/maths/transform.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <algorithm>

namespace vsgraysim::earth {
VoxelSceneDisplay makeVoxelSceneDisplay(const VoxelSceneSnapshot& scene,const VoxelSceneDisplay* reuse,
    bool externalOceanLighting,std::shared_ptr<const rockyenv::CloudGpuResources> skyLighting,bool streamedMaterial) {
    VoxelSceneDisplay result;result.node=vsg::Group::create();result.contentRevision=scene.contentRevision;
    result.skyLighting=std::move(skyLighting);
    std::map<const EarthSurfaceSnapshot*,const VoxelSceneDisplay::Drawing*> assets;
    if (reuse)
        for (const auto& [id,drawing]:reuse->drawings) assets.try_emplace(drawing.source.get(),&drawing);
    struct InstanceCandidate {
        const EarthSurfaceSnapshot* surface;
        std::array<float,4> color;
        std::vector<std::string> members;
    };
    std::map<const void*,std::vector<InstanceCandidate>> candidates;
    if(result.skyLighting&&!scene.ocean&&!std::getenv("VSGRAYSIM_REFERENCE_STATIC_INSTANCING")){
        for(const auto& [id,o]:scene.objects){
            if(o.role!="structure"||o.body.motion!="static"||o.earth||o.poseTrack||o.rotor||
               o.surface().hasMaterialBlend||o.surface().indices().empty())continue;
            const auto& surface=o.surface();
            const auto appearance=o.volume?o.volume->appearance():nullptr;
            // Checkpoints can recreate distinct volumes from one source chart.
            // Exact display geometry must still agree after any damage/cropping.
            auto& family=candidates[appearance?static_cast<const void*>(appearance.get()):&surface];
            const auto tint=o.material.at("color_rgba").get<std::array<float,4>>();
            auto match=std::find_if(family.begin(),family.end(),[&](const auto& model){
                const auto& prototype=*model.surface;
                return model.color==tint&&(&prototype==&surface||
                    (prototype.indices()==surface.indices()&&prototype.vertices()==surface.vertices()&&
                     prototype.imagery_uv==surface.imagery_uv&&prototype.surface_normals==surface.surface_normals));
            });
            if(match==family.end())family.push_back({&surface,tint,{id}});
            else match->members.push_back(id);
        }
    }
    std::set<std::string> instanced;
    for(auto& [asset,family]:candidates)for(auto& [surface,rgba,members]:family){
        if(members.size()<2)continue;
        const auto& first=scene.objects.at(members.front());
        VoxelSceneDisplay::InstanceDrawing batch;
        batch.source=first.geometry?first.geometry:first.volume;
        batch.tint=vsg::vec4(rgba[0],rgba[1],rgba[2],rgba[3]);
        batch.members=members;
        SurfaceInstances transforms;
        transforms.translation=vsg::vec3Array::create(members.size());
        transforms.rotation=vsg::vec4Array::create(members.size());
        transforms.scale=vsg::vec3Array::create(members.size(),vsg::vec3(1,1,1));
        transforms.scale->properties.dataVariance=vsg::DYNAMIC_DATA;
        bool rigid=true;
        for(size_t i=0;i<members.size();++i){
            const auto pose=simcore::toScene(scene.objects.at(members[i]).pose(scene.tick,scene.fixedStep));
            vsg::dvec3 position,scale;
            vsg::dquat rotation;
            if(!vsg::decompose(pose,position,rotation,scale)||vsg::length(scale-vsg::dvec3(1,1,1))>1.e-6){
                rigid=false;break;
            }
            batch.poses.push_back(pose);
            (*transforms.translation)[i]=vsg::vec3(position);
            (*transforms.rotation)[i]=vsg::vec4(float(rotation.x),float(rotation.y),float(rotation.z),float(rotation.w));
        }
        if(!rigid)continue;
        const auto old=reuse?reuse->instances.find(members.front()):result.instances.end();
        if(reuse&&old!=reuse->instances.end()&&old->second.source==batch.source&&
           old->second.tint==batch.tint&&old->second.members==members&&old->second.poses==batch.poses&&
           reuse->skyLighting==result.skyLighting){
            batch=old->second;
            ++result.reusedDrawings;
        }else{
            SurfaceTextureUpdates textures;
            const auto oldNode=reuse&&old!=reuse->instances.end()?old->second.node.cast<vsg::StateGroup>():nullptr;
            batch.node=makeTerrainDisplay(*surface,batch.tint,oldNode.get(),&textures,result.skyLighting.get(),&transforms);
            batch.visibility=transforms.scale;
            result.stagedTextureBytes+=textures.stagedBytes;
            result.reusedTextureBytes+=textures.reusedBytes;
            ++result.builtDrawings;
        }
        instanced.insert(members.begin(),members.end());
        result.instances.emplace(members.front(),std::move(batch));
    }
    for(const auto& [id,o]:scene.objects) {
        auto placement=vsg::MatrixTransform::create(simcore::toScene(o.pose(scene.tick,scene.fixedStep)));
        if(!o.surface().indices().empty()&&!instanced.count(id)) {
            const bool externalLighting=externalOceanLighting&&scene.ocean&&!o.earth&&!o.surface().hasMaterialBlend;
            const bool uniformTint=streamedMaterial&&!scene.ocean&&!o.earth&&(o.role=="target"||!o.parentId.empty());
            const auto color=o.material.at("color_rgba").get<std::array<float,4>>();
            const auto tint=vsg::vec4(color[0],color[1],color[2],color[3]);
            const auto found=reuse?reuse->drawings.find(id):result.drawings.end();
            const auto* prior=reuse&&found!=reuse->drawings.end()?&found->second:nullptr;
            const auto asset=assets.find(&o.surface());
            if (!prior&&asset!=assets.end()) prior=asset->second;
            const bool sameGeometry=prior&&prior->source.get()==&o.surface();
            const auto* sky=o.earth?nullptr:result.skyLighting.get();
            const bool sameSky=o.earth||(reuse&&reuse->skyLighting==result.skyLighting);
            if(sameGeometry&&sameSky&&prior->tint==tint&&prior->externalLighting==externalLighting&&
               prior->uniformTint==uniformTint&&prior->glassSlab==o.glassSlab){
                placement->addChild(prior->node);result.drawings.emplace(id,*prior);++result.reusedDrawings;
            }else{
                const auto ancestor=reuse&&!o.parentId.empty()?reuse->drawings.find(o.parentId):result.drawings.end();
                const auto* atlas=prior?prior:reuse&&ancestor!=reuse->drawings.end()?&ancestor->second:nullptr;
                SurfaceTextureUpdates textures;
                auto display=externalLighting?vsg::StateGroup::create():makeTerrainDisplay(o.surface(),tint,
                    atlas&&atlas->uniformTint==uniformTint?dynamic_cast<const vsg::StateGroup*>(atlas->node.get()):nullptr,
                    &textures,sky,nullptr,uniformTint,o.glassSlab);
                if(externalLighting){
                    auto draw=makeSurfaceDraw(o.surface(),true);
                    draw->arrays[3]->data=vsg::vec4Array::create(1,tint);
                    display->addChild(draw);
                }
                placement->addChild(display);
                result.drawings.emplace(id,VoxelSceneDisplay::Drawing{o.geometry?o.geometry:o.volume,tint,
                    display,externalLighting,bool(o.earth),sameGeometry?prior->geometryRevision:scene.contentRevision,uniformTint,o.glassSlab});
                result.stagedTextureBytes+=textures.stagedBytes;
                result.reusedTextureBytes+=textures.reusedBytes;
                ++result.builtDrawings;
            }
        }
        result.placements.emplace(id,placement);result.node->addChild(placement);
    }
    for(const auto& [id,batch]:result.instances)result.node->addChild(batch.node);
    return result;
}
void VoxelSceneDisplay::sync(const VoxelSceneSnapshot& scene) {
    if(contentRevision!=scene.contentRevision||placements.size()!=scene.objects.size())throw std::logic_error("rebuild voxel display after topology/material changes");
    for(const auto& [id,o]:scene.objects)placements.at(id)->matrix=simcore::toScene(o.pose(scene.tick,scene.fixedStep));
}
}
