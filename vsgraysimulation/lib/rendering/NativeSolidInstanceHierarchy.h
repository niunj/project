#pragma once
#include <vsgraysim/spatial/BoundsHierarchy.h>
#include <bit>
#include <span>

namespace vsgraysim::render::detail {
using NativeSolidWorldBounds=spatial::Bounds3f;
using NativeSolidHierarchyNode=spatial::BoundsNode;

class NativeSolidInstanceHierarchy {
    spatial::BoundsHierarchy index_;
    std::vector<uint32_t> packed_;
    static constexpr uint32_t branch=std::numeric_limits<uint32_t>::max();
public:
    static constexpr std::size_t minimumInstances=8;
    static std::size_t nodesFor(std::size_t n) {return spatial::BoundsHierarchy::nodesFor(n);}
    std::span<const NativeSolidHierarchyNode> refit(std::span<const NativeSolidWorldBounds> bounds) {
        return index_.refit(bounds.data(),bounds.size());
    }

    // GPU directory: origin.xyz, count, quantum.xyz, reserved, then four
    // words per threaded node. Leaves fall through, so only branches need
    // explicit escape links. Never quantize the actual voxel tests.
    static size_t packedWords(size_t count) {return count?8+4*nodesFor(count):0;}
    std::span<const uint32_t> pack(std::span<const NativeSolidWorldBounds> bounds) {
        const auto nodes=refit(bounds);
        if(nodes.empty()||nodes.size()>=0x80000000u)return {};
        packed_.resize(packedWords(bounds.size()));
        packed_[3]=uint32_t(nodes.size());
        for(unsigned a=0;a<3;++a) {
            const float origin=nodes[0].low[a];
            const float step=float(std::max(1.e-12,(double(nodes[0].high[a])-origin)/65535.));
            if(!std::isfinite(step)||!std::isfinite(origin))return {};
            packed_[a]=std::bit_cast<uint32_t>(origin);
            packed_[4+a]=std::bit_cast<uint32_t>(step);
            for(size_t i=0;i<nodes.size();++i) {
                const auto& n=nodes[i];
                const auto lo=std::floor((double(n.low[a])-origin)/step);
                const auto hi=std::ceil((double(n.high[a])-origin)/step);
                if(!std::isfinite(lo)||!std::isfinite(hi))return {};
                packed_[8+4*i+a]=uint32_t(std::clamp(lo,0.,65535.))|
                    (uint32_t(std::clamp(hi,0.,65535.))<<16);
            }
        }
        for(size_t i=0;i<nodes.size();++i)
            packed_[11+4*i]=nodes[i].instance==branch?(0x80000000u|nodes[i].escape):nodes[i].instance;
        return packed_;
    }

};
}
