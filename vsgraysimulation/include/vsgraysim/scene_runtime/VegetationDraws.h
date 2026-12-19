#pragma once
#include <vsgraysim/render/NativeVoxelScene.h>

namespace vsgraysim::render {
// Presentation input from any prepared cover atlas. No terrain I/O or GPU handles.
struct NativePlantCover {
    std::shared_ptr<const NativeTexturePage> vegetation;
    std::array<float,4> vegetationBounds{};
    std::array<float,2> vegetationHeight{};
    std::vector<std::array<float,6>> vegetationPatches;
    std::vector<bool> shrubPatches;
    std::vector<bool> turfPatches;
    bool structuredShrubs=false;
};

// One batch per frame. Geometry templates and turf are bound only on demand.
class NativeVegetationBatch {
public:
    NativeVegetationBatch(NativeVoxelScene& scene,const NativeVoxelView& camera,
                          uint32_t w,uint32_t h):frame(scene),view(camera),width(w),height(h) {
        vegetationGeometry.fill(UINT32_MAX);
    }
    void append(const NativePlantCover&,const std::string& object,uint32_t albedo,
                uint32_t boundary,const std::shared_ptr<const NativeTexturePage>& turf);
private:
    NativeVoxelScene& frame;
    const NativeVoxelView& view;
    uint32_t width,height;
    std::array<uint32_t,7> vegetationGeometry;
    uint32_t turfTexture=UINT32_MAX;
};
}
