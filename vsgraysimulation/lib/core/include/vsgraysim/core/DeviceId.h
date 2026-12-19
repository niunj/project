#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace vsgraysim::core {
// Physical adapter UUID shared across API boundaries. A driver pipeline cache
// UUID, process-local VkDevice or CUDA enumeration index is not an adapter ID.
struct DeviceId {
    std::array<std::uint8_t,16> uuid{};
    bool valid() const noexcept {
        return std::any_of(uuid.begin(),uuid.end(),[](auto byte){return byte!=0;});
    }
    bool operator==(const DeviceId& other) const noexcept {return uuid==other.uuid;}
};
}
