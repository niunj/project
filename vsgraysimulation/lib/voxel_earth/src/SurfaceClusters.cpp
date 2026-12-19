#include <vsgraysim/earth/VoxelSceneDisplay.h>
#include <vsgraysim/earth/SurfaceClusters.h>
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/render/VoxelOpaqueDraw.h>
#include "EarthShader.h"

#include <meshoptimizer.h>
#include <vsg/all.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>

namespace vsgraysim::earth {
namespace {
constexpr uint32_t terrainClusterTriangles=4096;
constexpr uint32_t modelClusterTriangles=1024;
constexpr uint32_t pageClusterTriangles=512;
constexpr uint32_t clustersPerGroup=4;
constexpr size_t terrainPagesPerBatch=8;

struct ClusterParameters {
    vsg::vec4 sphere;
    vsg::uivec4 ranges;
    vsg::uivec4 distant;
    vsg::vec4 errors;
};
struct ClusterView {
    vsg::vec4 planes[6]{};
    vsg::vec4 eyeAndScale{};
    vsg::vec4 forwardAndError{};
};
static_assert(sizeof(ClusterParameters)==64&&sizeof(ClusterView)==128);

struct Geometry {
    vsg::ref_ptr<vsg::BufferInfo> indices,clusters,parents;
    uint32_t clusterCount=0,parentCount=0;
    uint64_t triangles=0,lowerTriangles=0;
};

std::shared_ptr<Geometry> partition(const vsg::VertexIndexDraw& source,bool terrain,bool page) {
    if(source.firstIndex||source.vertexOffset||source.firstInstance||source.instanceCount!=1||source.arrays.empty()||!source.indices)return {};
    const auto vertices=source.arrays.front()->data.cast<vsg::vec3Array>();
    const auto indices=source.indices->data.cast<vsg::uintArray>();
    if(!vertices||!indices||vertices->empty()||source.indexCount!=indices->size()||indices->size()%3||
       indices->size()/3<(page?1u:modelClusterTriangles))return {};
    const auto verticesCount=vertices->size();
    if(std::any_of(indices->begin(),indices->end(),[&](uint32_t i){return i>=verticesCount;}))return {};
    const auto* positions=vertices->data()->data();
    const size_t clusterIndices=(page?pageClusterTriangles:terrain?terrainClusterTriangles:modelClusterTriangles)*3;
    // The motion and shadow passes use the exact page geometry.
    const bool simplify=terrain&&!page;
    std::vector<uint32_t> sorted(indices->size());
    meshopt_spatialSortTriangles(sorted.data(),indices->data(),indices->size(),positions,verticesCount,sizeof(vsg::vec3));
    std::vector<uint32_t> packed=sorted;
    if(simplify)packed.reserve(sorted.size()*3/2);
    std::vector<ClusterParameters> metadata;
    auto output=std::make_shared<Geometry>();
    std::vector<uint32_t> simplified(simplify?clusterIndices:0);
    for(size_t start=0;start<sorted.size();start+=clusterIndices) {
        const auto count=std::min(sorted.size()-start,clusterIndices);
        const auto* begin=sorted.data()+start;
        auto lo=(*vertices)[*begin],hi=lo;
        for(size_t i=0;i<count;++i)for(int axis=0;axis<3;++axis) {
            const auto& p=(*vertices)[begin[i]];
            lo[axis]=std::min(lo[axis],p[axis]);hi[axis]=std::max(hi[axis],p[axis]);
        }
        const auto center=(lo+hi)*.5f;
        const float radius=vsg::length(hi-lo)*.5f+0.002f;
        ClusterParameters cluster{vsg::vec4(center,radius),
            vsg::uivec4(uint32_t(start),uint32_t(count),0,0),{},{}};
        // Untouched mesh-asset triangles retain their per-patch material atlas.
        // Continuous terrain UVs allow collapses with locked cluster borders.
        if(simplify&&count>=192) {
            const auto level=[&](size_t target,float limit,size_t previous,uint32_t& first,uint32_t& length,float& error) {
                const auto remaining=meshopt_simplify(simplified.data(),begin,count,positions,verticesCount,sizeof(vsg::vec3),
                    target,limit,meshopt_SimplifyLockBorder|meshopt_SimplifySparse|meshopt_SimplifyErrorAbsolute,&error);
                if(remaining==0||remaining*6>=previous*5||!std::isfinite(error))return;
                first=uint32_t(packed.size());length=uint32_t(remaining);
                error=std::max(error,.002f);
                packed.insert(packed.end(),simplified.begin(),simplified.begin()+remaining);
            };
            level((count/6)*3,std::max(.025f,radius*.012f),count,
                cluster.ranges.z,cluster.ranges.w,cluster.errors.x);
            level((count/24)*3,std::max(.05f,radius*.05f),cluster.ranges.w?cluster.ranges.w:count,
                cluster.distant.x,cluster.distant.y,cluster.errors.y);
            cluster.errors.y=std::max(cluster.errors.x,cluster.errors.y);
        }
        output->lowerTriangles+=(cluster.distant.y?cluster.distant.y:cluster.ranges.w?cluster.ranges.w:cluster.ranges.y)/3;
        metadata.push_back(cluster);
    }
    auto packedIndices=vsg::uintArray::create(packed.size());
    std::copy(packed.begin(),packed.end(),packedIndices->begin());
    auto bounds=vsg::ubyteArray::create(metadata.size()*sizeof(ClusterParameters));
    std::memcpy(bounds->dataPointer(),metadata.data(),bounds->dataSize());
    std::vector<ClusterParameters> parents;
    for (size_t first=0;first<metadata.size();first+=clustersPerGroup) {
        const size_t end=std::min(first+clustersPerGroup,metadata.size());
        const auto centre=(vsg::vec3(metadata[first].sphere.xyz)+
                           vsg::vec3(metadata[end-1].sphere.xyz))*.5f;
        float radius=0.f;
        for(size_t i=first;i<end;++i)
            radius=std::max(radius,vsg::length(vsg::vec3(metadata[i].sphere.xyz)-centre)+metadata[i].sphere.w);
        parents.push_back({vsg::vec4(centre,radius+.002f),
                           vsg::uivec4(uint32_t(first),uint32_t(end-first),0,0),{},{}});
    }
    auto branches=vsg::ubyteArray::create(parents.size()*sizeof(ClusterParameters));
    std::memcpy(branches->dataPointer(),parents.data(),branches->dataSize());
    output->indices=vsg::BufferInfo::create(packedIndices);
    output->clusters=vsg::BufferInfo::create(bounds);
    output->parents=vsg::BufferInfo::create(branches);
    output->clusterCount=uint32_t(metadata.size());
    output->parentCount=uint32_t(parents.size());
    output->triangles=indices->size()/3;
    return output;
}

class IndirectSurfaceDraw : public vsg::Inherit<vsg::VertexIndexDraw,IndirectSurfaceDraw>,
                            public render::OpaqueIndexedSource {
public:
    IndirectSurfaceDraw(vsg::ref_ptr<vsg::VertexIndexDraw> source,vsg::ref_ptr<vsg::Buffer> indices,
                        vsg::ref_ptr<vsg::Buffer> commands,uint32_t viewId)
        :Inherit(*source),source_(std::move(source)),selectedIndices_(std::move(indices)),indirect_(std::move(commands)),viewId_(viewId) {}
    void compile(vsg::Context& context) override {
        // Retain the source geometry for other render views and share its vertex buffers.
        source_->compile(context);
        vsg::assignVulkanArrayData(context.deviceID,arrays,_vulkanData[context.deviceID]);
    }
    void record(vsg::CommandBuffer& commandBuffer) const override {
        if(commandBuffer.viewID!=viewId_) {
            source_->record(commandBuffer);
            return;
        }
        const auto& vkd=_vulkanData[commandBuffer.deviceID];
        VkCommandBuffer cb=commandBuffer;
        vkCmdBindVertexBuffers(cb,firstBinding,uint32_t(vkd.vkBuffers.size()),vkd.vkBuffers.data(),vkd.offsets.data());
        vkCmdBindIndexBuffer(cb,selectedIndices_->vk(commandBuffer.deviceID),0,VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexedIndirect(cb,indirect_->vk(commandBuffer.deviceID),0,1,sizeof(VkDrawIndexedIndirectCommand));
    }
    bool opaqueGeometry(uint32_t deviceId,const vsg::dmat4&,
                        std::vector<render::OpaqueIndexedDraw>& output) const override {
        render::OpaqueIndexedDraw geometry;
        if(!render::compiledVertexBindings(geometry,*this,deviceId))return false;
        geometry.indices=render::compiledBuffer(selectedIndices_.get(),deviceId);
        geometry.indirect=render::compiledBuffer(indirect_.get(),deviceId);
        if(!geometry.indices||!geometry.indirect)return false;
        output.push_back(geometry);
        return true;
    }
    bool shadowGeometry(uint32_t deviceId,const vsg::dmat4&,
                        std::vector<render::OpaqueIndexedDraw>& output) const override {
        render::OpaqueIndexedDraw draw;
        if(!render::compiledIndexedDraw(draw,*source_,deviceId))return false;
        output.push_back(draw);
        return true;
    }

private:
    vsg::ref_ptr<vsg::VertexIndexDraw> source_;
    vsg::ref_ptr<vsg::Buffer> selectedIndices_,indirect_;
    uint32_t viewId_;
};

class ResetIndexedDraw : public vsg::Inherit<vsg::Command,ResetIndexedDraw> {
public:
    explicit ResetIndexedDraw(vsg::ref_ptr<vsg::Buffer> commands):indirect_(std::move(commands)) {}
    void record(vsg::CommandBuffer& commandBuffer) const override {
        const VkDrawIndexedIndirectCommand draw{0,1,0,0,0};
        vkCmdUpdateBuffer(commandBuffer,indirect_->vk(commandBuffer.deviceID),0,sizeof(draw),&draw);
    }
private:
    vsg::ref_ptr<vsg::Buffer> indirect_;
};

class UploadTerrainBatch;
struct TerrainArena;

struct TerrainLod {
    vsg::ref_ptr<vsg::VertexIndexDraw> source,draw;
    vsg::ref_ptr<vsg::Switch> shadow;
    vsg::dbox bounds;
    double error=0.;
};

struct Batch {
    vsg::ref_ptr<vsg::VertexIndexDraw> source,draw;
    vsg::ref_ptr<vsg::Group> terrainDraw;
    std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>> pages;
    vsg::ref_ptr<vsg::StateGroup> material, mounted;
    EarthSurfaceSnapshotPtr asset;
    uint64_t geometryRevision=0;
    bool terrain=false;
    vsg::ref_ptr<vsg::Value<ClusterView>> view;
    vsg::ref_ptr<vsg::Commands> compute;
    vsg::ref_ptr<vsg::Switch> resetSwitch, computeSwitch;
    vsg::ref_ptr<vsg::Buffer> indirect;
    std::shared_ptr<Geometry> geometry;
    std::optional<uint64_t> selectionFrame;
    uint64_t allocatedBytes=0, uploadBytes=0;
    vsg::ref_ptr<UploadTerrainBatch> upload;
    std::shared_ptr<TerrainArena> arena;
    size_t uploadedPages=0,reusedPages=0;
    std::vector<TerrainLod> lod;
    uint32_t coarseMask=0;
};

struct TerrainBudget {
    std::mutex mutex;
    uint64_t live=0, peak=0;
};

std::shared_ptr<TerrainBudget> terrainBudget(vsg::Device& device,uint32_t viewId) {
    static std::mutex mutex;
    static std::map<std::pair<vsg::Device*,uint32_t>,std::weak_ptr<TerrainBudget>> budgets;
    std::lock_guard<std::mutex> lock(mutex);
    for(auto it=budgets.begin();it!=budgets.end();)
        if(it->second.expired())it=budgets.erase(it);
        else ++it;
    auto& slot=budgets[{&device,viewId}];
    if(auto existing=slot.lock())return existing;
    auto budget=std::make_shared<TerrainBudget>();
    slot=budget;
    return budget;
}

struct TerrainReservation {
    TerrainReservation(std::shared_ptr<TerrainBudget> budget,uint64_t bytes)
        :budget(std::move(budget)),bytes(bytes) {}
    ~TerrainReservation() {
        std::lock_guard<std::mutex> lock(budget->mutex);
        budget->live-=bytes;
    }
    std::shared_ptr<TerrainBudget> budget;
    uint64_t bytes;
};

class TerrainBatchBuffer : public vsg::Inherit<vsg::Buffer,TerrainBatchBuffer> {
public:
    TerrainBatchBuffer(VkDeviceSize size,VkBufferUsageFlags usage) : Inherit(size,usage,VK_SHARING_MODE_EXCLUSIVE) {}
    std::shared_ptr<TerrainReservation> reservation;
};

struct TerrainPageRange {
    uint32_t firstVertex=0, firstIndex=0, firstParent=0;
    uint32_t vertexCapacity=0, indexCapacity=0, parentCapacity=0;
    uint32_t coarseIndices=0, coarseParents=0;
};

struct TerrainArena {
    vsg::ref_ptr<TerrainBatchBuffer> storage,indirect;
    std::vector<TerrainPageRange> ranges;
    // The graphics queue updates these fixed ranges in submission order.
    std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>> recordedPages;
    std::array<VkDeviceSize,7> offsets{};
    VkDeviceSize allocatedBytes=0;
    uint32_t indexCapacity=0, selectedIndexCapacity=0, parentCapacity=0;
    bool terrainLod=false;
};

struct TerrainPatch {
    VkDeviceSize offset;
    vsg::ref_ptr<vsg::Data> data;
};

class UploadTerrainBatch : public vsg::Inherit<vsg::Command,UploadTerrainBatch> {
public:
    UploadTerrainBatch(std::shared_ptr<TerrainArena> arena,
        std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>> pages,std::vector<TerrainPatch> patches)
        :arena_(std::move(arena)),pages_(std::move(pages)),patches_(std::move(patches)) {}

    void record(vsg::CommandBuffer& commandBuffer) const override {
        if(patches_.empty())return;
        const auto storage=arena_->storage->vk(commandBuffer.deviceID);
        for(const auto& patch:patches_) {
            const auto size=patch.data->dataSize();
            const auto* data=static_cast<const uint8_t*>(patch.data->dataPointer());
            constexpr VkDeviceSize chunkSize=65536; // vkCmdUpdateBuffer limit
            for(VkDeviceSize offset=0;offset<size;offset+=chunkSize)
                vkCmdUpdateBuffer(commandBuffer,storage,patch.offset+offset,
                    std::min<VkDeviceSize>(chunkSize,size-offset),data+offset);
        }
        arena_->recordedPages=std::move(pages_);
        // Vulkan has copied the source bytes into this frame's command buffer.
        patches_.clear();
    }
private:
    std::shared_ptr<TerrainArena> arena_;
    mutable std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>> pages_;
    mutable std::vector<TerrainPatch> patches_;
};

class DrawTerrainBatch : public vsg::Inherit<vsg::Command,DrawTerrainBatch> {
public:
    DrawTerrainBatch(vsg::ref_ptr<vsg::Buffer> storage,vsg::ref_ptr<vsg::Buffer> commands,
        std::array<VkDeviceSize,3> vertices,VkDeviceSize indices)
        :storage_(std::move(storage)),commands_(std::move(commands)),vertices_(vertices),indices_(indices) {}
    void record(vsg::CommandBuffer& commandBuffer) const override {
        const auto buffer=storage_->vk(commandBuffer.deviceID);
        const VkBuffer buffers[]={buffer,buffer,buffer};
        vkCmdBindVertexBuffers(commandBuffer,0,3,buffers,vertices_.data());
        vkCmdBindIndexBuffer(commandBuffer,buffer,indices_,VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexedIndirect(commandBuffer,commands_->vk(commandBuffer.deviceID),0,1,sizeof(VkDrawIndexedIndirectCommand));
    }
    bool opaqueGeometry(uint32_t deviceId,std::vector<render::OpaqueIndexedDraw>& output) const {
        const auto storage=render::compiledBuffer(storage_.get(),deviceId);
        const auto indirect=render::compiledBuffer(commands_.get(),deviceId);
        if(!storage||!indirect)return false;
        render::OpaqueIndexedDraw geometry;
        geometry.vertexBindings=uint32_t(vertices_.size());
        std::fill_n(geometry.vertices.begin(),geometry.vertexBindings,storage);
        std::copy(vertices_.begin(),vertices_.end(),geometry.offsets.begin());
        geometry.indices=storage;
        geometry.indexOffset=indices_;
        geometry.indirect=indirect;
        output.push_back(geometry);
        return true;
    }
private:
    vsg::ref_ptr<vsg::Buffer> storage_,commands_;
    std::array<VkDeviceSize,3> vertices_;
    VkDeviceSize indices_;
};

class TerrainBatchDraw : public vsg::Inherit<vsg::Group,TerrainBatchDraw>,
                         public render::OpaqueIndexedSource {
public:
    TerrainBatchDraw(uint32_t viewId,vsg::ref_ptr<DrawTerrainBatch> draw):viewId_(viewId),draw_(std::move(draw)) {}
    using vsg::Group::traverse;
    void traverse(vsg::RecordTraversal& traversal) const override {
        if(traversal.getCommandBuffer()->viewID==viewId_)draw_->accept(traversal);
        else vsg::Group::traverse(traversal);
    }
    bool opaqueGeometry(uint32_t deviceId,const vsg::dmat4&,
                        std::vector<render::OpaqueIndexedDraw>& output) const override {
        return draw_->opaqueGeometry(deviceId,output);
    }
    bool shadowGeometry(uint32_t deviceId,const vsg::dmat4& matrix,
                        std::vector<render::OpaqueIndexedDraw>& output) const override {
        for(const auto& child:children) {
            const auto* mesh=child.get();
            if(auto select=child.cast<vsg::Switch>()) {
                mesh=nullptr;
                for(const auto& option:select->children)if(option.mask&1u) {mesh=option.node.get();break;}
                if(!mesh)continue;
            }
            if(const auto* source=dynamic_cast<const render::OpaqueIndexedSource*>(mesh)) {
                if(!source->shadowGeometry(deviceId,matrix,output))return false;
            } else if(typeid(*mesh)==typeid(vsg::VertexIndexDraw)) {
                render::OpaqueIndexedDraw range;
                if(!render::compiledIndexedDraw(range,static_cast<const vsg::VertexIndexDraw&>(*mesh),deviceId))return false;
                output.push_back(range);
            } else return false;
        }
        return true;
    }
private:
    uint32_t viewId_;
    vsg::ref_ptr<DrawTerrainBatch> draw_;
};

// The shadow and motion passes use the same immutable coarse index variant
// as the main view. Its vertex data stays in the shared, budgeted arena.
class TerrainLodDraw : public vsg::Inherit<vsg::VertexIndexDraw,TerrainLodDraw>,
                       public render::OpaqueIndexedSource {
public:
    TerrainLodDraw(const vsg::VertexIndexDraw& source,std::shared_ptr<TerrainArena> arena,
        VkDeviceSize offset,uint32_t deviceId):Inherit(source),arena_(std::move(arena)),offset_(offset) {
        assignIndices(source.indices->data);
        indices->syncModifiedCounts(deviceId);
    }
    void compile(vsg::Context&) override {}
    void record(vsg::CommandBuffer& commandBuffer) const override {
        const auto buffer=arena_->storage->vk(commandBuffer.deviceID);
        const VkBuffer buffers[]={buffer,buffer,buffer};
        vkCmdBindVertexBuffers(commandBuffer,0,3,buffers,arena_->offsets.data());
        vkCmdBindIndexBuffer(commandBuffer,buffer,offset_,VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(commandBuffer,indexCount,1,0,0,0);
    }
    bool opaqueGeometry(uint32_t deviceId,const vsg::dmat4& matrix,
                        std::vector<render::OpaqueIndexedDraw>& output) const override {
        return shadowGeometry(deviceId,matrix,output);
    }
    bool shadowGeometry(uint32_t deviceId,const vsg::dmat4&,
                        std::vector<render::OpaqueIndexedDraw>& output) const override {
        const auto buffer=render::compiledBuffer(arena_->storage.get(),deviceId);
        if(!buffer)return false;
        render::OpaqueIndexedDraw geometry;
        geometry.vertexBindings=3;
        std::fill_n(geometry.vertices.begin(),3,buffer);
        std::copy_n(arena_->offsets.begin(),3,geometry.offsets.begin());
        geometry.indices=buffer;
        geometry.indexOffset=offset_;
        geometry.range={indexCount,1,0,0,0};
        output.push_back(geometry);
        return true;
    }
private:
    std::shared_ptr<TerrainArena> arena_;
    VkDeviceSize offset_;
};

std::vector<uint64_t> terrainBoundaryEdges(const uint32_t* indices,size_t count) {
    std::vector<uint64_t> edges;
    edges.reserve(count);
    for(size_t i=0;i<count;i+=3)
        for(size_t j=0;j<3;++j) {
            const auto a=indices[i+j],b=indices[i+(j+1)%3];
            edges.push_back((uint64_t(std::min(a,b))<<32)|std::max(a,b));
        }
    std::sort(edges.begin(),edges.end());
    size_t write=0;
    for(size_t i=0;i<edges.size();) {
        size_t next=i+1;
        while(next<edges.size()&&edges[next]==edges[i])++next;
        if(next==i+1)edges[write++]=edges[i];
        i=next;
    }
    edges.resize(write);
    return edges;
}

TerrainLod makeTerrainLod(const vsg::VertexIndexDraw& page) {
    const auto positions=page.arrays[0]->data.cast<vsg::vec3Array>();
    const auto indices=page.indices->data.cast<vsg::uintArray>();
    TerrainLod lod;
    if(!positions||!indices||indices->size()<3*256||indices->size()%3)return lod;
    if(std::any_of(indices->begin(),indices->end(),[&](uint32_t index){return index>=positions->size();}))return lod;
    const auto boundary=terrainBoundaryEdges(indices->data(),indices->size());
    std::vector<uint8_t> locks(positions->size());
    // Explicitly lock index boundaries as well as the simplifier's welded
    // borders to preserve page seams and duplicated material boundaries.
    for(auto edge:boundary) {
        locks[edge>>32]=meshopt_SimplifyVertex_Lock;
        locks[uint32_t(edge)]=meshopt_SimplifyVertex_Lock;
    }
    std::vector<uint32_t> simplified(indices->size());
    float error=0.f;
    const auto count=meshopt_simplifyWithAttributes(simplified.data(),indices->data(),indices->size(),positions->data()->data(),
        positions->size(),sizeof(vsg::vec3),nullptr,0,nullptr,0,locks.data(),3*(indices->size()/8),3.f,
        meshopt_SimplifyLockBorder|meshopt_SimplifyErrorAbsolute,&error);
    if(!count||count*8>indices->size()*5||!std::isfinite(error)||
       terrainBoundaryEdges(simplified.data(),count)!=boundary)return lod;
    auto coarse=vsg::uintArray::create(count);
    std::copy_n(simplified.data(),count,coarse->data());
    lod.source=vsg::VertexIndexDraw::create(page);
    lod.source->assignIndices(coarse);
    lod.source->indexCount=uint32_t(count);
    lod.error=std::max(double(error),.025);
    for(const auto& p:*positions)lod.bounds.add(vsg::dvec3(p));
    return lod;
}

uint32_t capacityWithHeadroom(uint32_t count,uint32_t minimum) {
    return count+std::max(minimum,(count+31)/32);
}

std::shared_ptr<TerrainArena> allocateTerrainArena(vsg::Device& device,
    const std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>>& pages,
    const std::shared_ptr<TerrainBudget>& budget,uint64_t limit,bool terrainLod) {
    auto arena=std::make_shared<TerrainArena>();
    arena->terrainLod=terrainLod;
    arena->ranges.resize(pages.size());
    arena->recordedPages.resize(pages.size());
    uint32_t vertices=0;
    constexpr uint32_t indicesPerParent=3*pageClusterTriangles*clustersPerGroup;
    for(size_t i=0;i<pages.size();++i) {
        auto& range=arena->ranges[i];
        range.firstVertex=vertices;
        range.firstIndex=arena->indexCapacity;
        range.firstParent=arena->parentCapacity;
        if(!pages[i])continue;
        range.vertexCapacity=capacityWithHeadroom(uint32_t(pages[i]->arrays[0]->data->valueCount()),16);
        range.indexCapacity=3*capacityWithHeadroom(pages[i]->indexCount/3,16);
        arena->selectedIndexCapacity+=range.indexCapacity;
        range.parentCapacity=(range.indexCapacity+indicesPerParent-1)/indicesPerParent;
        if(terrainLod) {
            range.coarseIndices=3*((range.indexCapacity/3*5+7)/8);
            range.coarseParents=(range.coarseIndices+indicesPerParent-1)/indicesPerParent;
            range.indexCapacity+=range.coarseIndices;
            range.parentCapacity+=range.coarseParents;
        }
        vertices+=range.vertexCapacity;
        arena->indexCapacity+=range.indexCapacity;
        arena->parentCapacity+=range.parentCapacity;
    }
    const auto& limits=device.getPhysicalDevice()->getProperties().limits;
    const auto alignment=limits.minStorageBufferOffsetAlignment;
    const auto clusters=arena->parentCapacity*clustersPerGroup;
    const auto indexBytes=VkDeviceSize(arena->indexCapacity)*sizeof(uint32_t);
    const std::array<VkDeviceSize,7> sizes={VkDeviceSize(vertices)*sizeof(vsg::vec3),
        VkDeviceSize(vertices)*sizeof(vsg::vec3),VkDeviceSize(vertices)*sizeof(vsg::vec2),
        VkDeviceSize(clusters)*sizeof(ClusterParameters),indexBytes,
        VkDeviceSize(arena->parentCapacity)*sizeof(ClusterParameters),VkDeviceSize(arena->selectedIndexCapacity)*sizeof(uint32_t)};
    VkDeviceSize storageBytes=0;
    const auto indirectBytes=(VkDeviceSize(clusters)+1)*sizeof(VkDrawIndexedIndirectCommand);
    if(!clusters||arena->parentCapacity>limits.maxComputeWorkGroupCount[0]||
       indirectBytes>limits.maxStorageBufferRange)return {};
    for(size_t i=0;i<sizes.size();++i) {
        if(i>=3&&sizes[i]>limits.maxStorageBufferRange)return {};
        arena->offsets[i]=storageBytes;
        storageBytes=(storageBytes+sizes[i]+alignment-1)/alignment*alignment;
    }
    auto storage=TerrainBatchBuffer::create(storageBytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT|
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    auto indirect=TerrainBatchBuffer::create(indirectBytes,VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT|
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    storage->compile(&device);
    indirect->compile(&device);
    const auto storageReq=storage->getMemoryRequirements(device.deviceID);
    const auto indirectReq=indirect->getMemoryRequirements(device.deviceID);
    const auto bytes=storageReq.size+indirectReq.size;
    {
        std::lock_guard<std::mutex> lock(budget->mutex);
        if(bytes>limit||budget->live>limit-bytes)return {};
        auto reservation=std::make_shared<TerrainReservation>(budget,bytes);
        storage->reservation=reservation;
        indirect->reservation=std::move(reservation);
        budget->live+=bytes;
        budget->peak=std::max(budget->peak,budget->live);
    }
    for(const auto& resource:{std::pair{storage,storageReq},std::pair{indirect,indirectReq}}) {
        auto memory=vsg::DeviceMemory::create(&device,resource.second,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if(resource.first->bind(memory,0)!=VK_SUCCESS)return {};
    }
    arena->storage=storage;
    arena->indirect=indirect;
    arena->allocatedBytes=bytes;
    return arena;
}

bool validTerrainPage(const vsg::VertexIndexDraw& page) {
    if(page.firstBinding||page.arrays.size()!=3||!page.indices)return false;
    const auto p=page.arrays[0]->data.cast<vsg::vec3Array>();
    const auto n=page.arrays[1]->data.cast<vsg::vec3Array>();
    const auto uv=page.arrays[2]->data.cast<vsg::vec2Array>();
    return p&&n&&uv&&p->size()==n->size()&&p->size()==uv->size();
}

bool fitsTerrainArena(const TerrainArena& arena,const std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>>& pages) {
    if(arena.ranges.size()!=pages.size())return false;
    for(size_t i=0;i<pages.size();++i) {
        if(!pages[i])continue;
        const auto& range=arena.ranges[i];
        if(pages[i]->arrays[0]->data->valueCount()>range.vertexCapacity||
           pages[i]->indexCount>range.indexCapacity-range.coarseIndices)return false;
    }
    return true;
}

bool appendTerrainPatches(const TerrainArena& arena,size_t pageIndex,const vsg::VertexIndexDraw* page,const TerrainLod& lod,
    std::vector<TerrainPatch>& patches) {
    const auto& range=arena.ranges[pageIndex];
    if(!range.parentCapacity)return !page;
    const auto firstCluster=range.firstParent*clustersPerGroup;
    const auto clusterBytes=range.parentCapacity*clustersPerGroup*sizeof(ClusterParameters);
    const auto parentBytes=range.parentCapacity*sizeof(ClusterParameters);
    std::vector<ClusterParameters> clusters(range.parentCapacity*clustersPerGroup);
    std::vector<ClusterParameters> parents(range.parentCapacity);
    const auto appendIndices=[&](const vsg::VertexIndexDraw& draw,bool coarse) {
        const auto geometry=partition(draw,true,true);
        if(!geometry)return false;
        const uint32_t parentOffset=coarse?range.parentCapacity-range.coarseParents:0;
        const uint32_t clusterOffset=parentOffset*clustersPerGroup;
        const uint32_t firstIndex=range.firstIndex+(coarse?range.indexCapacity-range.coarseIndices:0);
        std::memcpy(clusters.data()+clusterOffset,geometry->clusters->data->dataPointer(),geometry->clusters->data->dataSize());
        std::memcpy(parents.data()+parentOffset,geometry->parents->data->dataPointer(),geometry->parents->data->dataSize());
        for(uint32_t i=0;i<geometry->clusterCount;++i) {
            auto& cluster=clusters[clusterOffset+i];
            cluster.ranges.x+=firstIndex;
            if(lod.draw) {
                cluster.errors.z=coarse?2.f:1.f;
                cluster.errors.w=float(1u<<pageIndex);
            }
        }
        const auto local=geometry->indices->data.cast<vsg::uintArray>();
        auto elements=vsg::uintArray::create(local->size());
        std::transform(local->begin(),local->end(),elements->data(),[&](uint32_t index){return range.firstVertex+index;});
        patches.push_back({arena.offsets[4]+firstIndex*sizeof(uint32_t),elements});
        return true;
    };
    if(page) {
        if(!appendIndices(*page,false)||(lod.draw&&!appendIndices(*lod.source,true)))return false;
        patches.push_back({arena.offsets[0]+range.firstVertex*sizeof(vsg::vec3),page->arrays[0]->data});
        patches.push_back({arena.offsets[1]+range.firstVertex*sizeof(vsg::vec3),page->arrays[1]->data});
        patches.push_back({arena.offsets[2]+range.firstVertex*sizeof(vsg::vec2),page->arrays[2]->data});
    }
    // All slots emit a diagnostic command. Unused cluster records have zero indices.
    for(size_t i=0;i<parents.size();++i)
        parents[i].ranges=vsg::uivec4(firstCluster+uint32_t(i)*clustersPerGroup,clustersPerGroup,0,0);
    auto clusterData=vsg::ubyteArray::create(clusterBytes);
    auto parentData=vsg::ubyteArray::create(parentBytes);
    std::memcpy(clusterData->dataPointer(),clusters.data(),clusterBytes);
    std::memcpy(parentData->dataPointer(),parents.data(),parentBytes);
    patches.push_back({arena.offsets[3]+firstCluster*sizeof(ClusterParameters),clusterData});
    patches.push_back({arena.offsets[5]+range.firstParent*sizeof(ClusterParameters),parentData});
    return true;
}

Batch makeBatch(vsg::Device& device,vsg::ComputePipeline& pipeline,
                vsg::ref_ptr<vsg::VertexIndexDraw> source,std::shared_ptr<Geometry> geometry,uint32_t viewId) {
    Batch batch;
    batch.source=std::move(source);batch.geometry=std::move(geometry);
    const auto count=batch.geometry->clusterCount;
    const auto bytes=(VkDeviceSize(count)+1)*sizeof(VkDrawIndexedIndirectCommand);
    batch.indirect=vsg::createBufferAndMemory(&device,bytes,VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT|
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_SHARING_MODE_EXCLUSIVE,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    const auto selectedBytes=batch.geometry->triangles*3*sizeof(uint32_t);
    auto selectedIndices=vsg::createBufferAndMemory(&device,selectedBytes,VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_SHARING_MODE_EXCLUSIVE,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!batch.indirect || !selectedIndices) throw std::runtime_error("cannot allocate clustered draw buffers");
    batch.draw=IndirectSurfaceDraw::create(batch.source,selectedIndices,batch.indirect,viewId);
    batch.view=vsg::Value<ClusterView>::create(ClusterView{});
    const auto& layout=pipeline.layout;
    auto set=vsg::DescriptorSet::create(layout->setLayouts.front(),vsg::Descriptors{
        vsg::DescriptorBuffer::create(vsg::BufferInfoList{batch.geometry->clusters},0,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorBuffer::create(vsg::BufferInfoList{vsg::BufferInfo::create(batch.indirect,0,bytes)},1,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorBuffer::create(vsg::BufferInfoList{batch.geometry->indices},2,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorBuffer::create(vsg::BufferInfoList{vsg::BufferInfo::create(selectedIndices,0,selectedBytes)},3,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorBuffer::create(vsg::BufferInfoList{batch.geometry->parents},4,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)});
    batch.compute=vsg::Commands::create();
    batch.compute->addChild(vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,set));
    batch.compute->addChild(vsg::PushConstants::create(VK_SHADER_STAGE_COMPUTE_BIT,0,batch.view));
    batch.compute->addChild(vsg::Dispatch::create(batch.geometry->parentCount,1,1));
    return batch;
}

std::optional<Batch> makeTerrainBatch(vsg::Device& device,vsg::ComputePipeline& pipeline,
    const std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>>& pages,uint32_t viewId,
    const std::shared_ptr<TerrainBudget>& budget,uint64_t limit,uint64_t remaining,const Batch* old,bool terrainLod) {
    for(const auto& page:pages)
        if(page&&!validTerrainPage(*page))return {};
    auto arena=old?old->arena:nullptr;
    if(!arena||arena->terrainLod!=terrainLod||arena->allocatedBytes>remaining||!fitsTerrainArena(*arena,pages))
        arena=allocateTerrainArena(device,pages,budget,limit,terrainLod);
    if(!arena)return {};
    const bool reuse=old&&arena==old->arena;
    std::vector<TerrainPatch> patches;
    Batch batch;
    batch.pages=pages;
    batch.lod.resize(pages.size());
    if(reuse)batch.coarseMask=old->coarseMask;
    batch.arena=arena;
    batch.geometry=std::make_shared<Geometry>();
    batch.geometry->clusterCount=arena->parentCapacity*clustersPerGroup;
    batch.geometry->parentCount=arena->parentCapacity;
    for(size_t i=0;i<pages.size();++i) {
        const auto& page=pages[i];
        if(page)batch.geometry->triangles+=page->indexCount/3;
        auto& lod=batch.lod[i];
        if(terrainLod&&page) {
            if(reuse&&old->pages[i]==page)lod=old->lod[i];
            else {
                batch.coarseMask &= ~(1u<<i);
                lod=makeTerrainLod(*page);
                const auto& range=arena->ranges[i];
                if(lod.source&&lod.source->indexCount<=range.coarseIndices) {
                    const auto offset=arena->offsets[4]+(range.firstIndex+range.indexCapacity-range.coarseIndices)*sizeof(uint32_t);
                    lod.draw=TerrainLodDraw::create(*lod.source,arena,offset,device.deviceID);
                    lod.shadow=vsg::Switch::create();
                    lod.shadow->addChild(true,page);
                    lod.shadow->addChild(false,lod.draw);
                }
            }
        }
        // A previously accepted frame may still be waiting to record. Include any
        // range that differs from either its desired content or the queued content.
        if(reuse&&arena->recordedPages[i]==page&&old->pages[i]==page) {
            if(page)++batch.reusedPages;
            continue;
        }
        if(!appendTerrainPatches(*arena,i,page.get(),lod,patches))return {};
        if(arena->ranges[i].parentCapacity)++batch.uploadedPages;
    }
    batch.geometry->lowerTriangles=batch.geometry->triangles;
    for(const auto& patch:patches)batch.uploadBytes+=patch.data->dataSize();
    batch.indirect=arena->indirect;
    batch.allocatedBytes=arena->allocatedBytes;
    batch.view=vsg::Value<ClusterView>::create(ClusterView{});
    const auto& layout=pipeline.layout;
    const auto indexBytes=VkDeviceSize(arena->indexCapacity)*sizeof(uint32_t);
    using Buffers=vsg::BufferInfoList;
    const auto view=[&](size_t i,VkDeviceSize bytes) {return vsg::BufferInfo::create(arena->storage,arena->offsets[i],bytes);};
    auto set=vsg::DescriptorSet::create(layout->setLayouts.front(),vsg::Descriptors{
        vsg::DescriptorBuffer::create(Buffers{view(3,batch.geometry->clusterCount*sizeof(ClusterParameters))},0,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorBuffer::create(Buffers{vsg::BufferInfo::create(arena->indirect,0,arena->indirect->size)},1,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorBuffer::create(Buffers{view(4,indexBytes)},2,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorBuffer::create(Buffers{view(6,VkDeviceSize(arena->selectedIndexCapacity)*sizeof(uint32_t))},3,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorBuffer::create(Buffers{view(5,arena->parentCapacity*sizeof(ClusterParameters))},4,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)});
    batch.compute=vsg::Commands::create();
    batch.upload=UploadTerrainBatch::create(arena,pages,std::move(patches));
    batch.compute->addChild(vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,set));
    batch.compute->addChild(vsg::PushConstants::create(VK_SHADER_STAGE_COMPUTE_BIT,0,batch.view));
    batch.compute->addChild(vsg::Dispatch::create(batch.geometry->parentCount,1,1));
    auto draw=DrawTerrainBatch::create(arena->storage,arena->indirect,
        std::array<VkDeviceSize,3>{arena->offsets[0],arena->offsets[1],arena->offsets[2]},arena->offsets[6]);
    batch.terrainDraw=TerrainBatchDraw::create(viewId,draw);
    for(size_t i=0;i<pages.size();++i)
        if(pages[i])batch.terrainDraw->addChild(batch.lod[i].shadow?vsg::ref_ptr<vsg::Node>(batch.lod[i].shadow):
                                                 vsg::ref_ptr<vsg::Node>(pages[i]));
    return batch;
}

}

struct SurfaceClusterDisplay::Impl {
    using Key=std::pair<std::string,size_t>; // Slot zero is a whole-object draw.
    vsg::ref_ptr<vsg::ComputePipeline> pipeline;
    vsg::ref_ptr<vsg::Group> commands=vsg::Group::create();
    vsg::ref_ptr<vsg::Group> newBatches=vsg::Group::create();
    std::map<Key,Batch> batches;
    std::map<Key,vsg::ref_ptr<vsg::Node>> mountedTerrainPages;
    std::shared_ptr<TerrainBudget> budget;
    TerrainBatchStats terrainStats;
    size_t reusedTerrainPages=0;
    bool terrainLod=false;
};

SurfaceClusterDisplay::SurfaceClusterDisplay():impl_(std::make_unique<Impl>()){}
SurfaceClusterDisplay::~SurfaceClusterDisplay()=default;

std::shared_ptr<SurfaceClusterDisplay> SurfaceClusterDisplay::prepare(
    VoxelSceneDisplay& display,const SurfaceClusterDisplay* reuse,vsg::Device& device,uint32_t viewId,
    const TerrainPages& terrainPages,bool mergeTerrain,uint64_t budgetBytes,bool terrainLod) {
    auto output=std::shared_ptr<SurfaceClusterDisplay>(new SurfaceClusterDisplay());
    auto& result=*output->impl_;
    const auto& limits=device.getPhysicalDevice()->getProperties().limits;
    result.terrainStats.budgetBytes=budgetBytes;
    result.terrainLod=mergeTerrain&&terrainLod&&!terrainPages.empty();
    result.budget=terrainBudget(device,viewId);
    if(reuse) {
        result.pipeline=reuse->impl_->pipeline;
    }
    else {
        auto bindings=vsg::DescriptorSetLayout::create(vsg::DescriptorSetLayoutBindings{
            {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}});
        auto layout=vsg::PipelineLayout::create(vsg::DescriptorSetLayouts{bindings},
            vsg::PushConstantRanges{{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(ClusterView)}});
        auto shader=earthShader("surface_cluster_select.comp");
        const auto threads=std::min({256u,limits.maxComputeWorkGroupInvocations,limits.maxComputeWorkGroupSize[0]});
        shader->specializationConstants[0]=vsg::uintValue::create(threads/clustersPerGroup*clustersPerGroup);
        result.pipeline=vsg::ComputePipeline::create(layout,shader);
    }
    auto& commands=*result.commands;
    // Patch stable ranges on the graphics queue only after earlier frames' reads.
    commands.addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,
        vsg::MemoryBarrier::create(VK_ACCESS_INDIRECT_COMMAND_READ_BIT|VK_ACCESS_INDEX_READ_BIT|
            VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT)));
    auto dispatches=vsg::Group::create();
    std::map<std::pair<const void*,bool>,std::shared_ptr<Geometry>> geometryCache;
    if(reuse)
        for(const auto& [id,batch]:reuse->impl_->batches)
            if(batch.asset)geometryCache.try_emplace(std::pair{batch.asset.get(),batch.terrain},batch.geometry);
    std::vector<std::pair<vsg::ref_ptr<vsg::Node>*,vsg::ref_ptr<vsg::StateGroup>>> replacements;
    auto registerBatch=[&](const Impl::Key& key,Batch batch) -> Batch* {
        if(batch.upload)commands.addChild(batch.upload);
        batch.resetSwitch=vsg::Switch::create();
        batch.resetSwitch->addChild(false,ResetIndexedDraw::create(batch.indirect));
        batch.computeSwitch=vsg::Switch::create();
        batch.computeSwitch->addChild(false,batch.compute);
        commands.addChild(batch.resetSwitch);
        dispatches->addChild(batch.computeSwitch);
        return &result.batches.emplace(key,std::move(batch)).first->second;
    };
    auto prepareBatch=[&](const Impl::Key& key,vsg::ref_ptr<vsg::VertexIndexDraw> draw,EarthSurfaceSnapshotPtr asset,
                           uint64_t geometryRevision,bool terrain) -> Batch* {
        const bool page=key.second!=0;
        if(!draw||draw->indexCount/3<(page?pageClusterTriangles:modelClusterTriangles))return nullptr;
        Batch batch;
        if(reuse) {
            auto previous=reuse->impl_->batches.find(key);
            if(previous!=reuse->impl_->batches.end()&&previous->second.geometryRevision==geometryRevision&&
               previous->second.source==draw)batch=previous->second;
        }
        if(page&&batch.geometry)++result.reusedTerrainPages;
        if(!batch.geometry) {
            const void* identity=asset?static_cast<const void*>(asset.get()):draw.get();
            auto [entry,created]=geometryCache.try_emplace(std::pair{identity,terrain});
            if(created)entry->second=partition(*draw,terrain,page);
            const auto& geometry=entry->second;
            if(!geometry||geometry->clusters->data->dataSize()>limits.maxStorageBufferRange||
               geometry->indices->data->dataSize()>limits.maxStorageBufferRange||
               geometry->parents->data->dataSize()>limits.maxStorageBufferRange||
               geometry->parentCount>limits.maxComputeWorkGroupCount[0])return nullptr;
            batch=makeBatch(device,*result.pipeline,draw,geometry,viewId);
            batch.asset=std::move(asset);
            batch.geometryRevision=geometryRevision;
            batch.terrain=terrain;
            result.newBatches->addChild(batch.compute);
        }
        return registerBatch(key,std::move(batch));
    };
    auto mount=[&](const std::string& id,vsg::ref_ptr<vsg::Node>& node,EarthSurfaceSnapshotPtr asset,
                   uint64_t geometryRevision,bool terrain) {
        const auto group=node.cast<vsg::StateGroup>();
        if(!group||group->children.size()!=1)return;
        const auto pages=terrainPages.find(id);
        if(pages!=terrainPages.end()) {
            const auto source=group->children.front().cast<vsg::Group>();
            if(!source)return;
            auto mounted=vsg::Group::create(*source);
            mounted->children.clear();
            bool clustered=false;
            for(size_t i=0;!mergeTerrain&&i<pages->second.size();++i) {
                const auto& draw=pages->second[i];
                if(!draw)continue;
                auto* batch=prepareBatch({id,i+1},draw,{},0,true);
                if(batch) {
                    clustered=true;
                    result.mountedTerrainPages.emplace(Impl::Key{id,i+1},batch->draw);
                }
                mounted->addChild(batch?batch->draw:draw);
            }
            for(size_t first=0;mergeTerrain&&first<pages->second.size();first+=terrainPagesPerBatch) {
                const auto last=std::min(first+terrainPagesPerBatch,pages->second.size());
                const std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>> members(pages->second.begin()+first,pages->second.begin()+last);
                const auto count=std::count_if(members.begin(),members.end(),[](const auto& page){return bool(page);});
                auto& stats=result.terrainStats;
                stats.pages+=count;
                if(!count)continue;
                const Impl::Key key{id,first+1};
                std::optional<Batch> batch;
                const Batch* oldBatch=nullptr;
                if(reuse) {
                    const auto old=reuse->impl_->batches.find(key);
                    if(old!=reuse->impl_->batches.end()&&old->second.arena)oldBatch=&old->second;
                    if(oldBatch&&oldBatch->arena->terrainLod==terrainLod&&oldBatch->pages==members&&
                       oldBatch->allocatedBytes<=budgetBytes-stats.activeBytes) {
                        batch=*oldBatch;
                        ++stats.reusedGroups;
                        result.reusedTerrainPages+=count;
                    }
                }
                if(!batch&&budgetBytes>stats.activeBytes) {
                    try {
                        batch=makeTerrainBatch(device,*result.pipeline,members,viewId,result.budget,budgetBytes,
                            budgetBytes-stats.activeBytes,oldBatch,terrainLod);
                    } catch(const vsg::Exception& e) {
                        if(e.result!=VK_ERROR_OUT_OF_DEVICE_MEMORY&&e.result!=VK_ERROR_OUT_OF_HOST_MEMORY)throw;
                    }
                    if(batch) {
                        result.newBatches->addChild(batch->compute);
                        ++stats.rebuiltGroups;
                        stats.uploadBytes+=batch->uploadBytes;
                        stats.uploadedPages+=batch->uploadedPages;
                        result.reusedTerrainPages+=batch->reusedPages;
                        if(oldBatch&&batch->arena==oldBatch->arena)++stats.patchedGroups;
                        else ++stats.allocatedGroups;
                    }
                }
                if(!batch) {
                    for(const auto& page:members)if(page)mounted->addChild(page);
                    stats.fallbackPages+=count;
                    continue;
                }
                stats.activeBytes+=batch->allocatedBytes;
                ++stats.mergedDraws;
                auto* selected=registerBatch(key,std::move(*batch));
                for(size_t i=first;i<last;++i)
                    if(pages->second[i])result.mountedTerrainPages.emplace(Impl::Key{id,i+1},selected->terrainDraw);
                mounted->addChild(selected->terrainDraw);
                clustered=true;
            }
            if(clustered) {
                auto material=vsg::StateGroup::create(*group);
                material->children.front()=mounted;
                replacements.emplace_back(&node,material);
            }
            return;
        }
        auto* batch=prepareBatch({id,0},group->children.front().cast<vsg::VertexIndexDraw>(),std::move(asset),
                                 geometryRevision,terrain);
        if(!batch)return;
        if(batch->material!=group) {
            batch->material=group;
            batch->mounted=vsg::StateGroup::create(*group);
            batch->mounted->children.front()=batch->draw;
        }
        replacements.emplace_back(&node,batch->mounted);
    };
    for(const auto& [id,drawing]:display.drawings) {
        auto& children=display.placements.at(id)->children;
        if((!drawing.externalLighting||terrainPages.find(id)!=terrainPages.end())&&children.size()==1)
            mount(id,children.front(),drawing.source,drawing.geometryRevision,drawing.terrain);
    }
    if(display.contextDrawable)mount({},display.node->children[*display.contextDrawable],nullptr,0,true);
    commands.addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,0,
        vsg::MemoryBarrier::create(VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDEX_READ_BIT)));
    commands.addChild(vsg::BindComputePipeline::create(result.pipeline));
    commands.addChild(dispatches);
    commands.addChild(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,0,
        vsg::MemoryBarrier::create(VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_INDIRECT_COMMAND_READ_BIT|VK_ACCESS_INDEX_READ_BIT)));
    for(auto& [target,replacement]:replacements)*target=std::move(replacement);
    return result.batches.empty()&&result.terrainStats.pages==0?nullptr:output;
}

vsg::ref_ptr<vsg::Group> SurfaceClusterDisplay::commands() const {return impl_->commands;}
vsg::ref_ptr<vsg::Group> SurfaceClusterDisplay::newBatchCommands() const {
    if (impl_->newBatches->children.empty()) return {};
    auto group=vsg::Group::create();
    group->addChild(vsg::BindComputePipeline::create(impl_->pipeline));
    group->addChild(impl_->newBatches);
    return group;
}

void SurfaceClusterDisplay::selectTerrainLod(const VoxelSceneDisplay& display,const vsg::dmat4& chart,
    const vsg::Camera& camera,float errorPixels) {
    if(!impl_->terrainLod)return;
    auto& stats=impl_->terrainStats;
    stats.lodCandidates=stats.coarsePages=0;
    stats.lodSourceTriangles=stats.lodSelectedTriangles=0;
    stats.maxLodErrorPixels=0.;
    const auto extent=camera.getRenderArea().extent;
    const auto projection=camera.projectionMatrix->transform();
    const bool perspective=projection[3][3]==0.&&extent.height&&extent.width;
    const auto focal=.5*std::max(extent.width*std::abs(projection[0][0]),extent.height*std::abs(projection[1][1]));
    const auto worldToCamera=camera.viewMatrix->transform();
    for(auto& [key,batch]:impl_->batches) {
        if(!batch.arena||!batch.arena->terrainLod)continue;
        const auto view=worldToCamera*chart*display.placements.at(key.first)->matrix;
        const vsg::dvec3 rows[]={{view[0][0],view[1][0],view[2][0]},
            {view[0][1],view[1][1],view[2][1]},{view[0][2],view[1][2],view[2][2]}};
        const auto scale=std::max({vsg::length(rows[0]),vsg::length(rows[1]),vsg::length(rows[2])});
        stats.lodSourceTriangles+=batch.geometry->triangles;
        stats.lodSelectedTriangles+=batch.geometry->triangles;
        const uint32_t previous=batch.coarseMask;
        batch.coarseMask=0;
        for(size_t i=0;i<batch.lod.size();++i) {
            const auto& lod=batch.lod[i];
            if(!lod.draw)continue;
            ++stats.lodCandidates;
            const auto centre=view*((lod.bounds.min+lod.bounds.max)*.5);
            const auto half=(lod.bounds.max-lod.bounds.min)*.5;
            const auto radius=[&](size_t axis) {
                const auto& row=rows[axis];
                return std::abs(row.x)*half.x+std::abs(row.y)*half.y+std::abs(row.z)*half.z;
            };
            const double depth=-centre.z-radius(2), movement=lod.error*scale;
            const double extentXY=std::max(std::abs(centre.x)+radius(0),std::abs(centre.y)+radius(1));
            const double error=perspective&&depth>movement?
                focal*movement*(1.+extentXY/depth)/(depth-movement):INFINITY;
            const uint32_t bit=1u<<i;
            const auto limit=errorPixels*((previous&bit)?1.:.8);
            const bool coarse=error<=limit;
            lod.shadow->setSingleChildOn(coarse?1:0);
            if(!coarse)continue;
            batch.coarseMask|=bit;
            ++stats.coarsePages;
            stats.lodSelectedTriangles-=(batch.pages[i]->indexCount-lod.draw->indexCount)/3;
            stats.maxLodErrorPixels=std::max(stats.maxLodErrorPixels,error);
        }
    }
}

vsg::ref_ptr<vsg::VertexIndexDraw> SurfaceClusterDisplay::selectedTerrainLod(const std::string& owner,size_t page) const {
    const auto first=(page/terrainPagesPerBatch)*terrainPagesPerBatch;
    const auto batch=impl_->batches.find({owner,first+1});
    const auto slot=page-first;
    if(batch==impl_->batches.end()||(batch->second.coarseMask&(1u<<slot))==0)return {};
    return batch->second.lod[slot].draw;
}

bool SurfaceClusterDisplay::update(const VoxelSceneDisplay& display,const vsg::dmat4& chart,const vsg::Camera& camera,float errorPixels,uint64_t renderedFrames) {
    const auto projection=camera.projectionMatrix->transform();
    const auto worldToCamera=camera.viewMatrix->transform();
    const auto extent=camera.getRenderArea().extent;
    bool pending=false;
    for(auto& [key,batch]:impl_->batches) {
        const auto& id=key.first;
        const auto view=worldToCamera*(id.empty()?chart:chart*display.placements.at(id)->matrix);
        const auto eye=vsg::inverse(view)*vsg::dvec3{};
        const auto clip=vsg::transpose(projection*view);
        ClusterView data;
        // Allow one raster pixel on each edge for temporal jitter.
        const auto xGuard=clip[3]*(1.+2./std::max(1u,extent.width));
        const auto yGuard=clip[3]*(1.+2./std::max(1u,extent.height));
        const vsg::dvec4 planes[]={xGuard+clip[0],xGuard-clip[0],yGuard+clip[1],yGuard-clip[1],clip[2],clip[3]-clip[2]};
        for(int i=0;i<6;++i) {
            const auto& p=planes[i];const auto length=vsg::length(vsg::dvec3(p.x,p.y,p.z));
            data.planes[i]=length>1e-15?vsg::vec4(p/length):vsg::vec4(0,0,0,p.w>=0?1.f:-1.f);
        }
        const auto forward=vsg::normalize(vsg::dvec3(-view[0][2],-view[1][2],-view[2][2]));
        // Orthographic cameras retain exact surfaces. The depth-dependent
        // screen error calculation is only defined for perspective projection.
        data.eyeAndScale=vsg::vec4(vsg::vec3(eye),float(extent.height*.5*std::abs(projection[1][1])));
        data.forwardAndError=vsg::vec4(vsg::vec3(forward),
            batch.arena?float(batch.coarseMask):projection[3][3]==0.?errorPixels:0.f);
        auto& previous=batch.view->value();
        if(!batch.selectionFrame || std::memcmp(&previous,&data,sizeof(data))!=0) {
            previous=data;
            batch.selectionFrame=renderedFrames;
        }
        // The viewport may throttle a tick. Keep this batch pending until a
        // submission advances the frame serial.
        const bool select=batch.selectionFrame==renderedFrames;
        batch.resetSwitch->setAllChildren(select);
        batch.computeSwitch->setAllChildren(select);
        pending|=select;
    }
    return pending;
}

std::vector<SurfaceClusterDisplay::IndirectDraws> SurfaceClusterDisplay::indirectDraws() const {
    std::vector<IndirectDraws> result;
    for(const auto& [key,batch]:impl_->batches)
        result.push_back({batch.indirect,batch.geometry->clusterCount,batch.geometry->parentCount,
                          batch.geometry->triangles,batch.geometry->lowerTriangles,
                          batch.arena?batch.arena->indexCapacity/3:batch.geometry->indices->data->valueCount()/3,key.second!=0,
                          batch.arena?size_t(std::count_if(batch.pages.begin(),batch.pages.end(),[](const auto& p){return bool(p);})):
                            size_t(key.second!=0)});
    return result;
}

vsg::ref_ptr<vsg::Node> SurfaceClusterDisplay::terrainPageDraw(const std::string& owner,size_t page) const {
    const auto merged=impl_->mountedTerrainPages.find({owner,page+1});
    if(merged!=impl_->mountedTerrainPages.end())return merged->second;
    const auto found=impl_->batches.find({owner,page+1});
    return found==impl_->batches.end()?nullptr:found->second.draw;
}

size_t SurfaceClusterDisplay::reusedTerrainPages() const {return impl_->reusedTerrainPages;}
SurfaceClusterDisplay::TerrainBatchStats SurfaceClusterDisplay::terrainBatchStats() const {
    auto stats=impl_->terrainStats;
    std::lock_guard<std::mutex> lock(impl_->budget->mutex);
    stats.liveBytes=impl_->budget->live;
    stats.peakBytes=impl_->budget->peak;
    return stats;
}
}
