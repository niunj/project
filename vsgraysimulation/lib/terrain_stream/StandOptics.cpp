#include "GroundDetails.h"
#include <vsgraysim/engine/ComputedResources.h>
#include <vsgraysim/asset_runtime/PageVersion.h>
#include <bit>
#include <cmath>

namespace vsgraysim::terrain {
namespace {
constexpr float pitch=32.f,reach=24.f;
using Tile=std::pair<int,int>;
Tile cell(const render::NativeVec3& p){
    return {int(std::floor(p[0]/pitch)),int(std::floor(p[2]/pitch))};
}
}
struct GroundDetails::Stand {
    std::map<Tile,std::vector<size_t>> tiles;
    std::vector<vegetation::CrownVolume> volumes;
};
const render::NativeVec3& GroundDetails::beamDirection(const render::NativeVoxelView& camera) {
    const bool lunar=camera.planetaryBlend==0.f&&camera.moonDirection[1]>0.f&&
        *std::max_element(camera.sunlight.begin(),camera.sunlight.end())==0.f&&
        *std::max_element(camera.moonlight.begin(),camera.moonlight.end())>0.f;
    return lunar?camera.moonDirection:camera.sunDirection;
}
vegetation::CrownTransport GroundDetails::groundOptics(const render::NativeVec3& p)const {
    std::vector<vegetation::CrownVolume> neighbours;
    const auto tile=cell(p);
    if(stand)for(int a=-1;a<=1;++a)for(int b=-1;b<=1;++b){
        auto it=stand->tiles.find({tile.first+a,tile.second+b});
        if(it==stand->tiles.end())continue;
        for(auto i:it->second){
            const auto& n=stand->volumes[i];
            const float x=p[0]-n.center[0],z=p[2]-n.center[2];
            if(n.center[1]+n.radii[1]>=p[1]&&x*x+z*z<=reach*reach)neighbours.push_back(n);
        }
    }
    return vegetation::CrownTransport::bake({p,{},vegetation::Species::Scrub},neighbours);
}
// Both sides of a tile seam sample the same crown footprints. This chart
// belongs to the immutable survey publication, never to the camera.
std::array<float,4> GroundDetails::appendStandChart(render::NativeTexturePage& page)const {
    if(plants.empty())return {};
    constexpr int w=2176,h=1088,pad=8;
    if(page.width!=w||page.height!=4352)throw std::invalid_argument("unexpected stand atlas");
    float x0=plants.front().root[0],x1=x0,z0=plants.front().root[2],z1=z0;
    for(const auto& c:plants) {
        x0=std::min(x0,c.root[0]-c.width);x1=std::max(x1,c.root[0]+c.width);
        z0=std::min(z0,c.root[2]-c.depth);z1=std::max(z1,c.root[2]+c.depth);
    }
    const float sx=(w-2*pad)/std::max(1.f,x1-x0),sz=(h-2*pad)/std::max(1.f,z1-z0);
    const auto begin=page.rgba.size();
    page.height+=h;
    page.rgba.resize(size_t(w)*page.height*4);
    for(const auto& c:plants) {
        const float x=pad+sx*(c.root[0]-x0),z=pad+sz*(c.root[2]-z0);
        const float rx=std::max(1.f,.78f*c.width*sx),rz=std::max(1.f,.78f*c.depth*sz);
        for(int v=std::max(0,int(z-rz));v<std::min(h,int(z+rz)+1);v++)
            for(int u=std::max(0,int(x-rx));u<std::min(w,int(x+rx)+1);u++){
                const float a=(u+.5f-x)/rx,b=(v+.5f-z)/rz,q=a*a+b*b;
                if(q>=1.f)continue;
                const float cover=(1.f-q)*(1.f-q)*(c.shrub?.46f:1.f);
                auto* dst=page.rgba.data()+begin+4*(size_t(v)*w+u);
                const auto add=[&](int lane,float attenuation) {
                    dst[lane]=uint8_t(std::lround(255.f-(255.f-dst[lane])*std::exp(-attenuation*cover)));
                };
                add(0,2.25f); // litter fall
                add(1,c.shrub?.45f:1.6f); // hemispherical enclosure
                if(c.species==vegetation::Species::Pine)add(2,2.f);
                add(3,5.f*std::max(0.f,1.f-5.f*q)); // root collar
            }
    }
    return {sx/w,sz/page.height,(pad-sx*x0)/w,(4352+pad-sz*z0)/page.height};
}
void GroundDetails::resolveOptics(){
    using namespace vegetation;
    auto index=std::make_shared<Stand>();
    auto& tiles=index->tiles;
    auto& volumes=index->volumes;
    for(auto& t:plants){
        const float y=.5f*(t.height-t.base);
        auto& p=t.root;
        tiles[cell(p)].push_back(volumes.size());
        volumes.push_back({{p[0],p[1]+t.base+y,p[2]},{.5f*t.width,y,.5f*t.depth},t.species});
    }
    auto baked=std::make_shared<std::vector<CrownTransport>>(volumes.size());
    static const compute::Registry registry({{"vegetation.crownTransport",1,compute::Scope::Persistent,{}}});
    static_assert(sizeof(CrownTransport)==(2*CrownTransport::levels*CrownTransport::azimuths+1)*sizeof(float));
    for(const auto& [tile,receivers]:tiles){
        // Hash the receiving order and a one-tile halo. Neighbours across a
        // tile boundary contribute even when they are outside the frustum.
        asset::PageVersion key;
        auto add=[&](const auto& v){key.add(std::as_bytes(std::span(&v,1)));};
        add(tile.first);add(tile.second);add(pitch);add(reach);
        for(auto& profile:speciesLibrary)add(profile.material);
        std::vector<size_t> halo;
        for(int x=-1;x<=1;++x)for(int z=-1;z<=1;++z){
            auto it=tiles.find({tile.first+x,tile.second+z});
            if(it==tiles.end())continue;
            add(x);add(z);add(it->second.size());
            for(auto id:it->second){
                const auto& v=volumes[id];
                add(v.center);add(v.radii);add(v.species);
                halo.push_back(id);
            }
        }
        auto plan=registry.plan({"vegetation.crownTransport"},[&](auto&){
            return compute::Stamp{{key.digest,key.second,receivers.size(),CrownTransport::azimuths,
                                   CrownTransport::levels,std::endian::native==std::endian::little}};
        });
        const auto size=receivers.size()*sizeof(CrownTransport);
        auto recipe=sdk::persistentComputation(plan.jobs.back(),"vegetation.crownTransport",{},size);
        auto data=sdk::Resources::shared().reuse(recipe,[&]{
            sdk::Resources::Bytes out(size);
            std::vector<CrownVolume> neighbours;
            size_t offset=0;
            for(auto id:receivers){
                const auto& target=volumes[id];
                neighbours.clear();
                for(auto i:halo)if(i!=id){
                    const auto& n=volumes[i];
                    const float x=target.center[0]-n.center[0],z=target.center[2]-n.center[2];
                    if(n.center[1]+n.radii[1]<target.center[1]||x*x+z*z>reach*reach)continue;
                    neighbours.push_back(n);
                }
                const auto value=CrownTransport::bake(target,neighbours);
                std::memcpy(out.data()+offset,&value,sizeof(value));
                offset+=sizeof(value);
            }
            return out;
        });
        size_t offset=0;
        for(auto id:receivers){
            std::memcpy(&(*baked)[id],data.data()+offset,sizeof(CrownTransport));
            offset+=sizeof(CrownTransport);
        }
    }
    stand=std::move(index);
    optical=std::move(baked);
}
}
