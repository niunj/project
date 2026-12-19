#include <vsgraysim/render/StreamedScenePages.h>
#include "TerrainDisplayPages.h"
#include <vsgraysim/render/VulkanSceneRenderer.h>
#include <vsgraysim/render/VulkanGeometryPagePool.h>

#include <vsgraysim/earth/SceneTasks.h>
#include <vsgraysim/earth/EarthSurface.h>
#include <vsgraysim/earth/TerrainCloudShadow.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <vsg/all.h>

#include <chrono>
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace vsgraysim::render {
namespace {

using Draw = vsg::VertexIndexDraw;
constexpr unsigned retention = 8;

bool intersects(const vsg::dbox& bounds, const std::array<vsg::dvec4, 6>& planes, double fringe) {
    for (const auto& plane : planes) {
        const vsg::dvec3 normal{plane.x, plane.y, plane.z};
        const double support =
            plane.x * (plane.x >= 0 ? bounds.max.x : bounds.min.x) +
            plane.y * (plane.y >= 0 ? bounds.max.y : bounds.min.y) +
            plane.z * (plane.z >= 0 ? bounds.max.z : bounds.min.z);
        if (support + plane.w < -(fringe + .01) * vsg::length(normal)) return false;
    }
    return true;
}

size_t bytes(const Draw& draw) {
    return draw.indices->data->dataSize() + draw.arrays[0]->data->dataSize() +
        draw.arrays[1]->data->dataSize() + draw.arrays[2]->data->dataSize();
}

constexpr auto unsetIndex = std::numeric_limits<uint32_t>::max();
vsg::ref_ptr<Draw> buildPage(const Draw& source, const std::vector<uint32_t>& indices,
                           std::vector<uint32_t>* scratch=nullptr) {
    const auto vertices = source.arrays[0]->data.cast<vsg::vec3Array>();
    const auto normals = source.arrays[1]->data.cast<vsg::vec3Array>();
    const auto uv = source.arrays[2]->data.cast<vsg::vec2Array>();
    auto local = vsg::uintArray::create(indices.size());
    std::vector<uint32_t> storage, originals;
    if(!scratch)storage.resize(vertices->size(),unsetIndex);
    auto& mapping=scratch?*scratch:storage;
    for (size_t i = 0; i < indices.size(); ++i) {
        const auto global = indices[i];
        auto& index = mapping[global];
        if (index == unsetIndex) {
            index = uint32_t(originals.size());
            originals.push_back(global);
        }
        (*local)[i] = index;
    }
    auto positions = vsg::vec3Array::create(originals.size());
    auto directions = vsg::vec3Array::create(originals.size());
    auto coords = vsg::vec2Array::create(originals.size());
    for (size_t i = 0; i < originals.size(); ++i) {
        (*positions)[i] = (*vertices)[originals[i]];
        (*directions)[i] = (*normals)[originals[i]];
        (*coords)[i] = (*uv)[originals[i]];
        mapping[originals[i]]=unsetIndex;
    }
    auto draw = Draw::create();
    draw->assignArrays({positions, directions, coords});
    draw->assignIndices(local);
    draw->indexCount = uint32_t(local->size());
    draw->instanceCount = 1;
    return draw;
}
}

TerrainGeometryPages::TerrainGeometryPages(vsg::ref_ptr<Draw> source,const earth::EarthSurfaceSnapshot& surface,
                                           const TerrainGeometryPages* previous) {
    const auto* blocks=earth::voxelEarthTriangleBlocks(surface);
    if(!blocks||!source||source->arrays.size()<3)throw std::invalid_argument("missing canonical terrain blocks");
    const auto vertices=source->arrays[0]->data.cast<vsg::vec3Array>();
    const auto normals=source->arrays[1]->data.cast<vsg::vec3Array>();
    const auto uv=source->arrays[2]->data.cast<vsg::vec2Array>();
    const auto indices=source->indices->data.cast<vsg::uintArray>();
    std::vector<uint32_t> scratch(vertices->size(),unsetIndex),triangles;
    draws.resize(blocks->size());
    versions.resize(draws.size());
    size_t covered=0;
    for(size_t i=0;i<blocks->size();++i) {
        triangles.clear();
        for(const auto range:blocks->at(i)) {
            const size_t first=size_t(range.first)*3,count=size_t(range.count)*3;
            if(first+count>indices->size())throw std::logic_error("invalid canonical terrain block range");
            triangles.insert(triangles.end(),indices->data()+first,indices->data()+first+count);
        }
        covered+=triangles.size();
        auto old=previous&&previous->draws.size()==draws.size()?previous->draws[i]:nullptr;
        if(previous&&previous->versions.size()==versions.size())versions[i]=previous->versions[i];
        if(triangles.empty()) {
            if(old)++versions[i];
            continue;
        }
        bool same=old&&old->indexCount==triangles.size();
        if(same) {
            const auto index=old->indices->data.cast<vsg::uintArray>();
            const auto p=old->arrays[0]->data.cast<vsg::vec3Array>();
            const auto n=old->arrays[1]->data.cast<vsg::vec3Array>();
            const auto tex=old->arrays[2]->data.cast<vsg::vec2Array>();
            same=std::equal(triangles.begin(),triangles.end(),index->begin(),[&](uint32_t a,uint32_t b) {
                return (*vertices)[a]==(*p)[b]&&(*normals)[a]==(*n)[b]&&(*uv)[a]==(*tex)[b];
            });
        }
        if(same) {draws[i]=std::move(old);++reused;}
        else {draws[i]=buildPage(*source,triangles,&scratch);++rebuilt;++versions[i];}
        node->addChild(draws[i]);
    }
    if(covered!=indices->size())throw std::logic_error("canonical terrain blocks do not cover the display mesh");
}

TerrainDisplayPages::TerrainDisplayPages(vsg::ref_ptr<Draw> source, double splitX, double splitZ, double fringe,
                                         std::shared_ptr<const earth::EarthSurfaceSnapshot> surface,
                                         std::shared_ptr<earth::TerrainCloudShadow> lighting,
                                         const TerrainDisplayPages* previous,
                                         std::shared_ptr<VulkanGeometryPagePool> geometryPool,std::string scene,std::string object,
                                         std::shared_ptr<VulkanTexturePagePool> texturePool)
    : source_(std::move(source)),surface_(std::move(surface)),lighting_(std::move(lighting)),
      geometryPool_(std::move(geometryPool)),texturePool_(std::move(texturePool)),
      scene_(std::move(scene)),object_(std::move(object)),fringe_(fringe) {
    if (!source_ || source_->arrays.size() < 3 || !source_->indices)
        throw std::invalid_argument("terrain page source draw is incomplete");
    const auto vertices = source_->arrays[0]->data.cast<vsg::vec3Array>();
    const auto normals = source_->arrays[1]->data.cast<vsg::vec3Array>();
    const auto uv = source_->arrays[2]->data.cast<vsg::vec2Array>();
    const auto indices = source_->indices->data.cast<vsg::uintArray>();
    if (!vertices || !normals || !uv || !indices || normals->size() != vertices->size() ||
        uv->size() != vertices->size() || indices->size() % 3 || indices->size() != source_->indexCount)
        throw std::invalid_argument("terrain page source has inconsistent arrays");
    stats_.originalBytes = bytes(*source_);
    stats_.originalTextureBytes=surface_->imagery_rgba.size();
    stats_.textureBytes=lighting_->fallbackTextureBytes();
    for (auto& page : pages_) page.sourceIndices = std::make_shared<std::vector<uint32_t>>();
    vsg::dbox totalBounds;
    for(const auto& p:*vertices)totalBounds.add(vsg::dvec3(p));
    const auto slice=[](double point,double low,double split,double high){
        const bool upper=point>=split;
        const double start=upper?split:low,end=upper?high:split;
        const double fraction=(point-start)/std::max(end-start,1.e-7);
        return (upper?pagesPerAxis/2:0)+
               size_t(std::clamp(int(fraction*(pagesPerAxis/2)),0,int(pagesPerAxis/2)-1));
    };
    for (size_t i = 0; i < indices->size(); i += 3) {
        const std::array<uint32_t, 3> triangle{(*indices)[i], (*indices)[i+1], (*indices)[i+2]};
        if (triangle[0] >= vertices->size() || triangle[1] >= vertices->size() || triangle[2] >= vertices->size())
            throw std::invalid_argument("terrain page source has an invalid triangle");
        const auto a = vsg::dvec3((*vertices)[triangle[0]]);
        const auto b = vsg::dvec3((*vertices)[triangle[1]]);
        const auto c = vsg::dvec3((*vertices)[triangle[2]]);
        const auto center = (a + b + c) / 3.;
        auto& page=pages_[slice(center.x,totalBounds.min.x,splitX,totalBounds.max.x)+pagesPerAxis*
                          slice(center.z,totalBounds.min.z,splitZ,totalBounds.max.z)];
        page.sourceIndices->insert(page.sourceIndices->end(), triangle.begin(), triangle.end());
        page.bounds.add(a);
        page.bounds.add(b);
        page.bounds.add(c);
    }
    if (!previous) return;
    const auto oldPositions = previous->source_->arrays[0]->data.cast<vsg::vec3Array>();
    const auto oldNormals = previous->source_->arrays[1]->data.cast<vsg::vec3Array>();
    const auto oldUv = previous->source_->arrays[2]->data.cast<vsg::vec2Array>();
    for (size_t i=0;i<pages_.size();++i) {
        const auto& old = previous->pages_[i];
        auto& page = pages_[i];
        if (!old.draw) continue;
        // Compare the actual triangle attributes. Compaction can give the same
        // surface different global indices after a neighboring page changes.
        const bool same = std::equal(page.sourceIndices->begin(), page.sourceIndices->end(),
            old.sourceIndices->begin(), old.sourceIndices->end(), [&](uint32_t a,uint32_t b) {
                return (*vertices)[a]==(*oldPositions)[b] && (*normals)[a]==(*oldNormals)[b] &&
                       (*uv)[a]==(*oldUv)[b];
            });
        if (!same) continue;
        page.draw = old.draw;
        page.textured=old.textured;
        page.textureBytes=old.textureBytes;
        stats_.textureBytes+=page.textureBytes;
        page.outsideFrames = old.outsideFrames;
        node_->addChild(page.textured?vsg::ref_ptr<vsg::Node>(page.textured):vsg::ref_ptr<vsg::Node>(page.draw));
        page.demand=old.demand;
        page.texturePage=old.texturePage;
        page.remap=old.remap;
        ++stats_.reusedResident;
        ++stats_.resident;
        stats_.residentBytes += bytes(*page.draw);
    }
}

void TerrainDisplayPages::prepareTexture(Page& page) {
    if(!page.draw||page.textured||page.readyTexture.image||page.texturePreparation.valid()||
       stats_.originalTextureBytes<=lighting_->fallbackTextureBytes())return;
    auto coords=page.draw->arrays[2]->data.cast<vsg::vec2Array>();
    static earth::SceneTasks tasks(2,1);
    page.texturePreparation=tasks.submit(earth::SceneTaskKind::Terrain,[surface=surface_,coords] {
        vsg::vec2 low(1,1),high(0,0);
        for(const auto& uv:*coords)for(int axis=0;axis<2;++axis){
            low[axis]=std::min(low[axis],uv[axis]);
            high[axis]=std::max(high[axis],uv[axis]);
        }
        const int sourceWidth=int(surface->imagery_width),sourceHeight=int(surface->imagery_height);
        // Keep the sampling lattice and mip alignment across page edges.
        const auto start=[](float t,int size){return std::clamp(int(t*size)/16*16-16,0,size-1);};
        const auto end=[](float t,int size){return std::clamp((int(t*size)/16+2)*16,1,size);};
        const int x=start(low.x,sourceWidth),y=start(low.y,sourceHeight);
        const int width=end(high.x,sourceWidth)-x,height=end(high.y,sourceHeight)-y;
        auto image=vsg::ubvec4Array2D::create(width,height);
        image->properties.format=VK_FORMAT_R8G8B8A8_SRGB;
        for(int row=0;row<height;++row)
            std::memcpy(image->data()+size_t(row)*width,
                        surface->imagery_rgba.data()+4*(size_t(y+row)*sourceWidth+x),size_t(width)*4);
        return Texture{image,{float(sourceWidth)/width,float(sourceHeight)/height,-float(x)/width,-float(y)/height}};
    });
}

void TerrainDisplayPages::prepare(Page& page) {
    if (page.draw || page.preparation.valid()) return;
    static earth::SceneTasks tasks(2, 1);
    page.preparation = tasks.submit(earth::SceneTaskKind::Terrain,
        [source = source_, indices = page.sourceIndices] { return buildPage(*source, *indices); });
}

void TerrainDisplayPages::requestTextures(vsg::Device& device,render::DevicePageBudget& budget,const vsg::Camera& camera,
    const vsg::dmat4& model,std::vector<render::DevicePageRequest>& requests) {
    for(size_t index=0;index<pages_.size();++index) {
        auto& page=pages_[index];
        if(!page.draw)continue;
        const double coverage=render::projectedSceneCoverage(camera,model,page.bounds);
        if(coverage<=.002)continue;
        if(!page.textured&&!page.candidate&&!page.texturePage) {
            prepareTexture(page);
            if(page.texturePreparation.valid()&&page.texturePreparation.wait_for(std::chrono::seconds(0))==std::future_status::ready)
                page.readyTexture=page.texturePreparation.get();
            if(page.readyTexture.image) {
                if(!page.demand.key)page.demand.key=budget.newKey();
                auto image=lighting_->texturePageImage(page.readyTexture.image);
                page.remap=page.readyTexture.remap;
                if(texturePool_) {
                    const auto& dataset=surface_->source;
                    page.texturePage=texturePool_->identify({dataset.empty()?scene_:dataset,
                        dataset.empty()?object_:std::string{},uint32_t(index),
                        DevicePageKind::TerrainTexture,TexturePageLevel::Detail},*image);
                    if(page.texturePage)page.demand=texturePool_->demand(page.texturePage,page.demand.key,coverage);
                } else {
                    page.demand.bytes=render::prepareStreamImage(device,*image);
                    page.candidate=std::move(image);
                }
            }
        }
        if(page.demand.bytes) {
            auto request=page.demand;
            request.coverage=coverage;
            requests.push_back(request);
        }
    }
}

bool TerrainDisplayPages::dropTextures(const Retire& retire) {
    auto removed=vsg::Group::create();
    for(auto& page:pages_)if(page.textured) {
        removed->addChild(std::move(page.textured));
        page.textureBytes=0;
        ++stats_.textureEvictions;
    }
    if(removed->children.empty())return false;
    node_->children.clear();
    for(const auto& page:pages_)if(page.draw)node_->addChild(page.draw);
    stats_.textureBytes=lighting_->fallbackTextureBytes();
    retire(removed);
    return true;
}

bool TerrainDisplayPages::update(SceneFrameExecutor& viewer, const vsg::Camera& camera, const vsg::dmat4& localToWorld,
    const Retire& retire,render::DevicePageBudget* budget,std::span<const render::DevicePageRequest> requests) {
    const auto viewport=camera.getViewport();
    if (!viewer.compileManager||viewport.height<=0.) return false;
    const auto clip = vsg::transpose(camera.projectionMatrix->transform() * camera.viewMatrix->transform() * localToWorld);
    const std::array<vsg::dvec4, 6> planes{clip[3]+clip[0], clip[3]-clip[0], clip[3]+clip[1],
        clip[3]-clip[1], clip[2], clip[3]-clip[2]};
    const auto eye=vsg::inverse(camera.viewMatrix->transform()*localToWorld)*vsg::dvec3{};
    const double projectionScale=std::abs(camera.projectionMatrix->transform()[1][1])*
        viewport.height*.5;
    std::array<bool,pageCount> visible{},near{};
    std::array<double,pageCount> importance{};
    stats_.visible = 0;
    for (size_t index = 0; index < pages_.size(); ++index) {
        auto& page = pages_[index];
        if (page.sourceIndices->empty()) continue;
        const auto centre=(page.bounds.max+page.bounds.min)*.5;
        const double radius=vsg::length(page.bounds.max-page.bounds.min)*.5;
        importance[index]=radius*projectionScale/std::max(1.,vsg::length(centre-eye)-radius*.45);
        const bool resolvable=importance[index]>(page.draw?.45:.65);
        visible[index]=resolvable&&intersects(page.bounds,planes,0);
        near[index]=resolvable&&(visible[index]||intersects(page.bounds,planes,fringe_));
        if (visible[index]) {
            ++stats_.visible;
            prepare(page);
        }
        if (near[index]) page.outsideFrames = 0;
        else if (page.outsideFrames < retention) ++page.outsideFrames;
    }

    std::array<vsg::ref_ptr<Draw>,pageCount> requested;
    std::array<vsg::ref_ptr<vsg::StateGroup>,pageCount> textures;
    std::array<size_t,pageCount> textureBytes{};
    vsg::ref_ptr<vsg::Group> additions;
    bool changed = false;
    for (size_t index = 0; index < pages_.size(); ++index) {
        auto& page = pages_[index];
        if (near[index]) prepare(page);
        if (page.preparation.valid() && (visible[index] ||
            page.preparation.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
            auto candidate = page.preparation.get();
            if (near[index]) {
                if (!additions) additions = vsg::Group::create();
                additions->addChild(candidate);
                requested[index] = std::move(candidate);
            }
        }
        if (page.draw && page.outsideFrames < retention) requested[index] = page.draw;
        changed |= requested[index] != page.draw;
    }
    // Prefer the pages that cover the most screen area. Keep a small
    // shared fallback resident and promote at most one fine image per update.
    std::array<size_t,pageCount> order{};
    for(size_t i=0;i<pageCount;++i)order[i]=i;
    std::sort(order.begin(),order.end(),[&](auto a,auto b){return importance[a]>importance[b];});
    size_t capacity=stats_.originalTextureBytes*.82, promotions=0,used=0;
    for(auto i:order){
        auto& page=pages_[i];
        if(budget) {
            const auto bin=std::find_if(requests.begin(),requests.end(),[&](const auto& request){return request.key==page.demand.key;});
            if(requested[i]&&bin!=requests.end()&&bin->selected) {
                if(page.textured) {
                    textures[i]=page.textured;
                    textureBytes[i]=page.textureBytes;
                } else if(!promotions&&(page.candidate||page.texturePage)) {
                    auto image=page.texturePage?texturePool_->acquire(page.texturePage,viewer,budget,&*bin):page.candidate;
                    if(image&&(page.texturePage||render::uploadStreamImage(
                        *viewer.recordAndSubmitTasks.front()->device,viewer,*image,*budget,*bin))) {
                        page.candidate=nullptr;
                        textures[i]=lighting_->texturePage(std::move(image),page.remap,requested[i]);
                        textureBytes[i]=bin->bytes;
                        if(!additions)additions=vsg::Group::create();
                        additions->addChild(textures[i]);
                        ++promotions;
                    }
                }
            }
            used+=textureBytes[i];
            changed|=textures[i]!=page.textured;
            continue;
        }
        const bool keep=requested[i]&&near[i]&&importance[i]>(page.textured?80.:110.);
        if(keep&&page.textured&&used+page.textureBytes<=capacity){
            textures[i]=page.textured;textureBytes[i]=page.textureBytes;
        }else if(keep&&!page.textured){
            prepareTexture(page);
            if(page.texturePreparation.valid()&&
                page.texturePreparation.wait_for(std::chrono::seconds(0))==std::future_status::ready)
                page.readyTexture=page.texturePreparation.get();
            if(!promotions&&page.readyTexture.image){
                const size_t bytes=page.readyTexture.image->dataSize();
                if(used+bytes<=capacity){
                    textures[i]=lighting_->texturePage(lighting_->texturePageImage(page.readyTexture.image),page.readyTexture.remap,requested[i]);
                    page.readyTexture={};
                    textureBytes[i]=bytes;
                    if(!additions)additions=vsg::Group::create();
                    additions->addChild(textures[i]);
                    ++promotions;
                }
            }
        }
        if(!keep){
            page.readyTexture={};
            if(page.texturePreparation.valid()&&
               page.texturePreparation.wait_for(std::chrono::seconds(0))==std::future_status::ready)
                page.texturePreparation.get();
        }
        used+=textureBytes[i];
        changed|=textures[i]!=page.textured;
    }
    if (!changed) return false;
    if(geometryPool_) {
        std::vector<GeometryPageInput> uploads;
        for(size_t i=0;i<pageCount;++i)if(requested[i]&&requested[i]!=pages_[i].draw)
            uploads.push_back({{scene_,object_,GeometryPageKind::TerrainStream,uint32_t(i)},requested[i]});
        if(!uploads.empty())geometryPool_->upload(uploads);
    }
    // Retire the old buffers only after submitted draws have released them.
    if(!retire)render::waitForSceneDraws(viewer);
    if (additions) {
        auto compiled = viewer.compileManager->compile(additions);
        if (!compiled) throw std::runtime_error("terrain page upload failed: " + compiled.message);
        viewer.publish(compiled);
    }
    if(retire) {
        auto released=vsg::Group::create();
        for(size_t i=0;i<pageCount;++i) {
            const auto& page=pages_[i];
            if(page.textured&&page.textured!=textures[i])released->addChild(page.textured);
            else if(page.draw&&page.draw!=requested[i])released->addChild(page.draw);
        }
        if(!released->children.empty())retire(released);
    }
    node_->children.clear();
    stats_.resident = stats_.residentBytes = 0;
    stats_.textureBytes=lighting_->fallbackTextureBytes()+used;
    for (size_t index = 0; index < pages_.size(); ++index) {
        auto& page = pages_[index];
        if (!page.draw && requested[index]) ++stats_.loads;
        if (page.draw && !requested[index]) ++stats_.evictions;
        if(!page.textured&&textures[index])++stats_.textureLoads;
        if(page.textured&&!textures[index])++stats_.textureEvictions;
        page.textured=std::move(textures[index]);
        page.textureBytes=textureBytes[index];
        page.draw = std::move(requested[index]);
        if (!page.draw) continue;
        node_->addChild(page.textured?vsg::ref_ptr<vsg::Node>(page.textured):vsg::ref_ptr<vsg::Node>(page.draw));
        ++stats_.resident;
        stats_.residentBytes += bytes(*page.draw);
    }
    return true;
}

}
