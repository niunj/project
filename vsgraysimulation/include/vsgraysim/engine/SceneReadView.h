#pragma once
#include <vsgraysim/earth/VoxelLiveArchive.h>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <nlohmann/json.hpp>

namespace vsgraysim {
// A cache of published geometry plus exact source transforms. Loading a
// checkpoint decodes existing geometry; this consumer never advances physics.
class VoxelSceneReadView {
public:
    using Projection=earth::VoxelSceneSnapshotPtr (*)(earth::VoxelLiveArchiveReader&,
        const nlohmann::json&,const std::string&,earth::VoxelSceneSnapshotPtr);
    explicit VoxelSceneReadView(Projection projection=nullptr):projection_(projection){}
    earth::VoxelSceneSnapshotPtr update(const nlohmann::json& descriptor);
private:
    Projection projection_;
    std::shared_ptr<const render::PublishedCloudVolume> cloud_;
    std::string archivePath_;
    earth::VoxelSceneSnapshotPtr geometry_;
    earth::VoxelLiveArchiveReader liveArchive_;
};

// One bounded latest-value mailbox, not one thread/task per heartbeat. CPU
// checkpoint decoding happens here; callers bind GPU drawables on the UI thread.
class AsyncVoxelSceneReadView {
public:
    AsyncVoxelSceneReadView();
    ~AsyncVoxelSceneReadView();
    void submit(const nlohmann::json&);
    earth::VoxelSceneSnapshotPtr take(nlohmann::json* presentation=nullptr,nlohmann::json* equipmentVisuals=nullptr);
    std::string error() const;
private:
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    nlohmann::json resultPresentation_,resultEquipmentVisuals_;
    nlohmann::json pending_,requested_=nlohmann::json::object();
    earth::VoxelSceneSnapshotPtr result_;
    std::string error_;
    bool stop_=false;
    std::thread worker_;
};
}
