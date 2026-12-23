#pragma once

#include <vsgraysim/earth/VoxelScene.h>

namespace vsgraysim::earth {

// Private run publication. Each manifest references immutable components and
// can be opened without earlier manifests. Durable checkpoints use the existing
// self-contained format.
class VoxelLiveArchiveWriter {
public:
    explicit VoxelLiveArchiveWriter(std::string directory);
    ~VoxelLiveArchiveWriter();
    std::string publish(VoxelSceneSnapshotPtr);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class VoxelLiveArchiveReader {
public:
    // Aggregate for a terrain plus its independently budgeted structure and vehicle components.
    static constexpr uint64_t revisionBytes = 512ULL * 1024 * 1024;
    static constexpr const char* format = "voxel-live-geometry-v1";
    VoxelLiveArchiveReader();
    ~VoxelLiveArchiveReader();
    VoxelSceneSnapshotPtr read(const nlohmann::json&, const std::string& path, VoxelSceneSnapshotPtr previous);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
