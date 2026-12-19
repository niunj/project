#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include <unordered_map>
#include <vsgraysim/render/NativeVoxelScene.h>

namespace vsgraysim::render {

// One mailbox per selection, shared only by its originating view and commands.
// No references to a terrain source or device survive view teardown.
struct NativeEarthDemand {
    // The sidecar is render-only. A changed page or changed chart loses
    // its provenance and is always published through the general path.
    struct Grid {
        std::shared_ptr<const NativeSolidInstance> source;
        std::vector<float> elevations;
        float bottom=0, range=0;
    };
    std::unordered_map<const std::vector<uint32_t>*,std::shared_ptr<const Grid>> grids;
    struct Parameters {
        std::array<float,4> centre;  // north-first UV in hemispheres, cos(lat), height
        std::array<float,4> screen;  // horizontal heading, focal pixels, pixel error
        std::array<uint32_t,4> limits;
        std::array<float,4> detail{}; // west,north,east,south in north-first UV
        std::array<uint32_t,4> budget{}; // speculative slots across the hierarchy
    } parameters;
    static constexpr uint32_t side=16,levels=22;
    static constexpr uint32_t batch=16;
    using Pages=std::array<std::array<uint32_t,4>,batch>;
    using Shortlist=std::array<Pages,levels>;
    // One toroidal 16x16 node window per level. std430 node contains
    // the tile address, parent link and two padded ECEF vectors.
    static constexpr size_t treeBytes=side*side*levels*48;
    static constexpr size_t storageBytes=sizeof(Shortlist)+treeBytes;
    using Mask=std::array<uint32_t,side*side*levels/32>;
    static constexpr size_t queueBytes=3*16+2*levels*4+sizeof(Parameters)+8*16+sizeof(Mask);
    struct Input {
        Mask blocked{};
        std::array<std::array<float,4>,6> planes{};
        std::array<float,4> eye{}; // ECEF and conservative height envelope in metres
        std::array<float,4> motion{}; // shortest arc UV displacement since the preceding selection
    } input;
    enum Decision : uint32_t { Unknown=0, Outside=1, Swept=2, Visible=3, Stop=4, Split=8 };
    struct Output {
        Pages requests{};
        std::array<uint32_t,levels> rebuilt{};
        Mask retained{},interior{};
        // One nibble per tile in physical 2x2 sibling order. Low two
        // bits are mutually exclusive visibility states, high two are LOD.
        std::array<uint32_t,levels*32> groups{};
        std::array<uint32_t,levels*16> branches{}; // visible and split child masks
        uint32_t updatedLevels=0,classifiedLevels=0;
    };
    static_assert(sizeof(Input)==832 && sizeof(Output)==5984 && queueBytes==1136);
    std::array<double,4> anchor{};
    std::array<float,16> clip{};
    std::array<float,3> localEye{};
    std::shared_ptr<const Output> feedback;
    // Hints from a retired GPU working set. Never prolong the CPU lifetime
    // of a terrain page or allow a hint to displace this frame's visible set.
    using TextureHint=std::weak_ptr<const std::vector<uint32_t>>;
    std::vector<TextureHint> retainedColors;

    int offset(uint32_t level,uint32_t x,uint32_t y) const {
        if(!level||level>parameters.limits[0]||level>levels)return -1;
        const int n=1<<level;
        const auto& centre=parameters.centre;
        int dx=int(x)-int(centre[0]*n);
        if(dx < -n)dx+=2*n;
        if(dx >= n)dx-=2*n;
        const int dy=int(y)-int(centre[1]*n);
        constexpr int half=side/2;
        if(dx < -half||dx>=half||dy < -half||dy>=half)return -1;
        return ((int(level)-1)*int(side)+dy+half)*int(side)+dx+half;
    }
    static uint32_t packet(const Output& result,uint32_t layer,uint32_t px,uint32_t py) {
        const uint32_t group=(py&7u)*8+(px&7u);
        return (result.groups[(layer-1)*32+group/2]>>(16*(group&1u)))&65535u;
    }
    // Incomplete groups must never alias the far edge of the torus.
    uint32_t childrenOf(const Output& result,uint32_t level,uint32_t x,uint32_t y) const {
        const int first=offset(level+1,x*2,y*2);
        if(first<0||(first&15)==15||((first>>4)&15)==15)return 0;
        return packet(result,level+1,x,y);
    }
    // Call only for a complete packet. An ordinary frustum/horizon
    // rejection is valid for one camera only, even on a small movement.
    static uint32_t branch(const Output& result,uint32_t level,uint32_t x,uint32_t y,
                           uint32_t packed,bool moved) {
        if(!packed||level>=levels)return 0;
        if(moved&&(packed&~(packed>>1)&0x1111u))return 0;
        const uint32_t parent=(y&7u)*8u+(x&7u);
        return (result.branches[level*16+parent/4]>>(8*(parent&3u)))&255u;
    }
    uint32_t decision(const Output& result,uint32_t level,uint32_t x,uint32_t y) const {
        if(offset(level,x,y)<0)return Unknown;
        const uint32_t child=2*(y&1u)+(x&1u);
        return (packet(result,level,x/2,y/2)>>(4*child))&15u;
    }
    static bool rejected(uint32_t code,bool moved) {
        return (code&3u)==Swept||(!moved&&(code&3u)==Outside);
    }
    void exclude(uint32_t level,uint32_t x,uint32_t y) {
        int i=offset(level,x,y);
        if(i>=0)input.blocked[i/32]|=1u<<(i%32);
    }
    bool marked(const Mask& mask,uint32_t level,uint32_t x,uint32_t y) const {
        const int i=offset(level,x,y);
        return i>=0&&(mask[i/32]&(1u<<(i%32)));
    }
    bool culled(const Output& result,uint32_t level,uint32_t x,uint32_t y,bool moved=false) const {
        return rejected(decision(result,level,x,y),moved);
    }
    std::shared_ptr<const Pages> ready;
};

}
