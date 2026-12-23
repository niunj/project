#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/core/Memory.h>
#include <atomic>
#include <vsgraysim/render/NativeFoliage.h>
#include <vsgraysim/render/VoxelTaskScheduler.h>
#include "NativeSolidPublication.h"
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include "../../src/earth/VoxelTerrain.h"
#include <vsgraysim/earth/NativeSnapshotMath.h>
#include <meshoptimizer.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>

namespace vsgraysim::earth {
namespace {
using namespace render;

NativeMatrix matrix(const glm::dmat4& transform) {
    NativeMatrix result;
    for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)result[4*c+r]=float(transform[c][r]);
    return result;
}

NativeMatrix displayPose(const VoxelSceneObject& object,const VoxelSceneSnapshot& snapshot,
                         const NativeSceneWeather& weather) {
    const auto pose=matrix(detail::snapshotPose(object.pose(snapshot.tick,snapshot.fixedStep)));
    const auto part=object.provenance.find("foliage_wind");
    if(part==object.provenance.end())return pose;
    const NativeFoliageWind wind{part->at("pivot_m").get<std::array<double,3>>(),
        part->at("sway_deg").get<double>(),part->at("flutter_hz").get<double>()};
    return nativeFoliagePose(pose,wind,object.id,weather,snapshot.timeSeconds(),snapshot.anchor.heading_deg);
}

void validateSurfaceIndices(const EarthSurfaceSnapshot& surface) {
    const auto pointCount=surface.vertices().size();
    if(pointCount>UINT32_MAX)throw std::invalid_argument("surface exceeds native vertex range");
    const auto& indices=surface.indices();
    if(indices.size()%3||std::any_of(indices.begin(),indices.end(),[&](auto i){return i>=pointCount;}))
        throw std::invalid_argument("surface contains invalid triangle indices");
}

glm::vec2 texcoord(const EarthSurfaceSnapshot& surface,size_t index) {
    if(surface.imagery_uv.size()!=surface.vertices().size())return {.5f,.5f};
    const auto& uv=surface.imagery_uv[index];
    return {uv.x,uv.y};
}

NativeSurfaceVertex nativeVertex(const EarthSurfaceSnapshot& surface,size_t index,const glm::dvec3& rawNormal) {
    const auto& position=surface.vertices()[index];
    const auto normal=glm::length(rawNormal)>1.e-15?glm::normalize(rawNormal):glm::dvec3(0,1,0);
    const auto uv=texcoord(surface,index);
    return {{float(position.x),float(position.y),float(position.z)},
        {float(normal.x),float(normal.y),float(normal.z)},{uv.x,uv.y}};
}

std::vector<NativeSurfaceVertex> vertices(const EarthSurfaceSnapshot& surface) {
    const auto& points=surface.vertices();
    const auto& indices=surface.indices();
    std::vector<glm::dvec3> generated;
    if(surface.surface_normals.size()!=points.size()) {
        generated.resize(points.size(),glm::dvec3(0.));
        for(size_t i=0;i<indices.size();i+=3) {
            const auto a=indices[i],b=indices[i+1],c=indices[i+2];
            const auto start=detail::snapshotVector(points[a]);
            const auto n=glm::cross(detail::snapshotVector(points[b])-start,detail::snapshotVector(points[c])-start);
            generated[a]+=n;generated[b]+=n;generated[c]+=n;
        }
    }
    std::vector<NativeSurfaceVertex> output(points.size());
    for(size_t i=0;i<points.size();++i) {
        const auto raw=generated.empty()?detail::snapshotVector(surface.surface_normals[i]):generated[i];
        output[i]=nativeVertex(surface,i,raw);
    }
    return output;
}

template<class ReadVertex>
NativeGeometryPage compactPage(size_t vertexCount,const std::vector<uint32_t>& indices,const ReadVertex& readVertex) {
    NativeGeometryPage page;
    page.indices.reserve(indices.size());
    std::unordered_map<uint32_t,uint32_t> remap;
    remap.reserve(std::min(indices.size(),vertexCount));
    for(const auto original:indices) {
        const auto [entry,created]=remap.try_emplace(original,uint32_t(page.vertices.size()));
        if(created)page.vertices.push_back(readVertex(original));
        page.indices.push_back(entry->second);
    }
    page.sphere=nativePageSphere(page);
    return page;
}

struct PageLods {
    uint32_t fine;
    std::array<NativeSurfaceLod,2> lod;
    bool transparent;
};

std::array<NativeSurfaceLod,2> appendCoarsePages(NativeVoxelScene& scene,const NativeGeometryPage& page) {
    std::array<NativeSurfaceLod,2> lods{};
    std::array<NativeGeometryPage,2> coarse;
    std::array<float,2> errors{};
    if(page.indices.size()>=3*256) {
        const float span=std::max(1.f,2.f*page.sphere[3]);
        const float weights[]{.3f*span,.3f*span,.3f*span,span,span};
        constexpr size_t ratios[]{3,9};
        float lastError=0.f;
        size_t lastCount=page.indices.size();
        for(size_t tier=0,pos=0;tier<2;++tier) {
            std::vector<uint32_t> indices(page.indices.size());
            const size_t target=std::max<size_t>(64,page.indices.size()/3/ratios[tier])*3;
            float error=0.f;
            const auto count=meshopt_simplifyWithAttributes(indices.data(),page.indices.data(),page.indices.size(),
                page.vertices.front().position.data(),page.vertices.size(),sizeof(NativeSurfaceVertex),
                page.vertices.front().normal.data(),sizeof(NativeSurfaceVertex),weights,5,nullptr,target,
                span*(tier?.035f:.012f),meshopt_SimplifyLockBorder|meshopt_SimplifyErrorAbsolute,&error);
            if(count<3||count>=lastCount*.85||!std::isfinite(error))continue;
            indices.resize(count);
            coarse[pos]=compactPage(page.vertices.size(),indices,[&](uint32_t original){return page.vertices[original];});
            errors[pos++]=lastError=std::max(lastError+.0001f,error);
            lastCount=count;
        }
    }
    for(size_t i=0;i<coarse.size();++i)if(!coarse[i].indices.empty()) {
        lods[i]={uint32_t(scene.geometry.size()),errors[i]};
        scene.geometry.push_back(std::make_shared<const NativeGeometryPage>(std::move(coarse[i])));
    }
    return lods;
}

PageLods publishPage(NativeVoxelScene& scene,NativeGeometryPage page,bool transparent,NativeVoxelPublicationStats& stats) {
    const auto start=scene.geometry.size();
    PageLods availability{uint32_t(start),{},transparent};
    const auto fine=std::make_shared<const NativeGeometryPage>(std::move(page));
    scene.geometry.push_back(fine);
    if(!transparent)availability.lod=appendCoarsePages(scene,*fine);
    stats.geometryPagesBuilt+=scene.geometry.size()-start;
    return availability;
}

struct GeometryPages {
    uint32_t base=UINT32_MAX,normal=UINT32_MAX,orm=UINT32_MAX,emission=UINT32_MAX;
    bool masked=false;
    std::vector<PageLods> pages;
    // Stable row-major block numbers address spans of draw pages. A block
    // can hold opaque and blended pages, or no geometry after a terrain cut.
    std::vector<std::pair<size_t,size_t>> terrainBlocks;
};

using SurfaceIdentity=std::pair<const EarthSurfaceSnapshot*,bool>;

struct PreviousSurface {
    const NativeVoxelScene& scene;
    const EarthSurfaceSnapshot& surface;
    const GeometryPages& resources;
    bool flipNormal;
};

bool flipNormalAtlas(const VoxelSceneObject& object) {
    const auto appearance=object.volume?object.volume->appearance():nullptr;
    return !appearance||!appearance->detailed();
}

uint32_t retainTexture(NativeVoxelScene& target,const NativeVoxelScene& source,uint32_t index,
                       NativeVoxelPublicationStats& stats) {
    if(index==UINT32_MAX)return index;
    target.textures.push_back(source.textures.at(index));
    ++stats.texturePagesReused;
    return uint32_t(target.textures.size()-1);
}

PageLods retainPage(NativeVoxelScene& target,const NativeVoxelScene& source,PageLods page,
                    NativeVoxelPublicationStats& stats) {
    const auto geometry=[&](uint32_t index) {
        if(index==UINT32_MAX)return index;
        target.geometry.push_back(source.geometry.at(index));
        ++stats.geometryPagesReused;
        return uint32_t(target.geometry.size()-1);
    };
    page.fine=geometry(page.fine);
    for(auto& lod:page.lod)lod.geometry=geometry(lod.geometry);
    return page;
}

GeometryPages retainSurface(NativeVoxelScene& target,const NativeVoxelScene& source,const GeometryPages& pages,
                            NativeVoxelPublicationStats& stats) {
    auto retained=pages;
    retained.base=retainTexture(target,source,pages.base,stats);
    retained.normal=retainTexture(target,source,pages.normal,stats);
    retained.orm=retainTexture(target,source,pages.orm,stats);
    retained.emission=retainTexture(target,source,pages.emission,stats);
    for(auto& page:retained.pages)page=retainPage(target,source,page,stats);
    stats.terrainBlocksReused+=retained.terrainBlocks.size();
    return retained;
}

bool hasBlendTags(const EarthSurfaceSnapshot& surface) {
    return surface.hasMaterialBlend&&surface.imagery_width&&surface.imagery_height&&
           surface.mr_rgba.size()==4ULL*surface.imagery_width*surface.imagery_height;
}

bool blends(const EarthSurfaceSnapshot& surface,const uint32_t* triangle) {
    const auto uv=(texcoord(surface,triangle[0])+texcoord(surface,triangle[1])+texcoord(surface,triangle[2]))/3.f;
    if(!std::isfinite(uv.x)||!std::isfinite(uv.y))return false;
    const auto x=std::min(surface.imagery_width-1,uint32_t(std::clamp(uv.x,0.f,1.f)*surface.imagery_width));
    const auto y=std::min(surface.imagery_height-1,uint32_t(std::clamp(uv.y,0.f,1.f)*surface.imagery_height));
    return surface.mr_rgba[4*(size_t(y)*surface.imagery_width+x)+3]<255;
}

GeometryPages publishTextures(NativeVoxelScene& scene,const EarthSurfaceSnapshot& surface,bool flipNormal,
                              const PreviousSurface* previous,NativeVoxelPublicationStats& stats) {
    GeometryPages resources;
    const auto alphaMask=[](const std::vector<uint8_t>& pixels) {
        for(size_t i=3;i<pixels.size();i+=4)if(pixels[i]<255)return true;
        return false;
    };
    const bool retainedEarthAtlas=previous&&sameVoxelEarthAtlas(surface,previous->surface);
    resources.masked=retainedEarthAtlas?previous->resources.masked:alphaMask(surface.imagery_rgba);
    uint32_t levels=0;
    if(resources.masked||surface.hasMaterialBlend)levels=1;
    else if(surface.material_atlas_tile_texels) {
        // Align every generated mip footprint with the source atlas charts.
        levels=1;
        auto width=surface.imagery_width,height=surface.imagery_height,tile=surface.material_atlas_tile_texels;
        while(width>=2&&height>=2&&width%2==0&&height%2==0&&tile>=4&&tile%2==0) {
            width/=2;height/=2;tile/=2;++levels;
        }
    }
    const auto addTexture=[&](std::vector<uint8_t> EarthSurfaceSnapshot::* channel,
                             uint32_t GeometryPages::* binding,NativeTextureEncoding encoding,bool normalMap=false) {
        const auto& rgba=surface.*channel;
        if(rgba.empty())return UINT32_MAX;
        if(previous) {
            const auto oldIndex=previous->resources.*binding;
            if(oldIndex!=UINT32_MAX) {
                const auto& old=*previous->scene.textures.at(oldIndex);
                if(old.width==surface.imagery_width&&old.height==surface.imagery_height&&
                   old.encoding==encoding&&old.maximumMipLevels==levels&&(!normalMap||flipNormal==previous->flipNormal)&&
                   ((retainedEarthAtlas&&binding==&GeometryPages::base)||rgba==(previous->surface.*channel)))
                    return retainTexture(scene,previous->scene,oldIndex,stats);
            }
        }
        NativeTexturePage page{surface.imagery_width,surface.imagery_height,rgba,encoding,levels};
        if(normalMap&&flipNormal)for(size_t i=1;i<page.rgba.size();i+=4)page.rgba[i]=uint8_t(255-page.rgba[i]);
        // The editable voxel atlas stores increasing transmission in its
        // intermediate tags. Native draw textures store the inverse, as
        // used by the direct model preview. Leave blend and opaque tags intact.
        if(binding==&GeometryPages::orm&&surface.hasMaterialBlend)
            for(size_t i=3;i<page.rgba.size();i+=4)
                if(page.rgba[i]>0&&page.rgba[i]<255)page.rgba[i]=uint8_t(255-page.rgba[i]);
        const auto index=uint32_t(scene.textures.size());
        scene.textures.push_back(std::make_shared<const NativeTexturePage>(std::move(page)));
        ++stats.texturePagesBuilt;
        return index;
    };
    resources.base=addTexture(&EarthSurfaceSnapshot::imagery_rgba,&GeometryPages::base,NativeTextureEncoding::Srgb);
    resources.normal=addTexture(&EarthSurfaceSnapshot::normal_rgba,&GeometryPages::normal,NativeTextureEncoding::Linear,true);
    resources.orm=addTexture(&EarthSurfaceSnapshot::mr_rgba,&GeometryPages::orm,NativeTextureEncoding::Linear);
    resources.emission=addTexture(&EarthSurfaceSnapshot::emissive_rgba,&GeometryPages::emission,
        surface.hdrEmission?NativeTextureEncoding::Rgb9e5:NativeTextureEncoding::Linear);
    return resources;
}

void validateTerrainRanges(const VoxelEarthTriangleBlocks& blocks,size_t triangleCount) {
    std::vector<std::pair<size_t,size_t>> spans;
    for(const auto& block:blocks)for(const auto& range:block) {
        const size_t first=range.first,count=range.count;
        if(!count||first>triangleCount||count>triangleCount-first)
            throw std::logic_error("invalid canonical terrain block range");
        spans.emplace_back(first,first+count);
    }
    std::sort(spans.begin(),spans.end());
    size_t end=0;
    for(const auto& [first,next]:spans) {
        if(first!=end)throw std::logic_error("canonical terrain block ranges must partition the surface mesh");
        end=next;
    }
    if(end!=triangleCount)throw std::logic_error("canonical terrain block ranges do not cover the surface mesh");
}

bool sameTerrainBlock(const EarthSurfaceSnapshot& a,const EarthSurfaceSnapshot& b,
                      const VoxelEarthTriangleBlocks& first,const VoxelEarthTriangleBlocks& second,size_t block,
                      bool aBlend,bool bBlend,bool compareBlend) {
    const auto& aRanges=first[block];
    const auto& bRanges=second[block];
    if(aRanges.size()!=bRanges.size())return false;
    for(size_t i=0;i<aRanges.size();++i) {
        if(aRanges[i].count!=bRanges[i].count)return false;
        const auto aBegin=a.indices().begin()+size_t(aRanges[i].first)*3;
        const auto bBegin=b.indices().begin()+size_t(bRanges[i].first)*3;
        // A neighboring edit may renumber the canonical vertices. The ordered
        // corners still match when the triangle and its stitched attributes
        // are identical, including normal changes along the shared edges.
        if(!std::equal(aBegin,aBegin+size_t(aRanges[i].count)*3,bBegin,[&](uint32_t x,uint32_t y) {
            return a.vertices()[x]==b.vertices()[y]&&a.surface_normals[x]==b.surface_normals[y]&&
                   a.imagery_uv[x]==b.imagery_uv[y];
        }))return false;
        if(compareBlend)for(size_t offset=0;offset<size_t(aRanges[i].count)*3;offset+=3) {
            if((aBlend&&blends(a,&aBegin[offset]))!=(bBlend&&blends(b,&bBegin[offset])))return false;
        }
    }
    return true;
}

void publishTerrainBlocks(NativeVoxelScene& scene,const EarthSurfaceSnapshot& surface,const VoxelEarthTriangleBlocks& blocks,
                          GeometryPages& resources,const PreviousSurface* previous,NativeVoxelPublicationStats& stats) {
    const auto& triangles=surface.indices();
    validateTerrainRanges(blocks,triangles.size()/3);
    const bool blendTags=hasBlendTags(surface);
    const bool oldBlendTags=previous&&hasBlendTags(previous->surface);
    const VoxelEarthTriangleBlocks* oldBlocks=nullptr;
    bool compareBlend=false;
    if(previous&&previous->resources.terrainBlocks.size()==blocks.size()) {
        oldBlocks=voxelEarthTriangleBlocks(previous->surface);
        compareBlend=blendTags!=oldBlendTags||
            (blendTags&&scene.textures.at(resources.orm)!=previous->scene.textures.at(previous->resources.orm));
    }
    std::array<std::vector<uint32_t>,2> blockIndices;
    resources.terrainBlocks.reserve(blocks.size());
    for(size_t block=0;block<blocks.size();++block) {
        const auto start=resources.pages.size();
        if(oldBlocks&&sameTerrainBlock(surface,previous->surface,blocks,*oldBlocks,block,blendTags,oldBlendTags,compareBlend)) {
            const auto [oldStart,oldEnd]=previous->resources.terrainBlocks[block];
            for(size_t i=oldStart;i<oldEnd;++i)
                resources.pages.push_back(retainPage(scene,previous->scene,previous->resources.pages[i],stats));
            ++stats.terrainBlocksReused;
        } else {
            for(auto& indices:blockIndices)indices.clear();
            for(const auto& range:blocks[block]) {
                const auto* begin=triangles.data()+size_t(range.first)*3;
                const auto* end=begin+size_t(range.count)*3;
                if(!blendTags)blockIndices[0].insert(blockIndices[0].end(),begin,end);
                else for(const auto* triangle=begin;triangle!=end;triangle+=3) {
                    auto& destination=blockIndices[blends(surface,triangle)];
                    destination.insert(destination.end(),triangle,triangle+3);
                }
            }
            for(size_t blend=0;blend<blockIndices.size();++blend)if(!blockIndices[blend].empty()) {
                auto page=compactPage(surface.vertices().size(),blockIndices[blend],[&](uint32_t original) {
                    return nativeVertex(surface,original,detail::snapshotVector(surface.surface_normals[original]));
                });
                resources.pages.push_back(publishPage(scene,std::move(page),blend!=0,stats));
            }
            ++stats.terrainBlocksRebuilt;
        }
        resources.terrainBlocks.emplace_back(start,resources.pages.size());
    }
}

GeometryPages publishSurface(NativeVoxelScene& scene,const VoxelSceneObject& object,const PreviousSurface* previous,
                             NativeVoxelPublicationStats& stats) {
    const auto& surface=object.surface();
    validateSurfaceIndices(surface);
    auto resources=publishTextures(scene,surface,flipNormalAtlas(object),previous,stats);
    const auto* blocks=voxelEarthTriangleBlocks(surface);
    if(blocks&&surface.surface_normals.size()==surface.vertices().size()&&surface.imagery_uv.size()==surface.vertices().size()) {
        publishTerrainBlocks(scene,surface,*blocks,resources,previous,stats);
        return resources;
    }

    const auto source=vertices(surface);
    const bool blendTags=hasBlendTags(surface);
    std::map<std::tuple<int64_t,int64_t,bool>,std::vector<uint32_t>> groups;
    // Imported models and ordinary voxel meshes have no canonical terrain
    // ranges. Spatially group their original triangles without cutting them.
    const bool subdivide=object.earth||surface.indices().size()>300'000;
    const double grid=object.earth?std::clamp(surface.resolution_m*32.,24.,512.):
        std::max(.1,glm::length(detail::snapshotVector(object.localBounds().max)-detail::snapshotVector(object.localBounds().min))/6.);
    for(size_t i=0;i<surface.indices().size();i+=3) {
        const auto* triangle=surface.indices().data()+i;
        int64_t east=0,south=0;
        if(subdivide) {
            const auto position=[&](unsigned j){return detail::snapshotVector(surface.vertices()[triangle[j]]);};
            const auto midpoint=(position(0)+position(1)+position(2))/3.;
            east=int64_t(std::floor(midpoint.x/grid));south=int64_t(std::floor(midpoint.z/grid));
        }
        auto& batch=groups[{east,south,blendTags&&blends(surface,triangle)}];
        batch.insert(batch.end(),triangle,triangle+3);
    }
    for(const auto& [key,indices]:groups) {
        auto page=compactPage(source.size(),indices,[&](uint32_t original){return source[original];});
        resources.pages.push_back(publishPage(scene,std::move(page),std::get<2>(key),stats));
    }
    return resources;
}

auto color(const VoxelSceneObject& object) {
    return object.material.value("color_rgba",std::array<float,4>{1,1,1,1});
}

std::set<std::string,std::less<>> selectedSolids() {
    std::set<std::string,std::less<>> result;
    const char* value=std::getenv("VSGRAYSIM_NATIVE_SOLIDS");
    if(!value)return result;
    std::string_view remaining(value);
    while(!remaining.empty()) {
        const auto split=remaining.find(',');
        auto name=remaining.substr(0,split);
        constexpr std::string_view whitespace=" \t\r\n";
        const auto first=name.find_first_not_of(whitespace);
        if(first!=name.npos)result.emplace(name.substr(first,name.find_last_not_of(whitespace)-first+1));
        remaining=split==remaining.npos?std::string_view{}:remaining.substr(split+1);
    }
    return result;
}

void updateFrameIdentity(NativeVoxelScene& scene,const VoxelSceneSnapshot& snapshot) {
    scene.revision=snapshot.revision;scene.contentRevision=snapshot.contentRevision;
    scene.tick=snapshot.tick;scene.timeSeconds=snapshot.timeSeconds();
    scene.anchor={snapshot.anchor.lat_deg,snapshot.anchor.lon_deg,snapshot.anchor.alt_m,snapshot.anchor.heading_deg};
    scene.weather=nativeSceneWeather(snapshot,scene.timeSeconds);
    if(snapshot.ocean) {
        const auto& source=*snapshot.ocean;
        const auto mean=source.meanSurface(0,0);
        NativeSceneOcean water;
        water.meanHeightM=float(mean.x);water.bottomM=float(source.bottom);water.halfExtentM=float(source.halfExtent);
        water.meanSlope={float(mean.y),float(mean.z)};
        if(source.referenceSize) {
            constexpr double radius=6378137., eccentricity=.00669437999014, degrees=.017453292519943295;
            const double sine=std::sin(degrees*snapshot.anchor.lat_deg);
            const double factor=1.-eccentricity*sine*sine;
            water.inverseEastRadius=float(std::sqrt(factor)/radius);
            water.inverseNorthRadius=float(factor*std::sqrt(factor)/(radius*(1.-eccentricity)));
        }
        water.windSpeedMps=float(source.windSpeed);water.windAzimuthDegrees=float(source.windAzimuth);
        water.absorption={float(source.absorption.x),float(source.absorption.y),float(source.absorption.z)};
        water.scattering={float(source.scattering.x),float(source.scattering.y),float(source.scattering.z)};
        water.waves.reserve(source.harmonics.size());
        for(const auto& wave:source.harmonics)water.waves.push_back({float(wave.amplitude),float(wave.k),
            float(wave.dx),float(wave.dz),wave.omega,wave.phase});
        static_assert(NativeSceneOcean::maximumWakes==VoxelOcean::maximumWakes&&
            NativeSceneOcean::maximumFoam==VoxelOcean::maximumFoam);
        water.currentMps={float(source.current.x),float(source.current.z)};
        water.wakes.reserve(source.wakes.size());
        for(const auto& wake:source.wakes)water.wakes.push_back({{float(wake.x),float(wake.z)},wake.birth,
            float(wake.amplitude),float(wake.width),float(wake.speed),float(wake.lifetime),float(wake.k)});
        water.foam.reserve(source.foam.size());
        for(const auto& foam:source.foam)water.foam.push_back({{float(foam.x),float(foam.z)},
            {float(foam.dirX),float(foam.dirZ)},foam.birth,float(foam.length),float(foam.width),float(foam.strength),
            float(foam.lifetime),foam.seed});
        for(auto& [id,hull]:snapshot.objects) {
            if(hull.motionResponse!=VoxelMotionResponse::Waves||!hull.volume||!hull.volume->occupiedCount())continue;
            auto pose=hull.pose(snapshot.tick,snapshot.fixedStep);
            auto bounds=hull.localBounds();
            auto size=bounds.max-bounds.min;
            auto center=pose*((bounds.max+bounds.min)*.5);
            int axis=size.z>=size.x?2:0;
            float draft=water.meanHeightM-float(center.y-size.y*.5);
            if(draft<=0||draft>=size.y)continue;
            water.hulls.push_back({std::hash<std::string>{}(id),{float(center.x),float(center.z)},
                {float(pose[axis][0]),float(pose[axis][2])},{float(hull.velocity.x),float(hull.velocity.z)},
                float(size[axis]),float(size[2-axis]),draft});
        }
        scene.ocean=std::move(water);
    } else scene.ocean.reset();
}
}

