#pragma once
#include <vsgraysim/asset_runtime/PageVersion.h>

#include <vsgraysim/render/NativeVoxelScene.h>
#include <bit>
#include <compare>
#include <cstring>
#include <span>

namespace vsgraysim::render::detail {

using ContentKey=asset::PageVersion;

inline ContentKey textureKey(const NativeTexturePage& page) {
    const std::array shape{page.width,page.height,uint32_t(page.encoding),page.maximumMipLevels};
    ContentKey key;
    key.add(std::as_bytes(std::span(shape)));
    key.add(std::as_bytes(std::span(page.rgba)));
    return key;
}

// Pages published by a decoder already have this content identity. Pages
// authored by existing callers use the identical hash on their first lookup.
ContentKey textureKey(const std::shared_ptr<const NativeTexturePage>& page);

}
