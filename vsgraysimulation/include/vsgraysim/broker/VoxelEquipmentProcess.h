#pragma once
#include <vsgraysim/earth/VoxelEquipmentRuntime.h>
namespace vsgraysim::earth { class VoxelLiveArchiveWriter; }
namespace vsgraysim {
// One ordered GPU executor per world. Only the world owner publishes products.
class VoxelEquipmentProcess {
public:
    VoxelEquipmentProcess(earth::VoxelScene&,earth::VoxelEquipmentConfig,nlohmann::json,
                          std::string executable,std::string directory,size_t capacity,
                          earth::VoxelLiveArchiveWriter* archive = nullptr);
    ~VoxelEquipmentProcess();
    void beforeTick(const std::string& archive);
    void advanceMeasurements(const std::string& archive);
    bool poll();
    void flush();
    void idle();
    nlohmann::json diagnostics() const;
    nlohmann::json takeTimings();
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
int runVoxelMeasurementWorker(int argc,char** argv);
}
