#include "VoxelDisplayGlassMap.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <zlib.h>

namespace vsgraysim::earth::detail {
namespace {
uint32_t littleEndian32(const uint8_t* bytes) {
    return uint32_t(bytes[0]) | uint32_t(bytes[1]) << 8 | uint32_t(bytes[2]) << 16 | uint32_t(bytes[3]) << 24;
}
}

VoxelDisplayGlassMap::VoxelDisplayGlassMap(const VoxelDisplayGlassConfig& config)
    : transmission(config.transmission), roughness(config.roughness) {
    if (config.path.empty() || config.materialId == 0 || config.materialId > 65535 ||
        !std::isfinite(transmission) || transmission <= 0.f || transmission > 1.f ||
        !std::isfinite(roughness) || roughness < .04f || roughness > 1.f) {
        throw std::invalid_argument("invalid voxel display glass settings");
    }
    const auto fail = [&] { throw std::runtime_error("invalid MCM2 display glass mask: " + config.path); };
    std::array<uint8_t, 30> header{};
    if (!std::filesystem::is_regular_file(config.path)) fail();
    std::ifstream file(config.path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(header.data()), header.size())) fail();
    // MCM2 v1, two fields per texel in texture row order. The second
    // float is simulation data and is deliberately ignored here.
    if (littleEndian32(header.data()) != 0x324d434d || header[4] != 1 || header[5] != 0 ||
        littleEndian32(header.data()+14) != 2 || littleEndian32(header.data()+18) != 13) fail();
    const uint32_t w = littleEndian32(header.data()+6);
    const uint32_t h = littleEndian32(header.data()+10);
    const uint32_t rawBytes = littleEndian32(header.data()+22);
    const uint32_t zippedBytes = littleEndian32(header.data()+26);
    const uint64_t texels = uint64_t(w) * h;
    if (!w || !h || w > 8192 || h > 8192 || texels > 8'388'608 || rawBytes != texels*8 ||
        !zippedBytes || zippedBytes > compressBound(rawBytes) ||
        std::filesystem::file_size(config.path) != header.size()+zippedBytes) fail();
    std::vector<uint8_t> zipped(zippedBytes), raw(rawBytes);
    if (!file.read(reinterpret_cast<char*>(zipped.data()), zipped.size())) fail();
    uLong sourceLength = zipped.size();
    uLongf length = raw.size();
    if (uncompress2(raw.data(), &length, zipped.data(), &sourceLength) != Z_OK ||
        length != raw.size() || sourceLength != zipped.size()) fail();

    width = int(w);
    height = int(h);
    glass_.resize(texels);
    const auto id = std::bit_cast<uint32_t>(float(config.materialId));
    for (size_t i = 0; i < glass_.size(); ++i)
        glass_[i] = littleEndian32(raw.data()+i*8) == id;
}

bool VoxelDisplayGlassMap::covers(glm::vec2 uv) const {
    if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
    const auto texel = [](double value, int size) {
        return std::clamp(int((value-std::floor(value))*size), 0, size-1);
    };
    const int x = texel(uv.x, width);
    // OBJ samples from the bottom of the texture. MCM rows start at the top.
    const int y = height-1-texel(uv.y, height);
    return glass_[size_t(y)*width+x] != 0;
}

}
