#pragma once
#include <vsgraysim/earth/VoxelEquipmentRuntime.h>
namespace vsgraysim::earth { class VoxelLiveArchiveWriter; }
namespace vsgraysim {
// Bounded ordered measurement lanes. Only the world owner publishes products.
class VoxelEquipmentProcess {
public:
    VoxelEquipmentProcess(earth::VoxelScene&,earth::VoxelEquipmentConfig,nlohmann::json,
                          std::string executable,std::string directory,size_t capacity,
                          earth::VoxelLiveArchiveWriter* archive = nullptr, unsigned workers = 1,
                          std::string generation = {}, bool coastal = false);
    ~VoxelEquipmentProcess();
    void beforeTick(const std::string& archive);
    void advanceMeasurements(const std::string& archive);
    bool poll();
    void flush();
    void control(uint32_t id,const std::string& action,const std::string& consumer);
    void idle(const std::string& archive = {});
    nlohmann::json diagnostics() const;
    nlohmann::json takeTimings();
private:
    struct Impl;
    std::vector<std::unique_ptr<Impl>> lanes_;
};
int runVoxelMeasurementWorker(int argc,char** argv);
}
