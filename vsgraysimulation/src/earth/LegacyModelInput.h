#pragma once
#include "VoxelModelVoxelizer.h"
namespace vsg { class Node; }
namespace vsgraysim::earth {
VoxelModel voxelizeMesh(vsg::Node*,const VoxelModelConfig& config={});
}
