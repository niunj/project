#pragma once
#include <vsgraysim/broker/EquipmentInfo.h>
#include <vsgraysim/broker/SensorFrames.h>
#include <vsgraysim/broker/SonarFrame.h>
#include <vsgraysim/broker/GpuBuffer.h>
#include <memory>
#include <optional>
#include <vector>

namespace vsgraysim::engine {
struct EquipmentStatus {
    std::optional<EquipmentInfo> info;
    bool connected=false, paused=false, powered=false;
};
// Local handles are borrowed only for immediate GPU use, never serialized.
struct Measurement {
    std::shared_ptr<const RadarFrame> radar;
    std::shared_ptr<const IrFrame> ir;
    std::shared_ptr<const VisFrame> vis;
    std::shared_ptr<const SarFrame> sar;
    std::shared_ptr<const SonarFrame> sonar;
    GpuBufferHandle gpu{};
    bool surfaceMismatch=false;
};
class IEquipmentBinding {
public:
    virtual ~IEquipmentBinding()=default;
    virtual bool remote() const=0;
    virtual EquipmentStatus status(bool localPaused) const=0;
    virtual Measurement latest(std::optional<uint64_t> expectedSurface) const=0;
    // Return the last heartbeat before submission. A later heartbeat confirms power.
    virtual uint64_t requestPower(bool on)=0;
};
class IEquipmentData {
public:
    virtual ~IEquipmentData()=default;
    virtual std::vector<EquipmentInfo> discover() const=0;
    virtual std::unique_ptr<IEquipmentBinding> subscribe(uint32_t id,SensorType type)=0;
};
IEquipmentData& equipment();
}