std::size_t appendNativeTerrainLods(render::NativeVoxelScene& scene) {
    const auto start=scene.geometry.size();
    std::map<uint32_t,std::array<render::NativeSurfaceLod,2>> indexed;
    for(auto& draw:scene.draws) {
        if(!draw.terrain||draw.transparent||draw.lod[0].geometry!=UINT32_MAX)continue;
        const auto [entry,added]=indexed.try_emplace(draw.geometry);
        if(added) {
            const auto fine=scene.geometry.at(draw.geometry);
            entry->second=appendCoarsePages(scene,*fine);
        }
        draw.lod=entry->second;
    }
    return scene.geometry.size()-start;
}

render::NativeSceneWeather nativeSceneWeather(const VoxelSceneSnapshot& snapshot,double seconds) {
    const auto utc=sceneUtc(snapshot.utcOrigin,seconds);
    const auto selected=snapshot.weather.sample(seconds);
    const auto ground=snapshot.weather.surface(seconds);
    return {{utc.year,utc.month,utc.day},utc.hours,float(selected.cover),float(selected.rain),float(selected.snow),
        float(selected.humidity),float(selected.windSpeed),float(selected.windAzimuth),float(selected.visibility),
        float(selected.cloudBase),float(selected.cloudTop),float(ground.wetness),float(ground.snowCover),
        float(selected.fogHeight),float(selected.overcast),float(selected.lightningActivity)};
}

