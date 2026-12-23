#pragma once
#include "NativeSolidSubdivision.h"
#include <vsgraysim/render/NativeVoxelScene.h>
#include <functional>
#include <span>
#include <vsgraysim/voxel/Pages.h>

namespace vsgraysim::earth::detail {
inline constexpr uint32_t solidEdge=render::NativeSolidPage::edge;
struct SolidGrid {
    explicit SolidGrid(std::array<int,3> size,uint32_t subdivision=1):dimensions(size) {
        for(size_t axis=0;axis<3;++axis) {
            dimensions[axis]*=int(subdivision);
            bricks[axis]=(uint32_t(dimensions[axis])+solidEdge-1)/solidEdge;
        }
    }
    std::array<int,3> dimensions;
    std::array<uint32_t,3> bricks;
    size_t pages()const{return size_t(bricks[0])*bricks[1]*bricks[2];}
    size_t brick(uint32_t x,uint32_t y,uint32_t z)const{return (size_t(z)*bricks[1]+y)*bricks[0]+x;}
    size_t page(std::array<uint32_t,3> at)const{return brick(at[0]/solidEdge,at[1]/solidEdge,at[2]/solidEdge);}
    static size_t cell(std::array<uint32_t,3> at) {
        return (size_t(at[2]%solidEdge)*solidEdge+at[1]%solidEdge)*solidEdge+at[0]%solidEdge;
    }
    std::array<uint32_t,3> xyz(uint32_t owner)const {
        const auto x=uint32_t(dimensions[0]),y=uint32_t(dimensions[1]);
        return {owner%x,owner/x%y,owner/x/y};
    }
    size_t index(uint32_t x,uint32_t y,uint32_t z)const{return (size_t(z)*dimensions[1]+y)*dimensions[0]+x;}
};

struct SolidPaint {
    std::array<double,3> low,high,color;
    double roughness,metalness;
};

// Borrowed for one compilation. The source owns the immutable physical cells,
// atlas bytes and triangle chart. Only rebuilt pages outlive this call.
struct SolidPageSource {
    // Asset baking owns a dense mask. Live scenes borrow the published CPU
    // pages directly, without expanding the volume on each local change.
    struct Mask {
        const std::vector<bool>* dense=nullptr;
        const voxel::Occupancy* pages=nullptr;
        Mask(const std::vector<bool>& v):dense(&v){}
        Mask(const voxel::Occupancy& v):pages(&v){}
        size_t size()const{return pages?pages->size():dense->size();}
        bool operator[](size_t i)const{return pages?(*pages)[i]:(*dense)[i];}
    } occupancy;
    const std::vector<uint8_t>& imagery_rgba;
    const std::vector<uint8_t>& normal_rgba;
    const std::vector<uint8_t>& mr_rgba;
    const std::vector<uint8_t>& emissive_rgba;
    uint32_t imagery_width,imagery_height;
    bool hdrEmission,hasMaterialBlend,hasNormals;
    std::span<const uint32_t> owner;
    std::function<bool(size_t,std::array<SolidSurfaceVertex,3>&)> triangle;
    glm::dvec3 origin;
    double physicalCellSize;
    uint32_t subdivision;
    std::array<float,4> tint;
    bool thin,bakeTexels,requestedFineTexels;
    std::span<const SolidPaint> paint;
    std::array<int,3> parentOffset{};
};

struct SolidPageStats { size_t built=0,reused=0; };
SolidPageStats compileSolidPages(const SolidPageSource&,const SolidGrid& physicalGrid,
    const std::vector<bool>& dirty,const render::NativeSolidInstance* compatiblePrevious,
    render::NativeSolidInstance& result);
}
