#pragma once
#include <vsgraysim/render/NativeVoxelScene.h>
#include <span>

namespace vsgraysim::render {
using MaterialSourcePages=std::array<std::shared_ptr<const NativeTexturePage>,4>;

// Both views share a single upload chain. The coarse view starts at mip one.
struct MaterialMipView {
    std::shared_ptr<const std::vector<uint32_t>> storage;
    uint32_t offset{},width{},height{},levels{};
    NativeTextureEncoding encoding{};
    explicit operator bool()const{return bool(storage);}
    std::span<const uint32_t> texels()const{
        return storage?std::span(*storage).subspan(offset):std::span<const uint32_t>{};
    }
};
struct MaterialMipImages {
    MaterialSourcePages source;
    std::array<MaterialMipView,4> full{},coarse{};
    uint32_t mipLevels=1;
};
// A single-level result references the original pages, without copying them.
MaterialMipImages makeMaterialMipImages(const MaterialSourcePages&,uint32_t chartTexels,bool blended);
}
