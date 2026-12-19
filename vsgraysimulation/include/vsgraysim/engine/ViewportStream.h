#pragma once

#include <cstdint>
#include <cstddef>

namespace vsgraysim::engine::stream {
// Local worker and HTTP adapters share these limits. Protocol v1 carries
// independent access units. No Qt, Vulkan or CUDA handles cross the boundary.
inline constexpr char avcCodec[]="avc1.64002A";
inline constexpr char mediaType[]="application/vnd.voxel.avc-stream";
inline constexpr std::size_t maxViewRequest=2*1024*1024;
inline constexpr std::size_t maxMetadata=65536;
inline constexpr std::size_t maxPayload=4*1024*1024;
inline constexpr std::size_t prefixSize=2*sizeof(std::uint32_t);
inline constexpr std::size_t maxBurstFrames=12;
inline constexpr std::size_t burstByteThreshold=1024*1024;
inline constexpr bool validRecord(std::size_t meta,std::size_t data) {
    return meta&&meta<=maxMetadata&&data&&data<=maxPayload;
}
}
