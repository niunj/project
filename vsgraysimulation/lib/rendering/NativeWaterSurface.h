#pragma once
#include <vsgraysim/water_runtime/Propagation.h>
#include <vsgraysim/render/NativeVoxelScene.h>
#include <cmath>
#include <algorithm>
#include <limits>

namespace vsgraysim::render {
// Sample immutable terrain pages, not the currently selected visual LOD.
// Rebuild only when the shore or the chart changes.
class NativeWaterSurface {
    water::SurfaceSimulation simulation;
    static constexpr int N=water::SurfaceField::side;
    using Point=std::array<float,3>;
    struct Ground {
        std::weak_ptr<const NativeGeometryPage> page;
        NativeMatrix pose;
    };
    std::vector<Ground> pages;
    water::XZ origin{};
    float datum=0,cutoff=0;
    bool valid=false;
    water::SurfaceClock clock{};
    water::XZ slope{};
    std::array<double,4> anchor{};
    // Only terrain that can cover a chart sample can invalidate the bottom.
    // Project the page sphere with each pose row (including shear / scale).
    // Missing bounds take the original full rasterization path.
    static bool overlaps(const NativeGeometryPage& page,const NativeMatrix& m,water::XZ lower) {
        const auto& b=page.sphere;
        if(!(b[3]>=0.f))return true;
        for(int i=0;i<2;++i) {
            const int k=2*i;
            const float center=m[12+k]+b[0]*m[k]+b[1]*m[4+k]+b[2]*m[8+k]-lower[i];
            const float radius=b[3]*std::sqrt(m[k]*m[k]+m[4+k]*m[4+k]+m[8+k]*m[8+k]);
            // Allow for a rounded sphere and chart edges at metre spacing.
            if(center < -radius-1.f||center > N+radius)return false;
        }
        return true;
    }
    static void triangle(std::vector<float>& depth,Point a,Point b,Point c) {
        float det=(b[0]-a[0])*(c[2]-a[2])-(c[0]-a[0])*(b[2]-a[2]);
        if(std::abs(det)<1.e-6f)return;
        auto minAt=[&](int k){return int(std::ceil(std::clamp(std::min({a[k],b[k],c[k]}),0.f,float(N))));};
        auto maxAt=[&](int k){return int(std::floor(std::clamp(std::max({a[k],b[k],c[k]}),-1.f,float(N-1))));};
        int x0=minAt(0),x1=maxAt(0),z0=minAt(2),z1=maxAt(2);
        for(int z=z0;z<=z1;++z)for(int x=x0;x<=x1;++x) {
            float u=((x-a[0])*(c[2]-a[2])-(z-a[2])*(c[0]-a[0]))/det;
            float v=((z-a[2])*(b[0]-a[0])-(x-a[0])*(b[2]-a[2]))/det;
            if(u<-.0001f||v<-.0001f||u+v>1.0001f)continue;
            float d=a[1]+u*(b[1]-a[1])+v*(c[1]-a[1]);
            depth[z*N+x]=std::min(depth[z*N+x],d);
        }
    }
public:
    const water::SurfaceClock& timing() const {return clock;}
    void update(water::SurfaceField& out,const NativeVoxelScene& scene,const NativeVoxelView& view,const water::State& state) {
        const auto& o=*scene.ocean;
        const auto& clip=view.viewProjection;
        float distance=std::clamp((view.eye[1]-o.meanHeightM)/std::max(.05f,-clip[7]),0.f,38.f);
        auto snap=[](float x){return std::round(x/16)*16-N/2;};
        water::XZ lower{snap(view.eye[0]+clip[3]*distance),snap(view.eye[2]+clip[11]*distance)};
        // From an elevated camera a visible bow may be well outside the
        // near-eye chart. Focus on the closest projected moving bow, with
        // a 16 m world snap so motion reuses the overlapping cells.
        if(view.eye[1]-o.meanHeightM>20&&view.eye[1]-o.meanHeightM<300) {
            float best=1.5f;
            for(const auto& hull:o.hulls) {
                const auto [vx,vz]=hull.velocity;
                float speed=std::hypot(vx,vz);
                if(speed<.25f)continue;
                const float x=hull.center[0]+vx/speed*.44f*hull.length;
                const float z=hull.center[1]+vz/speed*.44f*hull.length;
                auto project=[&](int i){return clip[i]*x+clip[i+4]*o.meanHeightM+clip[i+8]*z+clip[i+12];};
                const float w=project(3);
                if(w<1||w>475)continue;
                float u=project(0)/w,v=project(1)/w;
                if(std::max(std::abs(u),std::abs(v))>1.f)continue;
                float score=std::hypot(u,v)+w*.00025f;
                if(score<best){best=score;lower={snap(x),snap(z)};}
            }
        }
        if(anchor!=scene.anchor){simulation={};anchor=scene.anchor;valid=false;}
        bool dirty=!valid||slope!=o.meanSlope||lower!=origin||datum!=o.meanHeightM||cutoff!=view.estimatedShoreFloorCutoffM;
        size_t index=0;
        if(view.eye[1]-o.meanHeightM<300)for(auto& d:scene.draws)if(d.terrain&&!d.transparent) {
            if(!overlaps(*scene.geometry[d.geometry],d.pose,lower))continue;
            if(index>=pages.size()||pages[index].page.lock()!=scene.geometry[d.geometry]||pages[index].pose!=d.pose)dirty=true;
            ++index;
        }
        if(dirty||index!=pages.size()) {
            origin=lower;datum=o.meanHeightM;cutoff=view.estimatedShoreFloorCutoffM;
            pages.clear();valid=true;
            std::vector<float> depth(N*N,std::numeric_limits<float>::infinity());
            if(index)for(auto& d:scene.draws)if(d.terrain&&!d.transparent) {
                const auto& p=scene.geometry[d.geometry];const auto& m=d.pose;
                if(!overlaps(*p,m,lower))continue;
                pages.push_back({p,m});
                auto project=[&](uint32_t i){
                    auto [x,y,z]=p->vertices[i].position;
                    auto at=[&](int k){return m[12+k]+x*m[k]+y*m[4+k]+z*m[8+k];};
                    return Point{at(0)-lower[0],datum+o.meanSlope[0]*at(0)+o.meanSlope[1]*at(2)-at(1),at(2)-lower[1]};
                };
                auto& ids=p->indices;
                for(size_t i=2;i<ids.size();i+=3)triangle(depth,project(ids[i-2]),project(ids[i-1]),project(ids[i]));
            }
            simulation.setBottom(origin,depth,cutoff);
            slope=o.meanSlope;
            ++clock.bottomVersion;
        }
        std::vector<water::Swell> waves;
        for(auto& w:o.waves)waves.push_back({w.amplitudeM*state.amplitudeScale(w.waveNumber),w.waveNumber,w.east,w.south,
            w.angularFrequency+w.waveNumber*(w.east*(state.flow[0]-o.currentMps[0])+w.south*(state.flow[1]-o.currentMps[1])),w.phase});
        simulation.advance(out,scene.timeSeconds,datum,waves,o.hulls,{state.flow[0],state.flow[1]},state.optics[1],
                           water::SurfaceOutput::GpuInput);
        clock.active=out.counts[0]!=0;
        clock.seconds=scene.timeSeconds;clock.origin=origin;clock.anchor=anchor;
        clock.omega.fill(0);
        for(size_t i=0;i<waves.size();++i)clock.omega[i]=float(waves[i].omega);
    }
};
}
