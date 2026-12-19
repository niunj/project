#include "NativeShadowPages.h"

#include <algorithm>
#include <cmath>
#include <compare>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace vsgraysim::render {
namespace {

constexpr uint32_t grid=NativeShadowPages::grid;
constexpr uint32_t pageCount=grid*grid;
constexpr auto noSlot=UINT32_MAX;
constexpr double border=double(NativeShadowPages::gutter)/NativeShadowPages::pagePixels;

struct PageKey {
    uint32_t cascade;
    int64_t x,y;
    auto operator<=>(const PageKey&) const=default;
};

struct CasterStamp {
    std::array<uint64_t,4> content;
    NativeMatrix pose;
    NativeVec3 low,high;
    float alphaCutoff,alphaMultiplier;

    bool operator==(const CasterStamp&) const=default;
};

auto casterOrder(const NativeShadowCaster* caster) {
    return std::tie(caster->content,caster->alphaCutoff,caster->alphaMultiplier,
                    caster->bounds.low,caster->bounds.high,caster->bounds.pose);
}

CasterStamp stampOf(const NativeShadowCaster& caster) {
    return {caster.content,caster.bounds.pose,caster.bounds.low,caster.bounds.high,
            caster.alphaCutoff,caster.alphaMultiplier};
}

struct PageContent {
    PageKey key;
    NativeMatrix clip;
    std::vector<CasterStamp> stamps;
};

struct CacheSlot {
    std::shared_ptr<const PageContent> content;
    uint64_t lastUse=0;
};

struct Demand {
    float priority=0.f;
    double furthestDepth=1.; // reverse-Z, lower values are farther from the light
    std::vector<const NativeShadowCaster*> casters;
};

struct PageAddress {
    uint32_t cascade,x,y;
};

PageAddress address(uint32_t index) {return {index/pageCount,index%grid,(index%pageCount)/grid};}

uint32_t index(uint32_t cascade,uint32_t x,uint32_t y) {return cascade*pageCount+y*grid+x;}

std::array<float,2> interval(const NativeMatrix& clip,uint32_t row,const NativeShadowReceiver& bounds) {
    std::array<float,2> output{clip[12+row],clip[12+row]};
    for(size_t axis=0;axis<3;++axis) {
        const auto a=clip[4*axis+row]*bounds.low[axis],b=clip[4*axis+row]*bounds.high[axis];
        output[0]+=std::min(a,b);output[1]+=std::max(a,b);
    }
    return output;
}

// Clip a receiver conservatively in its own coordinates. A terrain tile can
// cross the view while most of its area is behind the camera or beyond this
// cascade. Sending its whole world AABB to the atlas requests shadows there too.
bool restrictBox(NativeShadowReceiver& box,const std::array<double,4>& plane) {
    double best=plane[3];
    for(size_t k=0;k<3;++k)best+=plane[k]*(plane[k]>=0.?box.high[k]:box.low[k]);
    if(best<0.)return false;
    for(size_t k=0;k<3;++k) {
        const auto a=plane[k];
        if(a>0.)box.low[k]=std::max(box.low[k],std::nextafter(float(box.high[k]-best/a),-INFINITY));
        if(a<0.)box.high[k]=std::min(box.high[k],std::nextafter(float(box.low[k]-best/a),INFINITY));
    }
    return true;
}

struct PageRectangle {
    uint32_t x0,y0,x1,y1;
};

// An orthographic projection of a box is a zonotope. In addition to X/Y
// from pageCoverage, its separating axes are perpendicular to its projected
// edges. This avoids submitting a long diagonal terrain strip to every page
// in its (often much larger) enclosing rectangle.
struct CasterFootprint {
    struct Axis {double x,y,centre,reach;};
    std::array<Axis,3> axes{};
    size_t count=0;