render::NativeEarthSettings nativeEarthSurroundingTerrain(const VoxelSceneSnapshot& snapshot,
        std::span<const render::NativeEarthSettings::ChartSurface> retained) {
    using ChartSurface=render::NativeEarthSettings::ChartSurface;
    render::NativeEarthSettings settings;
    const auto chart=render::nativeEarthChart({snapshot.anchor.lat_deg,snapshot.anchor.lon_deg,
        snapshot.anchor.alt_m,snapshot.anchor.heading_deg});
    for(const auto& [id,object]:snapshot.objects) {
        (void)id;
        if(object.role!="terrain"||!object.earth||!object.parentId.empty()||!object.earth->strictCoverage())continue;
        const auto bound=object.earth->bounds();
        const auto local=detail::snapshotPose(object.pose(snapshot.tick,snapshot.fixedStep));
        const auto point=[&](glm::dvec3 offset) {
            const auto p=detail::transformPosition(local,offset);
            return chart.toEcef({p.x,p.y,p.z});
        };
        const auto origin=point({});
        const auto axis=[&](glm::dvec3 vector) {
            const auto p=point(vector);
            return render::NativeEarthVector{p[0]-origin[0],p[1]-origin[1],p[2]-origin[2]};
        };
        ChartSurface region{{origin,axis({1,0,0}),axis({0,1,0}),axis({0,0,1})},
            bound.min.x,bound.max.x,bound.min.z,bound.max.z,std::min(-20000.,bound.min.y)};
        const auto& surface=object.surface();
        region.surfaceRevision=surface.revision;
        if(const auto old=std::find_if(retained.begin(),retained.end(),[&](const auto& candidate) {
            return candidate.surfaceRevision==region.surfaceRevision&&candidate.minX==region.minX&&
                candidate.maxX==region.maxX&&candidate.minZ==region.minZ&&candidate.maxZ==region.maxZ;
        });old!=retained.end()) {
            region.transitionM=old->transitionM;
            region.edges=old->edges;
        } else if(!surface.indices().empty()) {
            const auto sideX=region.maxX-region.minX,sideZ=region.maxZ-region.minZ;
            const auto spacing=std::max(16.,surface.resolution_m);
            region.transitionM=std::clamp(std::min(sideX,sideZ)*.12,40.,600.);
            auto profiles=std::make_shared<ChartSurface::EdgeProfiles>();
            // A slight inward bias lets a boundary ray hit the same
            // authoritative cap even when the outer triangle is half-open.
            constexpr double bias=.001;
            for(size_t edge=0;edge<profiles->size();++edge) {
                const bool eastWest=edge<2;
                const auto count=unsigned(std::clamp(std::ceil((eastWest?sideZ:sideX)/spacing)+1.,2.,257.));
                auto& samples=(*profiles)[edge];
                samples.reserve(count);
                for(unsigned i=0;i<count;++i) {
                    const auto f=double(i)/(count-1);
                    const auto x=eastWest?(edge==0?region.minX+bias:region.maxX-bias):
                        std::lerp(region.minX+bias,region.maxX-bias,f);
                    const auto z=eastWest?std::lerp(region.minZ+bias,region.maxZ-bias,f):
                        (edge==2?region.minZ+bias:region.maxZ-bias);
                    const auto sample=surface.sampleLocal(x,z);
                    if(sample.status==SurfaceStatus::NoData)
                        samples.push_back({std::numeric_limits<float>::quiet_NaN(),{0,1,0}});
                    else samples.push_back({float(sample.height),
                        {float(sample.normal.x),float(sample.normal.y),float(sample.normal.z)}});
                }
            }
            region.edges=std::move(profiles);
        }
        settings.localTerrain.push_back(std::move(region));
    }
    return settings;
}

