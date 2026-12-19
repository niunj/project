#pragma once

#include "VoxelOpaqueCommands.h"
#include <vector>

namespace vsgraysim::render {

struct VoxelDrawBatch {
    std::vector<VoxelOpaqueCommand> opaque, transparent;
};

// Bounds are in the owning instance's local frame. An absent bound leaves
// visibility to the geometry provider (e.g. GPU terrain clusters).
struct VoxelPageBound {
    std::array<double,3> center{};
    double radius=-1.;
    bool operator==(const VoxelPageBound&) const = default;
};

bool visibleVoxelPage(const std::array<double,16>& localToClip,const VoxelPageBound&);
double voxelPageCoverage(const std::array<double,16>& localToClip,const std::array<double,3>& localEye,
                         const std::array<double,3>& minimum,const std::array<double,3>& maximum);
void sortVoxelBatches(VoxelDrawBatch&);

}