    CasterFootprint(const NativeMatrix& clip,const NativeShadowReceiver& bounds) {
        constexpr double scale=.5*grid;
        std::array<double,3> dx{},dy{};
        double cx=scale*(1.+clip[12]),cy=scale*(1.+clip[13]);
        double magnitude=std::abs(cx)+std::abs(cy)+grid;
        for(size_t i=0;i<3;++i) {
            const double mid=(double(bounds.low[i])+bounds.high[i])*.5;
            const double half=(double(bounds.high[i])-bounds.low[i])*.5;
            const double sx=scale*clip[4*i],sy=scale*clip[4*i+1];
            dx[i]=sx*half;dy[i]=sy*half;
            cx+=sx*mid;cy+=sy*mid;
            magnitude+=std::abs(sx*mid)+std::abs(sy*mid)+std::abs(dx[i])+std::abs(dy[i]);
        }
        const double guard=border+1.e-3+16.*std::numeric_limits<float>::epsilon()*magnitude;
        for(size_t i=0;i<3;++i) {
            // Axis-aligned edges are covered by the rectangular broad phase.
            if(dx[i]==0.||dy[i]==0.)continue;
            const double x=-dy[i],y=dx[i];
            double reach=(.5+guard)*(std::abs(x)+std::abs(y));
            for(size_t j=0;j<3;++j)reach+=std::abs(x*dx[j]+y*dy[j]);
            axes[count++]={x,y,x*cx+y*cy,reach};
        }
    }
    bool touches(uint32_t x,uint32_t y) const {
        for(size_t i=0;i<count;++i) {
            const auto& axis=axes[i];
            if(std::abs(axis.x*(x+.5)+axis.y*(y+.5)-axis.centre)>axis.reach)return false;
        }
        return true;
    }
};

std::optional<PageRectangle> pageCoverage(const NativeMatrix& clip,const NativeShadowReceiver& bounds,
    double padding,const NativeDirectionalShadow::ViewSlice* slice=nullptr,double nearM=0.,double farM=0.) {
    constexpr float precisionPad=1.e-4f;
    const auto depth=interval(clip,2,bounds);
    if(depth[1]<-precisionPad||depth[0]>1.f+precisionPad)return {};
    const auto visibleInterval=[&](size_t axis) {
        auto extent=interval(clip,axis,bounds);
        if(!slice)return extent;
        const auto lo=slice->rayLow[axis],hi=slice->rayHigh[axis];
        extent[0]=std::max(extent[0],float(slice->origin[axis]+std::min(lo*nearM,lo*farM))-precisionPad);
        extent[1]=std::min(extent[1],float(slice->origin[axis]+std::max(hi*nearM,hi*farM))+precisionPad);
        return extent;
    };
    const auto horizontal=visibleInterval(0),vertical=visibleInterval(1);
    if(horizontal[1]<horizontal[0]||vertical[1]<vertical[0])return {};
    const auto pages=[](float coordinate){return (.5*double(coordinate)+.5)*grid;};
    const double startX=pages(horizontal[0])-padding,endX=pages(horizontal[1])+padding;
    const double startY=pages(vertical[0])-padding,endY=pages(vertical[1])+padding;
    if(!std::isfinite(startX)||!std::isfinite(endX)||!std::isfinite(startY)||!std::isfinite(endY))
        throw std::invalid_argument("nonfinite native shadow page bounds");
    if(endX<0.||endY<0.||startX>grid||startY>grid)return {};
    const auto cell=[](double x){return uint32_t(std::clamp(std::floor(x),0.,double(grid-1)));};
    return PageRectangle{cell(startX),cell(startY),cell(endX),cell(endY)};
}

PageKey keyFor(const NativeDirectionalShadow& shadow,PageAddress page) {
    const auto& origin=shadow.pageOrigin[page.cascade];
    return {page.cascade,origin[0]+page.x,origin[1]+page.y};
}

VkRect2D atlasRectangle(uint32_t slot) {
    constexpr auto axis=NativeShadowPages::atlasAxis,side=NativeShadowPages::stride;
    return {{int32_t((slot%axis)*side),int32_t((slot/axis)*side)},{side,side}};
}

// Clip a voxel ray draw in atlas pixels. Keep the page viewport and its
// inverse matrix intact. Expansion includes a texel for numerical error.
VkRect2D voxelScissor(const NativeShadowPageDraw& page,const NativeShadowReceiver& bounds) {
    const auto clip=multiplyNativeMatrices(page.clip,bounds.pose);
    const auto span=[&](unsigned axis) {
        const auto limits=interval(clip,axis,bounds);
        constexpr int side=NativeShadowPages::stride;
        const auto pixel=[](float x) {return std::clamp((.5*double(x)+.5)*NativeShadowPages::stride,0.,double(NativeShadowPages::stride));};
        return std::pair{std::max(0,int(std::floor(pixel(limits[0])))-1),
                         std::min(side,int(std::ceil(pixel(limits[1])))+1)};
    };
    const auto [x0,x1]=span(0);
    const auto [y0,y1]=span(1);
    return {{page.rect.offset.x+x0,page.rect.offset.y+y0},{uint32_t(x1-x0),uint32_t(y1-y0)}};
}

bool subTexelMotion(const CasterStamp& previous,const CasterStamp& current,const NativeMatrix& clip,
                    float texelDepth) {
    if(previous==current)return true;
    if(previous.content!=current.content||previous.low!=current.low||previous.high!=current.high||
       previous.alphaCutoff!=current.alphaCutoff||previous.alphaMultiplier!=current.alphaMultiplier)return false;
    constexpr float clipTexel=2.f/NativeShadowPages::stride;
    constexpr float tolerance=.20f;
    NativeMatrix delta;
    for(size_t i=0;i<delta.size();++i)delta[i]=current.pose[i]-previous.pose[i];
    const auto motion=multiplyNativeMatrices(clip,delta);
    for(size_t row=0;row<3;++row) {
        float centre=motion[12+row],radius=0.f;
        for(size_t axis=0;axis<3;++axis) {
            const auto lo=motion[4*axis+row]*current.low[axis];
            const auto hi=motion[4*axis+row]*current.high[axis];
            centre+=(lo+hi)*.5f;
            radius+=std::abs(hi-lo)*.5f;
        }
        // Keep the maximum movement of the same geometry within a
        // fraction of a shadow texel on the plane and in light depth.
        if(std::abs(centre)+radius>tolerance*(row==2?texelDepth:clipTexel))return false;
    }
    return true;
}

}

