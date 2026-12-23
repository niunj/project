#include "NativeSolidPublication.h"
#include "NativeSolidCompiler.h"
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include "../../src/earth/VoxelTerrain.h"
#include "../../src/earth/VoxelVisualRegion.h"

namespace vsgraysim::earth::detail {
using namespace render;

size_t localDisplayCount(const VoxelSceneObject& object) {
    if(!object.volume||object.role=="terrain"||!object.volume->appearance()||
       !object.volume->appearance()->detailed())return 0;
    const auto& data=object.provenance;
    return data.contains("visual_detail_regions")?data.at("visual_detail_regions").size():data.count("visual_detail_region");
}

NativeSolidInstance publishSolid(const VoxelSceneObject& object,const NativeMatrix& pose,
                                  const VoxelSceneObject* old,const NativeSolidInstance* previous,
                                  NativeVoxelPublicationStats& stats,bool allowSubdivision,size_t level) {
    const auto& volume=*object.volume;
    const auto& surface=object.surface();
    const auto tint=object.material.value("color_rgba",std::array<float,4>{1,1,1,1});
    const bool terrain=object.role=="terrain";
    const auto appearance=volume.appearance();
    const bool thin=appearance&&appearance->detailed();
    const bool requestedTexels=object.provenance.value("visual_surface_texels",false);
    const bool oldRequestedTexels=old&&old->provenance.value("visual_surface_texels",false);
    const bool requestedFineTexels=object.provenance.value("visual_surface_fine_texels",false);
    const bool oldRequestedFineTexels=old&&old->provenance.value("visual_surface_fine_texels",false);
    const auto imageryBytes=uint64_t(surface.imagery_width)*surface.imagery_height*4u;
    const bool bakeTexels=requestedTexels&&thin&&!terrain&&imageryBytes&&
        surface.imagery_uv.size()==surface.vertices().size()&&surface.imagery_rgba.size()==imageryBytes;
    const SolidGrid physicalGrid(volume.dimensions());
    const auto requested=object.provenance.value("visual_voxel_subdivision",1u);
    const bool canRefine=allowSubdivision&&thin&&!terrain&&requested>1&&validVisualVoxelSubdivision(requested)&&
        supportsVisualVoxelSubdivision(physicalGrid.dimensions,requested);
    auto origin=volume.gridOrigin();
    const auto regions=canRefine?visualRegions(object.provenance,physicalGrid.dimensions,origin,
        volume.resolution_m,requested):std::vector<VisualRegion>{};
    const auto* local=level?&regions.at(level-1):nullptr;
    const uint32_t subdivision=local?local->factor:(canRefine?requested:1u);
    const SolidGrid grid(local?local->size:physicalGrid.dimensions,subdivision);
    if(local)for(int i=0;i<3;++i)origin[i]+=volume.resolution_m*local->first[i];
    const double cellSize=volume.resolution_m/double(subdivision);
    const std::array dimensions{uint32_t(grid.dimensions[0]),uint32_t(grid.dimensions[1]),uint32_t(grid.dimensions[2])};
    const auto paint=object.provenance.value("visual_paint",nlohmann::json::array());
    const auto oldPaint=old?old->provenance.value("visual_paint",nlohmann::json::array()):nlohmann::json::array();
    const bool compatible=old&&old->volume&&previous&&
        old->provenance.value("visual_detail_region",nlohmann::json{})==object.provenance.value("visual_detail_region",nlohmann::json{})&&
        old->provenance.value("visual_detail_regions",nlohmann::json{})==object.provenance.value("visual_detail_regions",nlohmann::json{})&&
        previous->dimensions==dimensions&&
        previous->cellSize==float(cellSize)&&old->volume->dimensions()==physicalGrid.dimensions&&
        old->volume->gridOrigin()==volume.gridOrigin()&&old->volume->resolution_m==volume.resolution_m&&previous->terrain==terrain;
    const bool sameTint=compatible&&tint==old->material.value("color_rgba",std::array<float,4>{1,1,1,1});
    const bool sameSurface=sameTint&&object.volume==old->volume&&(&surface==&old->surface());
    if(sameSurface&&paint==oldPaint&&requestedTexels==oldRequestedTexels&&requestedFineTexels==oldRequestedFineTexels) {
        auto result=*previous;
        result.pose=pose;
        stats.solidPagesReused+=std::count_if(result.pages.begin(),result.pages.end(),[](const auto& p){return bool(p);});
        return result;
    }

    NativeSolidInstance result;
    result.object=object.id;result.pose=pose;result.terrain=terrain;
    result.origin={float(origin.x),float(origin.y),float(origin.z)};
    result.dimensions=dimensions;
    result.cellSize=float(cellSize);
    result.pages.resize(grid.pages());
    std::vector<bool> dirty(grid.pages(),false);
    const auto markRegion=[&](const auto& low,const auto& high) {
        const auto overlaps=[&](uint32_t axis,uint32_t index) {
            const double min=origin[axis]+cellSize*index*solidEdge;
            return min<=high[axis]&&min+cellSize*solidEdge>=low[axis];
        };
        for(uint32_t z=0;z<grid.bricks[2];++z)if(overlaps(2,z))
            for(uint32_t x=0;x<grid.bricks[0];++x)if(overlaps(0,x))
                for(uint32_t y=0;y<grid.bricks[1];++y)dirty[grid.brick(x,y,z)]=true;
    };
    // Rebuild the indexed color tiles together with their referring cells.
    // Otherwise a reused brick could refer to a different tile after editing.
    bool incremental=false;
    if(!bakeTexels&&requestedTexels==oldRequestedTexels&&sameTint&&!previous->surfaceTexels) {
        if(sameSurface)incremental=true;
        else if(terrain&&object.earth) {
            incremental=visitVoxelEarthDisplayChanges(*old,object,
                [&](const auto& bounds){markRegion(bounds.min,bounds.max);});
        } else if(!old->earth&&!object.earth&&old->volume->appearance()==appearance&&
                  !object.geometry&&!old->geometry&&subdivision==1&&
                  (appearance||(!imageryBytes&&!old->surface().imagery_width))) {
            // A changed cell also exposes or hides one face in each adjacent
            // owner. Only mark cross-brick neighbours when that face exists.
            const auto chart=volume.grid();
            volume.cells().visitChanges(old->volume->cells(),[&](size_t i){
                dirty[grid.page(grid.xyz(uint32_t(i)))]=true;
                for(int axis=0;axis<3;++axis)for(int sign:{-1,1}) {
                    const int adjacent=chart.neighbour(i,axis,sign);
                    if(adjacent>=0)dirty[grid.page(grid.xyz(uint32_t(adjacent)))]=true;
                }
            });
            incremental=true;
        }
    }
    if(incremental)result.pages=previous->pages;
    else std::fill(dirty.begin(),dirty.end(),true);
    stats.solidPagesExamined+=dirty.size();
    if(compatible&&paint!=oldPaint) {
        const auto mark=[&](const auto& paintEntries,size_t begin) {
            for(size_t index=begin;index<paintEntries.size();++index) {
                const auto low=paintEntries[index].at("min_m").template get<std::array<double,3>>();
                const auto high=paintEntries[index].at("max_m").template get<std::array<double,3>>();
                markRegion(low,high);
            }
        };
        size_t common=0;
        while(common<std::min(paint.size(),oldPaint.size())&&paint[common]==oldPaint[common])++common;
        mark(paint,common);
        mark(oldPaint,common);
    }

    stats.solidPagesScheduled+=std::count(dirty.begin(),dirty.end(),true);
    std::vector<SolidPaint> marks;
    for(const auto& entry:paint) {
        marks.push_back({entry.at("min_m").get<std::array<double,3>>(),entry.at("max_m").get<std::array<double,3>>(),
            entry.at("color_srgb").get<std::array<double,3>>(),entry.at("roughness").get<double>(),entry.at("metalness").get<double>()});
    }
    const auto& vertices=surface.vertices();
    const auto& indices=surface.indices();
    const auto& owners=surface.triangleCells();
    const bool hasUv=surface.imagery_uv.size()==vertices.size();
    const bool hasNormals=surface.surface_normals.size()==vertices.size();
    const auto triangle=[&](size_t i,std::array<SolidSurfaceVertex,3>& out) {
        for(size_t j=0;j<3;++j) {
            const auto index=indices[3*i+j];
            if(index>=vertices.size())return false;
            const auto& p=vertices[index];
            out[j]={{p.x,p.y,p.z},{0.,0.,0.},{.5,.5}};
            if(hasNormals) {
                const auto& n=surface.surface_normals[index];
                out[j].normal={n.x,n.y,n.z};
            }
            if(hasUv) {
                const auto& uv=surface.imagery_uv[index];
                out[j].uv={uv.x,uv.y};
            }
        }
        return true;
    };
    // Partition by canonical owner, never by clipped triangle centroid.
    // Two neighbouring grids share the exact same physical cell boundary.
    // Both keep the object's pose, material and ID; neither changes occupancy.
    const auto partitioned=[&](size_t i,std::array<SolidSurfaceVertex,3>& out) {
        if(!regions.empty()) {
            const auto at=physicalGrid.xyz(owners[i]);
            if(local?!local->contains(at):std::any_of(regions.begin(),regions.end(),
                [&](const auto& r){return r.contains(at);}))return false;
        }
        return triangle(i,out);
    };
    const SolidPageSource source{volume.cells(),surface.imagery_rgba,surface.normal_rgba,
        surface.mr_rgba,surface.emissive_rgba,surface.imagery_width,surface.imagery_height,
        surface.hdrEmission,surface.hasMaterialBlend,hasNormals,
        owners.size()==indices.size()/3?std::span<const uint32_t>(owners):std::span<const uint32_t>{},
        partitioned,{origin.x,origin.y,origin.z},volume.resolution_m,subdivision,tint,thin,bakeTexels,requestedFineTexels,marks,
        local?local->first:std::array<int,3>{}};
    const auto counts=compileSolidPages(source,physicalGrid,dirty,compatible?previous:nullptr,result);
    stats.solidPagesBuilt+=counts.built;
    stats.solidPagesReused+=counts.reused;
    return result;
}
}
