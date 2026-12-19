#pragma once

#include "NativeSolidInstanceHierarchy.h"
#include <vsgraysim/render/NativeVoxelScene.h>
#include <cmath>
#include <numeric>

namespace vsgraysim::render::detail {

// Renderer-only broad phase. Indices refer to the current snapshot, never to
// owning page pointers. The first N leaves are surface draws, then solid volumes.
// Keep the original local-space tests for exact LOD, sections and shadow pages.
class NativeVoxelSpatialIndex {
    using Bounds=NativeSolidWorldBounds;
    struct Leaf {
        Bounds local,world;
        NativeMatrix pose{};
        bool initialized=false,valid=false;
        uint64_t changedAt=0;
    };
    std::vector<Leaf> leaves;
    std::vector<uint32_t> order,masks;
    std::vector<Bounds> sorted;
    NativeSolidInstanceHierarchy hierarchy;
    std::span<const NativeSolidHierarchyNode> nodes;
    uint32_t changed=0;
    uint64_t epoch=0;
    std::vector<NativeSolidHierarchyNode> packets;
    bool rebuild=false;

    static bool transform(Leaf& leaf) {
        const auto& m=leaf.pose;
        if(m[3]!=0||m[7]!=0||m[11]!=0||m[15]!=1)return false;
        for(unsigned i=0;i<3;++i) {
            double lo=m[12+i],hi=lo,mag=std::abs(lo);
            for(unsigned j=0;j<3;++j) {
                const double k=m[4*j+i];
                const double a=k*leaf.local.low[j],b=k*leaf.local.high[j];
                lo+=std::min(a,b);
                hi+=std::max(a,b);
                mag+=std::max(std::abs(a),std::abs(b));
            }
            // Preserve room for float rebasing and the original combined
            // clip*pose multiply even for large geocentric translations.
            const double margin=32.*std::numeric_limits<float>::epsilon()*(mag+1.);
            leaf.world.low[i]=float(lo-margin);
            leaf.world.high[i]=float(hi+margin);
            if(!std::isfinite(leaf.world.low[i])||!std::isfinite(leaf.world.high[i]))return false;
        }
        return true;
    }

    void split(size_t first,size_t last) {
        if(last-first<2)return;
        auto bounds=leaves[order[first]].world;
        for(size_t i=first+1;i<last;++i) {
            const auto& child=leaves[order[i]].world;
            for(unsigned a=0;a<3;++a) {
                bounds.low[a]=std::min(bounds.low[a],child.low[a]);
                bounds.high[a]=std::max(bounds.high[a],child.high[a]);
            }
        }
        unsigned axis=0;
        for(unsigned i=1;i<3;++i)
            if(bounds.high[i]-bounds.low[i]>bounds.high[axis]-bounds.low[axis])axis=i;
        const auto centre=[&](uint32_t i) {
            const auto& b=leaves[i].world;
            return std::midpoint(b.low[axis],b.high[axis]);
        };
        const auto middle=first+(last-first)/2;
        std::nth_element(order.begin()+first,order.begin()+middle,order.begin()+last,
            [&](auto i,auto j){return centre(i)<centre(j);});
        split(first,middle);
        split(middle,last);
    }

public:
    void begin(size_t count) {
        changed=0;
        rebuild=count!=leaves.size();
        leaves.resize(count);
        masks.assign(count,0);
    }
    void set(size_t index,const Bounds& bounds,const NativeMatrix& pose) {
        auto& leaf=leaves[index];
        if(leaf.initialized&&leaf.local==bounds&&leaf.pose==pose)return;
        ++changed;
        leaf.changedAt=epoch+1;
        const bool valid=leaf.valid;
        leaf.initialized=true;
        leaf.local=bounds;
        leaf.pose=pose;
        leaf.valid=transform(leaf);
        rebuild|=valid!=leaf.valid;
    }
    uint32_t publish() {
        if(rebuild) {
            order.clear();
            for(uint32_t i=0;i<leaves.size();++i)if(leaves[i].valid)order.push_back(i);
            split(0,order.size());
        }
        if(rebuild||changed) {
            sorted.resize(order.size());
            for(size_t i=0;i<order.size();++i)sorted[i]=leaves[order[i]].world;
            nodes=hierarchy.refit(sorted);
            ++epoch;
            // Each packet is a bounding node followed by up to 64 leaves
            // in BVH order. Preserve snapshot indices on GPU scatter.
            packets.resize(leaves.size()+(leaves.size()+63)/64);
            size_t next=0;
            const auto emit=[&](uint32_t index) {
                const auto& l=leaves[index];
                auto& group=packets[(next/64)*65];
                if(next%64==0)group={l.world.low,0,l.world.high,0};
                if(!l.valid)group.escape=1;
                for(unsigned k=0;k<3;++k) {
                    group.low[k]=std::min(group.low[k],l.world.low[k]);
                    group.high[k]=std::max(group.high[k],l.world.high[k]);
                }
                packets[next+next/64+1]={l.world.low,index,l.world.high,uint32_t(!l.valid)};
                ++next;
            };
            for(auto index:order)emit(index);
            if(next<leaves.size())for(uint32_t i=0;i<leaves.size();++i)if(!leaves[i].valid)emit(i);
        }
        // Projective or unbounded transforms must pass through to narrow phase.
        if(order.size()!=leaves.size())for(size_t i=0;i<leaves.size();++i)
            if(!leaves[i].valid)masks[i]=UINT32_MAX;
        return changed;
    }