struct NativeShadowPageState {
    uint64_t serial=0;
    std::array<CacheSlot,NativeShadowPages::capacity> slots;
};

NativeShadowPlan NativeShadowPages::prepare(const NativeDirectionalShadow& shadow,const NativeMatrix& cameraClip,
    std::span<const NativeShadowReceiver> receivers,const std::array<std::span<const NativeShadowCaster>,4>& casters) const {
    if(shadow.pageGrid!=grid)throw std::invalid_argument("native shadow page cache requires a matching virtual grid");
    NativeShadowPlan plan;
    plan.previous_=completed_;
    auto next=completed_?std::make_shared<NativeShadowPageState>(*completed_):std::make_shared<NativeShadowPageState>();
    ++next->serial;
    std::array<Demand,tableEntries> demands;
    for(const auto& receiver:receivers) {
        const auto camera=multiplyNativeMatrices(cameraClip,receiver.pose);
        const auto depth=interval(camera,3,receiver);
        if(depth[1]<=0.f)continue;
        auto visible=receiver;
        bool inView=true;
        for(uint32_t edge=0;edge<4&&inView;++edge) {
            std::array<double,4> plane{};
            for(size_t j=0;j<4;++j)plane[j]=camera[4*j+3]+((edge&1u)?1.:-1.)*camera[4*j+edge/2];
            plane[3]+=.01; // numerical guard in view metres
            inView=restrictBox(visible,plane);
        }
        if(!inView)continue;
        for(uint32_t cascade=0;cascade<shadow.clip.size();++cascade) {
            const float start=cascade?shadow.endsM[cascade-1]*.80f:0.f;
            if(depth[0]>=shadow.endsM[cascade])continue;
            auto slice=visible;
            const std::array<double,4> farPlane{-camera[3],-camera[7],-camera[11],
                double(shadow.endsM[cascade])-camera[15]+.01};
            if(!restrictBox(slice,farPlane))continue;
            // The shader starts the crossfade at 83%. Retain the full
            // coarsest fallback for atlas pressure, but avoid refreshing the
            // two intermediate cascades under an already finer receiver.
            const bool sliceOnly=cascade>0&&cascade+1<shadow.clip.size();
            if(sliceOnly) {
                const std::array<double,4> nearPlane{camera[3],camera[7],camera[11],double(camera[15])-start+.01};
                if(!restrictBox(slice,nearPlane))continue;
            }
            const auto lightClip=multiplyNativeMatrices(shadow.clip[cascade],receiver.pose);
            const auto coverage=pageCoverage(lightClip,slice,1.e-3,&shadow.viewSlices[cascade],
                std::max(sliceOnly?start-.01f:0.f,depth[0]-.01f),std::min(shadow.endsM[cascade],depth[1]+.01f));
            if(!coverage)continue;
            const auto receiverDepth=interval(lightClip,2,slice)[0];
            const bool sliceReceives=depth[1]>=start;
            // Actual receiver slices get priority. Finer or coarser fallback
            // pages compete only after directly requested shadows are mapped.
            const auto basePriority=(sliceReceives?20.f:1.f)+float(shadow.clip.size()-cascade);
            for(uint32_t y=coverage->y0;y<=coverage->y1;++y)for(uint32_t x=coverage->x0;x<=coverage->x1;++x) {
                auto& demand=demands[index(cascade,x,y)];
                demand.furthestDepth=std::min(demand.furthestDepth,double(receiverDepth));
                const float distance=std::hypot(float(x)+.5f-grid*.5f,float(y)+.5f-grid*.5f);
                demand.priority=std::max(demand.priority,basePriority-.1f*distance);
            }
        }
    }
    // Rank each caster once per cascade. A large tile can touch dozens of
    // pages. Sorting on every overlap also copies pose matrices on a cache hit.
    std::vector<const NativeShadowCaster*> ordered;
    for(uint32_t cascade=0;cascade<casters.size();++cascade) {
        ordered.clear();
        for(const auto& caster:casters[cascade])ordered.push_back(&caster);
        std::sort(ordered.begin(),ordered.end(),[](auto a,auto b){return casterOrder(a)<casterOrder(b);});
        ordered.erase(std::unique(ordered.begin(),ordered.end(),[](auto a,auto b){return casterOrder(a)==casterOrder(b);}),ordered.end());
        for(const auto* source:ordered) {
            const auto& caster=*source;
            const auto lightClip=multiplyNativeMatrices(shadow.clip[cascade],caster.bounds.pose);
            const auto coverage=pageCoverage(lightClip,caster.bounds,border+1.e-3);
            if(!coverage)continue;
            const auto nearestDepth=interval(lightClip,2,caster.bounds)[1]+1.e-4;
            std::optional<CasterFootprint> footprint;
            if(coverage->x0!=coverage->x1&&coverage->y0!=coverage->y1)footprint.emplace(lightClip,caster.bounds);
            for(uint32_t y=coverage->y0;y<=coverage->y1;++y)for(uint32_t x=coverage->x0;x<=coverage->x1;++x) {
                auto& demand=demands[index(cascade,x,y)];
                if(demand.priority>0.f&&nearestDepth>=demand.furthestDepth&&(!footprint||footprint->touches(x,y)))
                    demand.casters.push_back(&caster);
            }
        }
    }

    std::map<PageKey,uint32_t> existing;
    for(uint32_t slot=0;slot<next->slots.size();++slot)
        if(const auto& previous=next->slots[slot].content)existing.emplace(previous->key,slot);
    struct Request {uint32_t address,priorSlot;float priority;};
    std::vector<Request> requests;
    for(uint32_t page=0;page<demands.size();++page) {
        const auto& demand=demands[page];
        if(demand.priority<=0.f)continue;
        ++plan.requestedPages;
        if(demand.casters.empty()) {
            ++plan.litPages;
            plan.pageTable[page]=UINT32_MAX;
            continue;
        }
        const auto previous=existing.find(keyFor(shadow,address(page)));
        const auto slot=previous==existing.end()?noSlot:previous->second;
        requests.push_back({page,slot,demand.priority+(slot==noSlot?0.f:.025f)});
    }
    std::stable_sort(requests.begin(),requests.end(),[](const auto& a,const auto& b){return a.priority>b.priority;});
    const auto selected=std::min<size_t>(requests.size(),capacity);
    plan.missingPages=uint32_t(requests.size()-selected);
    std::array<bool,capacity> reserved{};
    // Reserve every selected survivor first. A cache miss can only take a
    // slot that is outside this frame's accepted residency set.
    for(size_t i=0;i<selected;++i)if(requests[i].priorSlot!=noSlot)reserved[requests[i].priorSlot]=true;
    for(size_t i=0;i<selected;++i) {
        const auto& request=requests[i];
        auto slot=request.priorSlot;
        if(slot==noSlot) {
            for(uint32_t candidate=0;candidate<next->slots.size();++candidate)if(!reserved[candidate]&&
                (slot==noSlot||next->slots[candidate].lastUse<next->slots[slot].lastUse))slot=candidate;
            if(slot==noSlot)throw std::logic_error("native shadow cache has no unreserved physical slot");
            if(next->slots[slot].content)++plan.evictedPages;
            reserved[slot]=true;
        }
        const auto virtualPage=address(request.address);
        const auto clip=nativeDirectionalShadowPage(shadow,virtualPage.cascade,virtualPage.x,virtualPage.y,border);
        const auto& sources=demands[request.address].casters;
        auto& entry=next->slots[slot];
        const auto& old=entry.content;
        const float texelDepth=float(shadow.pageSizeM[virtualPage.cascade]/pagePixels)*
            std::hypot(clip[2],clip[6],clip[10]);
        if(request.priorSlot!=noSlot&&old->clip==clip&&
           std::equal(old->stamps.begin(),old->stamps.end(),sources.begin(),sources.end(),
              [&](const auto& cached,const auto* current){return subTexelMotion(cached,stampOf(*current),clip,texelDepth);})) {
            // Reuse compares with the last rasterized pose, so small steps
            // cannot accumulate unbounded divergence.
            ++plan.reusedPages;
        }
        else {
            auto work=NativeShadowPageDraw{virtualPage.cascade,atlasRectangle(slot),clip,{},{}};
            work.casters.reserve(sources.size());
            std::vector<CasterStamp> stamps;
            stamps.reserve(sources.size());
            for(const auto* caster:sources) {
                stamps.push_back(stampOf(*caster));
                if(caster->commandIndex&voxelTag)
                    work.voxelCasters.push_back({caster->commandIndex&~voxelTag,voxelScissor(work,caster->bounds)});
                else work.casters.push_back(caster->commandIndex);
            }
            std::sort(work.casters.begin(),work.casters.end());
            plan.dirtyPages.push_back(std::move(work));
            entry.content=std::make_shared<const PageContent>(PageContent{keyFor(shadow,virtualPage),clip,std::move(stamps)});
        }
        entry.lastUse=next->serial;
        plan.pageTable[request.address]=slot+1;
    }
    plan.next_=std::move(next);
    return plan;
}

void NativeShadowPages::commit(const NativeShadowPlan& plan) {
    if(!plan.next_||plan.previous_!=completed_)throw std::logic_error("stale native shadow page publication");
    completed_=plan.next_;
}

void NativeShadowPages::reset() {completed_=std::make_shared<const NativeShadowPageState>();}

}
