#pragma once

#include <vsgraysim/render/VoxelOpaqueDraw.h>
#include <vsg/commands/Draw.h>
#include <vsg/vk/CommandBuffer.h>
#include <stdexcept>

namespace vsgraysim::render {

// Scene visitors and vertex uploads remain compatible with existing assets.
// The rendering backend consumes the VkBuffer ranges used by voxel batches.
class VsgVoxelIndexedDraw : public vsg::Inherit<vsg::VertexIndexDraw,VsgVoxelIndexedDraw> {
public:
    void record(vsg::CommandBuffer& command) const override {
        if(!indexCount||!instanceCount)return;
        OpaqueIndexedDraw geometry;
        if(!compiledIndexedDraw(geometry,*this,command.deviceID))
            throw std::logic_error("voxel environment draw has unresolved vertex or index buffers");
        recordIndexedDraw(command.vk(),geometry);
    }
};

class VsgVoxelDraw : public vsg::Inherit<vsg::Draw,VsgVoxelDraw> {
public:
    using Inherit::Inherit;
    void record(vsg::CommandBuffer& command) const override {
        vkCmdDraw(command.vk(),vertexCount,instanceCount,firstVertex,firstInstance);
    }
};

}
