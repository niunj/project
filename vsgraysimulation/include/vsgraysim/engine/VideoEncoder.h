#pragma once
#include <vsgraysim/foundation/DeviceId.h>
#include <cstdint>
#include <cstddef>
#include <memory>
#include <span>
#include <array>
#include <vector>

namespace vsgraysim::engine {
// Render thread only. Every access unit is independently decodable, so a
// latest-frame transport may drop any number of obsolete camera poses.
class IVideoEncoder {
public:
    virtual ~IVideoEncoder()=default;
    // Switch between two registered inputs on one session, after confirmReturn.
    virtual void selectExternal(unsigned slot)=0;
    // Import one dedicated Vulkan storage buffer and the ready/returned
    // semaphores. CUDA takes ownership of each successfully imported FD.
    virtual void bindExternal(std::array<int,3>& fds,uint64_t allocationBytes)=0;
    // Wait only on the isolated encoder process, with a sleeping CUDA event.
    virtual void acquireExternal()=0;
    virtual std::vector<uint8_t> encodeExternal()=0;
    virtual void confirmReturn()=0;
    virtual std::vector<uint8_t> encodeRgba(std::span<const uint8_t> pixels,size_t stride)=0;
};
std::unique_ptr<IVideoEncoder> createNvencAvc(foundation::DeviceId adapter,unsigned width,unsigned height);
}
