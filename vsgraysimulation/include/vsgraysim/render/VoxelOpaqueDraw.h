#pragma once

#include <vsgraysim/render/VoxelDrawRange.h>
#include <vsg/maths/mat4.h>
#include <vsg/commands/BindIndexBuffer.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/VertexIndexDraw.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace vsgraysim::scene_graph { class DrawResources; }

namespace vsgraysim::render {

inline VkBuffer compiledBuffer(const vsg::Buffer* buffer,uint32_t deviceId) {
    return buffer&&deviceId<buffer->sizeVulkanData()?buffer->vk(deviceId):VK_NULL_HANDLE;
}

inline bool compiledVertexBindings(OpaqueIndexedDraw& draw,const vsg::VertexIndexDraw& source,uint32_t deviceId) {
    if(source.arrays.empty()||source.arrays.size()>draw.vertices.size())return false;
    draw.firstBinding=source.firstBinding;
    draw.vertexBindings=uint32_t(source.arrays.size());
    for(size_t i=0;i<source.arrays.size();++i) {
        const auto& array=source.arrays[i];
        if(!array)return false;
        draw.vertices[i]=compiledBuffer(array->buffer.get(),deviceId);
        if(!draw.vertices[i])return false;
        draw.offsets[i]=array->offset;
    }
    return true;
}

inline bool compiledIndexedDraw(OpaqueIndexedDraw& draw,const vsg::VertexIndexDraw& mesh,uint32_t deviceId) {
    if(!mesh.indices||!compiledVertexBindings(draw,mesh,deviceId))return false;
    draw.indices=compiledBuffer(mesh.indices->buffer.get(),deviceId);
    draw.indexOffset=mesh.indices->offset;
    auto indexType=uint32_t(vsg::computeIndexType(mesh.indices->data.get()));
    if(!mesh.indices->data)mesh.getValue("voxelOpaqueIndexType",indexType);
    draw.indexType=VkIndexType(indexType);
    draw.range={mesh.indexCount,mesh.instanceCount,mesh.firstIndex,int32_t(mesh.vertexOffset),mesh.firstInstance};
    return draw.indices&&draw.indexType!=VK_INDEX_TYPE_MAX_ENUM;
}

// Adapter implemented by existing shared arenas that generate their own
// index ranges. Vulkan recording in the opaque pass only consumes ranges.
class OpaqueIndexedSource {
public:
    virtual ~OpaqueIndexedSource()=default;
    virtual bool opaqueGeometry(uint32_t deviceId,const vsg::dmat4& localToClip,
                                std::vector<OpaqueIndexedDraw>& output) const=0;
    virtual bool shadowGeometry(uint32_t,const vsg::dmat4&,std::vector<OpaqueIndexedDraw>&) const { return false; }
};

// Compatibility branch used for compilation, shadows and opaque fallback.
// Only a successfully prepared batch disables this branch in the main view.
class OpaqueLegacyBranch final : public vsg::Inherit<vsg::Group,OpaqueLegacyBranch> {
public:
    explicit OpaqueLegacyBranch(vsg::ref_ptr<vsg::Node> node) { addChild(std::move(node)); }
    using vsg::Group::accept;
    void accept(vsg::RecordTraversal&) const override;
    void submittedElsewhere(uint32_t mainView,bool enabled) { mainView_=mainView; explicit_=enabled; }
    void shadowCastElsewhere(uint32_t view,bool enabled) { shadowView_=view; explicitShadow_=enabled; }
private:
    uint32_t mainView_=0,shadowView_=0;
    bool explicit_=false,explicitShadow_=false;
};

struct VoxelOpaqueObject {
    vsg::dmat4 chartFromLocal;
    vsg::ref_ptr<OpaqueLegacyBranch> branch;
    bool terrain=false;
    std::shared_ptr<const scene_graph::DrawResources> resources;
    uint64_t resourceId=0,resourceVersion=0;
};

struct VoxelOpaqueScene {
    uint64_t revision=0,contentRevision=0,tick=0;
    vsg::dmat4 worldFromChart;
    std::vector<VoxelOpaqueObject> objects;
};

struct VoxelOpaqueStats {
    uint64_t revision=0,contentRevision=0,tick=0;
    uint32_t terrainObjects=0,targetObjects=0,fallbackObjects=0;
    uint32_t draws=0,indirectDraws=0,recordedDraws=0,transparentDraws=0,shadowDraws=0;
};

bool voxelOpaqueDrawsEnabled();
std::shared_ptr<const scene_graph::DrawResources> prepareVoxelDrawResources(
    const vsg::Group&,std::shared_ptr<const scene_graph::DrawResources> reuse={});

}
