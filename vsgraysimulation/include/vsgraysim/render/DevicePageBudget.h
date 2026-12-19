#pragma once

#include <vsg/core/ref_ptr.h>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vsg { class Device; class Object; }

namespace vsgraysim::render {

enum class DevicePageKind : uint8_t { TerrainTexture, TargetGeometry, TargetTexture };

struct DevicePageRequest {
    uint64_t key=0,bytes=0;
    double coverage=0.;
    DevicePageKind kind=DevicePageKind::TerrainTexture;
    bool selected=false;
    uint64_t sharedKey=0;
};

struct DevicePageUsage {
    uint64_t budgetBytes=0,liveBytes=0,peakBytes=0,lightingBytes=0;
    uint64_t terrainBytes=0,geometryBytes=0,viewTerrainBytes=0,viewGeometryBytes=0;
    uint64_t allocations=0,releases=0;
    uint64_t pinnedBytes=0,targetTextureBytes=0,viewTargetTextureBytes=0;
};

/// A viewport's streamable allocations on the same physical-device
/// coordinator as the local lighting results.
class DevicePageBudget {
public:
    explicit DevicePageBudget(vsg::Device&);
    ~DevicePageBudget();
    void select(bool visible,uint32_t priority,std::span<DevicePageRequest>);
    vsg::ref_ptr<vsg::Object> reserve(const DevicePageRequest&);
    std::vector<vsg::ref_ptr<vsg::Object>> reserveGroup(std::span<const DevicePageRequest>);
    vsg::ref_ptr<vsg::Object> reserveResident(DevicePageKind,uint64_t bytes);
    DevicePageUsage usage() const;
    uint64_t newKey();
    uint64_t newSharedKey();
private:
    struct Allocation;
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}