    // Only consume fenced results for the exact projection. Newly moved
    // leaves go to narrow phase regardless of the old packet's visibility.
    void applyProjection(std::span<const uint32_t> projected,uint64_t stamp,uint32_t bits) {
        for(size_t i=0;i<leaves.size();++i)
            masks[i]|=i>=projected.size()||leaves[i].changedAt>stamp?bits:((projected[i]>>24)&bits);
    }

    void query(const NativeMatrix& clip,uint32_t bit) {
        // Positive support vertex against each Vulkan half space, reverse Z
        // included. Escape links reject entire subtrees without recursion.
        std::array<std::array<double,4>,6> planes{};
        for(unsigned i=0;i<4;++i) {
            const auto* c=clip.data()+4*i;
            planes[0][i]=double(c[3])+c[0];planes[1][i]=double(c[3])-c[0];
            planes[2][i]=double(c[3])+c[1];planes[3][i]=double(c[3])-c[1];
            planes[4][i]=c[2];planes[5][i]=double(c[3])-c[2];
        }
        for(size_t i=0;i<nodes.size();) {
            const auto& n=nodes[i];
            const auto magnitude=[&](unsigned k){return std::max(std::abs(n.low[k]),std::abs(n.high[k]));};
            const double w=std::abs(double(clip[15]))+std::abs(double(clip[3]))*magnitude(0)+
                std::abs(double(clip[7]))*magnitude(1)+std::abs(double(clip[11]))*magnitude(2);
            bool reject=false;
            for(const auto& p:planes) {
                const double x=p[0]*(p[0]<0?n.low[0]:n.high[0]);
                const double y=p[1]*(p[1]<0?n.low[1]:n.high[1]);
                const double z=p[2]*(p[2]<0?n.low[2]:n.high[2]);
                const double tolerance=2.e-5*(1.+w+std::abs(x)+std::abs(y)+std::abs(z)+std::abs(p[3]));
                if(x+y+z+p[3]<-tolerance){reject=true;break;}
            }
            if(reject){i=n.escape;continue;}
            if(n.instance!=UINT32_MAX)masks[order[n.instance]]|=bit;
            ++i;
        }
    }
    uint64_t generation() const {return epoch;}
    std::span<const NativeSolidHierarchyNode> gpuPackets() const {return packets;}
    uint32_t mask(size_t index) const {return masks[index];}
    uint32_t rejected() const {return uint32_t(std::count(masks.begin(),masks.end(),0u));}
};
}
