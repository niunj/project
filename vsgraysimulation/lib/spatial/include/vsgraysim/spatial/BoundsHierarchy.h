#pragma once

#include <algorithm>
#include <array>
#include <utility>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace vsgraysim::spatial {

struct Bounds3f {
    std::array<float,3> low{},high{};
    bool operator==(const Bounds3f& b) const noexcept {return low==b.low&&high==b.high;}
};

// Full precision CPU reference. Escape links are relative
// node indices. The root's escape link is the end of the whole hierarchy.
struct BoundsNode {
    std::array<float,3> low{};
    uint32_t instance=std::numeric_limits<uint32_t>::max();
    std::array<float,3> high{};
    uint32_t escape=0;
};
static_assert(sizeof(BoundsNode)==8*sizeof(uint32_t));

class BoundsHierarchy {
public:

    static std::size_t nodesFor(std::size_t instances) {
        return instances?2*instances-1:0;
    }

    // Input is ordered by the caller. Refit preserves instance indices and
    // reuses allocation and escape links when the count is unchanged.
    const std::vector<BoundsNode>& refit(const Bounds3f* bounds,std::size_t count) {
        if(!count) {nodes_.clear();return nodes_;}
        if(!bounds||count>std::numeric_limits<uint32_t>::max()/2u)
            throw std::invalid_argument("invalid bounds hierarchy size");
        if(nodes_.size()!=nodesFor(count)) {
            nodes_.clear();
            nodes_.reserve(nodesFor(count));
            build(0,uint32_t(count));
        }
        // The topology is independent of pose. Its in-order leaves are
        // input indices, including coincident surfaces.
        for(std::size_t index=nodes_.size();index-->0;) {
            auto& node=nodes_[index];
            if(node.instance!=branch) {
                node.low=bounds[node.instance].low;
                node.high=bounds[node.instance].high;
                continue;
            }
            const auto& left=nodes_[index+1];
            const auto& right=nodes_[left.escape];
            for(std::size_t axis=0;axis<3;++axis) {
                node.low[axis]=std::min(left.low[axis],right.low[axis]);
                node.high[axis]=std::max(left.high[axis],right.high[axis]);
            }
        }
        return nodes_;
    }

    // Return candidate indices in original order. Exact intersections
    // and material tests remain with the query consumer.
    template<class Visit>
    void queryRay(const std::array<double,3>& origin,const std::array<double,3>& direction,
                  double range,Visit&& visit) const {
        if(!(range>=0.)||direction==std::array<double,3>{})return;
        for(unsigned a=0;a<3;++a)if(!std::isfinite(origin[a])||!std::isfinite(direction[a]))return;
        for(std::size_t i=0;i<nodes_.size();) {
            const auto& n=nodes_[i];
            double nearT=0,farT=range;
            for(unsigned a=0;a<3&&nearT<=farT;++a) {
                if(direction[a]==0) {
                    if(origin[a]<n.low[a]||origin[a]>n.high[a])farT=-1;
                    continue;
                }
                const double lo=(double(n.low[a])-origin[a])/direction[a];
                const double hi=(double(n.high[a])-origin[a])/direction[a];
                nearT=std::max(nearT,std::min(lo,hi));
                farT=std::min(farT,std::max(lo,hi));
            }
            if(nearT>farT) {i=n.escape;continue;}
            if(n.instance!=branch)visit(n.instance,nearT,farT);
            ++i;
        }
    }
private:
    static constexpr uint32_t branch=std::numeric_limits<uint32_t>::max();

    void build(uint32_t first,uint32_t end) {
        const auto index=nodes_.size();
        nodes_.emplace_back();
        if(end-first==1) {
            nodes_[index].instance=first;
        } else {
            const auto middle=first+(end-first)/2;
            build(first,middle);
            build(middle,end);
        }
        nodes_[index].escape=uint32_t(nodes_.size());
    }

    std::vector<BoundsNode> nodes_;
};

}
