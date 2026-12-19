#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vsg/nodes/VertexIndexDraw.h>

namespace vsg { class Device; class Queue; }

namespace vsgraysim::render {

enum class GeometryPageKind : uint8_t { Terrain, TerrainStream, Target, TargetStream, TargetTint };

struct GeometryPageAddress {
    std::string scene;
    std::string object;
    GeometryPageKind kind;
    uint32_t page;
    auto operator<=>(const GeometryPageAddress&) const = default;
};

struct GeometryPageInput {
    GeometryPageAddress address;
    // A new draw for this publication. CPU arrays also serve clustering,
    // collision-independent motion export, and exact cache comparisons.
    vsg::ref_ptr<vsg::VertexIndexDraw> draw;
};

struct GeometryPageUpload {
    uint64_t bytes=0, terrainPages=0, targetPages=0, sharedPages=0;
    uint64_t materialBytes=0;
};

struct GeometryPageUsage {
    uint64_t livePages=0, liveBytes=0, reservedBytes=0, stagingBytes=0;
    uint64_t allocatedPages=0, releasedPages=0, sharedPages=0;
    uint64_t uploadedBytes=0, submissions=0, uploadsInFlight=0;
};

// Immutable pages are shared within a VkDevice and its rendering queue.
// A draw's BufferInfo retains its allocation through the render frame fence.
class VulkanGeometryPagePool {
public:
    static std::shared_ptr<VulkanGeometryPagePool> get(vsg::Device&,vsg::Queue&);
    ~VulkanGeometryPagePool();
    GeometryPageUpload upload(std::span<const GeometryPageInput>);
    void collect();
    GeometryPageUsage usage() const;
    static bool belongsTo(const vsg::VertexIndexDraw&,const GeometryPageAddress&);

private:
    VulkanGeometryPagePool(vsg::Device&,vsg::Queue&);
    struct State;
    std::unique_ptr<State> state_;
};

bool useNativeGeometryPages();

}
