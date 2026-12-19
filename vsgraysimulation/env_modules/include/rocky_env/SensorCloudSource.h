#pragma once
#include <rocky_env/SensorDispatch.h>
#include <vector>
namespace rockyenv::sensor {
// The publisher owns its images through acquisition and provides the same
// simulation revision for every band. No renderer nodes cross this boundary.
struct SensorCloudSource {
    virtual ~SensorCloudSource()=default;
    virtual std::vector<SensorDispatch::Binding> bindings(const SensorDevicePtr&)=0;
    virtual void prepare(VkCommandBuffer)=0;
};
}