struct NativeVoxelPublication::State {
    explicit State(Solids mode) : policy(mode) {}
    const Solids policy;
    // Never publish pointers into this per-view scratch space.
    core::ScratchArena<64*1024> scratch;
    VoxelSceneSnapshotPtr snapshot;
    render::NativeVoxelScene scene;
    std::map<SurfaceIdentity,GeometryPages> surfaces;
    const std::set<std::string,std::less<>> solidObjects=selectedSolids();
    std::string selectedSolid;
    NativeVoxelPublicationStats stats;
};

NativeVoxelPublication::NativeVoxelPublication(Solids mode):state_(std::make_unique<State>(mode)) {}
NativeVoxelPublication::~NativeVoxelPublication()=default;

const NativeVoxelPublicationStats& NativeVoxelPublication::stats() const {return state_->stats;}

const render::NativeVoxelScene& NativeVoxelPublication::update(VoxelSceneSnapshotPtr next,std::string_view selectedSolid) {
    if(!next)throw std::invalid_argument("native voxel publication needs a scene snapshot");
    auto& state=*state_;
    if(state.snapshot==next&&state.selectedSolid==selectedSolid)return state.scene;
    NativeVoxelPublicationStats stats;
    render::NativeVoxelScene candidate;
    updateFrameIdentity(candidate,*next);
    state.scratch.reset();
    auto* scratch=state.scratch.resource();
    std::pmr::set<std::string_view,std::less<>> wanted(scratch);
    for(const auto& key:state.solidObjects)wanted.emplace(key);
    if(!selectedSolid.empty())wanted.emplace(selectedSolid);
    for(const auto& [id,object]:next->objects)
        if(state.policy==Solids::AllVolumes||object.provenance.value("native_voxel_surface",false)||
           object.provenance.contains("foliage_wind")||
           object.provenance.value("type",std::string())=="volume"||
           object.provenance.contains("visual_paint")||object.provenance.value("visual_voxel_subdivision",1)>1)
            wanted.emplace(id);
    // Small independent building volumes dominate cold publication in cities.
    // Reserve output slots before workers start. Large volumes stay serial to
    // bound the compiler's temporary memory, as do subsequent dirty updates.
    struct InitialSolid {const VoxelSceneObject* object;size_t index;NativeVoxelPublicationStats counts;};
    std::pmr::vector<InitialSolid> initialSolids(scratch);
    if(!state.snapshot)initialSolids.reserve(wanted.size());
    auto selected=wanted.begin();
    auto previous=state.scene.solids.begin();
    candidate.solids.reserve(std::min(wanted.size(),next->objects.size()));
    for(const auto& [id,object]:next->objects) {
        while(selected!=wanted.end()&&*selected<id)++selected;
        if(selected==wanted.end())break;
        if(*selected!=id||!object.volume)continue;
        const size_t localDetail=id==selectedSolid?0:detail::localDisplayCount(object);
        if(!localDetail&&!state.snapshot&&wanted.size()>=8&&object.volume->cellCount()<=262144) {
            initialSolids.push_back({&object,candidate.solids.size(),{}});
            candidate.solids.emplace_back();
            continue;
        }
        const VoxelSceneObject* old=nullptr;
        if(state.snapshot) {
            const auto objectBefore=state.snapshot->objects.find(id);
            if(objectBefore!=state.snapshot->objects.end())old=&objectBefore->second;
        }
        // Both snapshots publish solids in object-key order.
        while(previous!=state.scene.solids.end()&&previous->object<id)++previous;
        // Section coordinates refer to the authoritative cell lattice.
        candidate.solids.push_back(detail::publishSolid(object,displayPose(object,*next,candidate.weather),old,
            previous!=state.scene.solids.end()&&previous->object==id?&*previous:nullptr,stats,id!=selectedSolid));
        auto inner=previous;
        for(size_t level=1;level<=localDetail;++level) {
            if(inner!=state.scene.solids.end()&&inner->object==id)++inner;
            candidate.solids.push_back(detail::publishSolid(object,candidate.solids.back().pose,old,
                inner!=state.scene.solids.end()&&inner->object==id?&*inner:nullptr,stats,true,level));
        }
    }
    if(!initialSolids.empty()) {
        // Terrain and building costs differ by orders of magnitude. Claim
        // work dynamically, leaving all published indices in object order.
        std::atomic_size_t nextJob{0};
        render::VoxelTaskScheduler::shared().parallelFor(render::VoxelTaskScheduler::Kind::Voxel,
            initialSolids.size(),[&](size_t,size_t) {
                for(;;) {
                    const auto i=nextJob.fetch_add(1,std::memory_order_relaxed);
                    if(i>=initialSolids.size())break;
                    auto& job=initialSolids[i];
                    const auto& o=*job.object;
                    candidate.solids[job.index]=detail::publishSolid(o,displayPose(o,*next,candidate.weather),
                        nullptr,nullptr,job.counts,o.id!=selectedSolid);
                }
            });
        for(const auto& job:initialSolids) {
            stats.solidPagesBuilt+=job.counts.solidPagesBuilt;
            stats.solidPagesExamined+=job.counts.solidPagesExamined;
            stats.solidPagesScheduled+=job.counts.solidPagesScheduled;
        }
    }
    bool reuse=state.snapshot&&state.snapshot->objects.size()==next->objects.size();
    if(reuse)for(const auto& [id,object]:next->objects) {
        const auto before=state.snapshot->objects.find(id);
        if(before==state.snapshot->objects.end()||&before->second.surface()!=&object.surface()||
           flipNormalAtlas(before->second)!=flipNormalAtlas(object)) {reuse=false;break;}
    }
    if(reuse) {
        // Resolve before applying so a malformed authored value cannot leave a
        // previously published set with a partly replaced instance transform.
        struct Instance {NativeMatrix pose;std::array<float,4> tint;GlassSlab glass;};
        std::pmr::map<std::string_view,Instance,std::less<>> instances(scratch);
        for(const auto& [id,object]:next->objects)
            instances.emplace(id,Instance{displayPose(object,*next,candidate.weather),color(object),object.glassSlab});
        for(auto& draw:state.scene.draws) {
            const auto& [pose,tint,glass]=instances.at(draw.object);
            draw.pose=pose;draw.tint=tint;
            draw.glassThicknessM=glass.thicknessM;draw.glassAttenuationDistanceM=glass.attenuationDistanceM;
            draw.glassAttenuationColor={glass.attenuationColor.r,glass.attenuationColor.g,glass.attenuationColor.b};
        }
        stats.geometryPagesReused=state.scene.geometry.size();
        stats.texturePagesReused=state.scene.textures.size();
        for(const auto& [identity,surface]:state.surfaces) {
            (void)identity;
            stats.terrainBlocksReused+=surface.terrainBlocks.size();
        }
        candidate.geometry=std::move(state.scene.geometry);
        candidate.textures=std::move(state.scene.textures);
        candidate.draws=std::move(state.scene.draws);
    } else {
        // Terrain LOD simplification is independent per immutable tile. Build
        // private tables on workers. Merge in object order to preserve indices,
        // deduplication and byte-identical geometry across thread counts.
        struct Tile {
            const VoxelSceneObject* object;
            render::NativeVoxelScene pages;
            GeometryPages resources;
            NativeVoxelPublicationStats counts;
        };
        std::map<SurfaceIdentity,Tile> initial;
        if(!state.snapshot) {
            std::pmr::vector<Tile*> jobs(scratch);
            for(const auto& [_,object]:next->objects) {
                if(object.role!="terrain")continue;
                const auto& surface=object.surface();
                if(!voxelEarthTriangleBlocks(surface))continue;
                auto [it,added]=initial.try_emplace({&surface,flipNormalAtlas(object)});
                if(!added)continue;
                it->second.object=&object;
                jobs.push_back(&it->second);
            }
            std::atomic_size_t nextTile{0};
            std::sort(jobs.begin(),jobs.end(),[](const Tile* a,const Tile* b) {
                return a->object->surface().indices().size()>b->object->surface().indices().size();
            });
            if(jobs.size()<2)initial.clear();
            else render::VoxelTaskScheduler::shared().parallelFor(render::VoxelTaskScheduler::Kind::Terrain,
                jobs.size(),[&](size_t,size_t) {
                    for(;;) {
                        const auto i=nextTile.fetch_add(1,std::memory_order_relaxed);
                        if(i>=jobs.size())break;
                        auto& t=*jobs[i];
                        t.resources=publishSurface(t.pages,*t.object,nullptr,t.counts);
                    }
                });
        }
        std::map<SurfaceIdentity,GeometryPages> allocated;
        for(const auto& [id,object]:next->objects) {
            const auto& surface=object.surface();
            if(surface.indices().empty()&&!voxelEarthTriangleBlocks(surface))continue;
            const SurfaceIdentity identity{&surface,flipNormalAtlas(object)};
            auto [asset,created]=allocated.try_emplace(identity);
            if(created) {
                const auto previous=state.surfaces.find(identity);
                if(auto row=initial.find(identity);row!=initial.end()) {
                    auto& tile=row->second;
                    NativeVoxelPublicationStats merged;
                    asset->second=retainSurface(candidate,tile.pages,tile.resources,merged);
                    stats.geometryPagesBuilt+=tile.counts.geometryPagesBuilt;
                    stats.texturePagesBuilt+=tile.counts.texturePagesBuilt;
                    stats.terrainBlocksRebuilt+=tile.counts.terrainBlocksRebuilt;
                    initial.erase(row);
                } else if(previous!=state.surfaces.end())asset->second=retainSurface(candidate,state.scene,previous->second,stats);
                else {
                    std::optional<PreviousSurface> old;
                    if(state.snapshot) {
                        const auto oldObject=state.snapshot->objects.find(id);
                        if(oldObject!=state.snapshot->objects.end()) {
                            const SurfaceIdentity oldIdentity{&oldObject->second.surface(),flipNormalAtlas(oldObject->second)};
                            if(const auto oldResources=state.surfaces.find(oldIdentity);oldResources!=state.surfaces.end())
                                old.emplace(PreviousSurface{state.scene,*oldIdentity.first,oldResources->second,oldIdentity.second});
                        }
                    }
                    asset->second=publishSurface(candidate,object,old?&*old:nullptr,stats);
                }
            }
            const auto& resources=asset->second;
            const auto pose=displayPose(object,*next,candidate.weather);
            const auto tint=color(object);
            for(const auto& page:resources.pages) {
                render::NativeSurfaceDraw draw{id,page.fine,resources.base,pose,tint};
                draw.normalTexture=resources.normal;draw.surfaceTexture=resources.orm;draw.emissiveTexture=resources.emission;
                if(resources.orm!=UINT32_MAX)draw.surface={1,1,1,0};
                if(resources.masked)draw.surface[3]=.05f;
                draw.lod=page.lod;
                draw.transparent=page.transparent;
                draw.terrain=object.role=="terrain";
                if(draw.terrain&&resources.orm==UINT32_MAX)draw.surface[1]=.84f;
                draw.glassThicknessM=object.glassSlab.thicknessM;
                draw.glassAttenuationDistanceM=object.glassSlab.attenuationDistanceM;
                const auto c=object.glassSlab.attenuationColor;
                draw.glassAttenuationColor={c.r,c.g,c.b};
                candidate.draws.push_back(std::move(draw));
            }
        }
        render::validateNativeVoxelScene(candidate,false);
        state.surfaces=std::move(allocated);
    }
    state.scene=std::move(candidate);
    state.snapshot=std::move(next);
    state.selectedSolid=std::string(selectedSolid);
    state.stats=stats;
    return state.scene;
}

}
