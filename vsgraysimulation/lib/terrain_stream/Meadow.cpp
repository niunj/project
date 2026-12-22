#include "GroundDetails.h"
#include <vsgraysim/terrain_runtime/TerrainRuntime.h>
#include <vsgraysim/vegetation_runtime/GrassBlade.h>
#include <vsgraysim/scene_runtime/ProjectedBounds.h>
#include <algorithm>
#include <cmath>
#include <optional>

namespace vsgraysim::terrain {
namespace {
using namespace render;
struct Random {
    uint32_t seed;
    float next() {
        seed^=seed<<13; seed^=seed>>17; seed^=seed<<5;
        return float(seed>>8)/16777216.f;
    }
};

void clump(NativeGeometryPage& page,const NativeGeometryPage& source,NativeVec3 root,
           float width,float height,float angle,float gx,float gz) {
    auto base=uint32_t(page.vertices.size());
    float c=std::cos(angle),s=std::sin(angle);
    for(auto& vertex:source.vertices) {
        const auto& p=vertex.position;
        const auto& n=vertex.normal;
        float x=width*(c*p[0]-s*p[2]),z=width*(s*p[0]+c*p[2]);
        float t=std::clamp(p[1],0.f,1.f);
        float y=height*p[1]-.009f+(gx*x+gz*z)*(1.f-.7f*t);
        float nx=c*n[0]-s*n[2],ny=n[1]*width/height,nz=s*n[0]+c*n[2];
        float scale=(.5f+.5f*t)/std::max(.001f,std::hypot(nx,ny,nz));
        page.vertices.push_back({{root[0]+x,root[1]+y,root[2]+z},{nx*scale,ny*scale,nz*scale},vertex.uv});
    }
    for(auto i:source.indices)page.indices.push_back(base+i);
}

void filaments(NativeGeometryPage& page,const vegetation::GrassPatch& patch,
               NativeVec3 root,float angle,uint32_t seed,bool middle) {
    Random random{seed|1u};
    const unsigned count=middle?4:12+seed%6;
    for(unsigned k=0;k<count;++k) {
        float a=angle+2.399963f*k+.66f*random.next();
        float radius=.003f+.020f*random.next();
        float dx=radius*std::cos(a),dz=radius*std::sin(a);
        // A splayed basal tier hides the contact line without lifting the ground.
        auto shoot=patch;
        if(!middle&&k%4==0) {
            shoot.length*=.70f;
            shoot.lodging=.69f+.31f*patch.lodging;
            shoot.layAngle=a;
        }
        const auto leaf=vegetation::grassBlade(shoot,a,random.seed);
        for(unsigned i=0;i<=leaf.segments;i++) {
            const auto& [center,edge]=leaf.sections[i];
            const auto index=uint32_t(page.vertices.size());
            // These visual-only pages use the normal stream for the rest
            // lever and the two UV channels for side, maturity and arc length.
            for(float side:{-1.f,1.f}) {
                const float halfSpan=side*(middle?1.32f:1.f);
                NativeVec3 position{root[0]+dx+center[0]+halfSpan*edge[0],
                    root[1]+patch.slopeX*dx+patch.slopeZ*dz+center[1]-.006f,
                    root[2]+dz+center[2]+halfSpan*edge[2]};
                page.vertices.push_back({position,center,{side*(1+leaf.dryness),float(i)/leaf.segments}});
                if(i==leaf.segments)break;
            }
            if(i) {
                page.indices.insert(page.indices.end(),{index-2,index-1,index});
                if(i!=leaf.segments)page.indices.insert(page.indices.end(),{index,index-1,index+1});
            }
        }
    }
}

// Direct-mapped, frame-local cache shared by both detail bands. No
// database I/O on the display thread and no lifetime past the source tile.
struct SupportCache {
    struct Entry {size_t cell;CoverSupport patch;};
    std::array<Entry,256> entries;
    SupportCache(){for(auto& e:entries)e.cell=SIZE_MAX;}
    const CoverSupport& get(const NativeTexturePage& field,std::array<float,2> range,uint32_t i,uint32_t j) {
        const auto id=size_t(j)*field.width+i;
        auto& entry=entries[(i+31*j)%entries.size()];
        if(entry.cell!=id)entry={id,coverSupport(field.rgba,field.width,field.height,i,j,range)};
        return entry.patch;
    }
};

using Patch=std::array<Page,5>;
Patch build(const GroundDetails& plants,const NativePlantCover& tile,const NativeTexturePage& boundary,int x,int z,bool middle,SupportCache& supports) {
    const auto& field=*tile.vegetation;
    const auto& b=tile.vegetationBounds;
    const float dx=(b[2]-b[0])/field.width,dz=(b[3]-b[1])/field.height;
    const auto& h=tile.vegetationHeight;
    if(field.width!=boundary.width||field.height!=boundary.height)return {};
    std::array<std::shared_ptr<NativeGeometryPage>,5> pages;
    // Two-metre cells have half-open ownership. Roots never depend on the
    // camera or on how many terrain pages happened to finish loading.
    Random rng{(uint32_t(x)*978767u^uint32_t(z)*1469317u^(middle?0xc41e237du:0x83d2835du))|1u};
    std::vector<const Crown*> neighbours;
    for(auto& tree:plants.plants)if(!tree.shrub&&std::abs(tree.root[0]-x-1)<tree.width*.6f+1&&
            std::abs(tree.root[2]-z-1)<tree.depth*.6f+1)neighbours.push_back(&tree);
    // Dense low runners fill the gaps under sparse flowering shoots.
    for(bool runners:{false,true}) {
        if((middle&&!runners)||(runners&&!plants.flora[3]))continue;
        const int side=middle?14:runners?35:12;
        for(int row=0;row<side;row++)for(int col=0;col<side;col++) {
            float wx=x+(col+.05f+.9f*rng.next())*2.f/side,wz=z+(row+.05f+.9f*rng.next())*2.f/side;
            float survival=rng.next(),variation=rng.next(),kind=rng.next(),yaw=6.2831853f*rng.next();
            float u=(wx-b[0])/dx,v=(wz-b[1])/dz;
            // The one-sample halo published by terrain_vegetation_cover is
            // shared support for interpolation, never a second owner of roots.
            if(u<1||v<1||u>=field.width-1||v>=field.height-1)continue;
            size_t k=4*(size_t(v)*field.width+size_t(u));
            auto* guard=boundary.rgba.data()+k;
            float clearance=std::min(guard[0],guard[1])*(2.4f/255)-.8f;
            if(clearance<.24f)continue;
            float cover=field.rgba[k+2]/255.f,target=field.rgba[k+3]/51.f;
            if(target>.67f)continue;
            float light=1.f;
            for(auto* t:neighbours) {
                float radius=std::hypot((wx-t->root[0])/t->width,(wz-t->root[2])/t->depth);
                light=std::min(light,std::clamp((radius-.08f)*2.0f,0.f,1.f));
            }
            if(light<.13f)continue;
            bool fern=!runners&&cover>.025f&&light<.86f&&kind<.115f&&clearance>.4f;
            if(!fern&&(target<.025f||survival>std::sqrt(cover)*(.42f+.58f*light)))continue;
            // Species patches vary slowly across the slope, not at every blade.
            float moisture=.46f+.19f*std::sin(.81f*wx+1.6f*wz)+.20f*std::cos(.43f*wz-.53f*wx);
            size_t group=runners?3:fern?2:kind<moisture?1:0;
            if(!plants.flora[group])continue;
            float fu=u-.5f,fv=v-.5f;
            int i=int(fu),j=int(fv);
            const auto& support=supports.get(field,h,i,j);
            const float y=support.height(fu-i,fv-j);
            const auto [gx,gz]=support.gradient(fu-i,fv-j,dx,dz);
            if(gx*gx+gz*gz>1.45f)continue;
            float height=(fern?.14f:std::clamp(target,.085f,.29f))*(.73f+.56f*variation+.22f*moisture);
            float width=std::min(1.5f*(clearance-.12f),fern?.33f:std::clamp(1.61f*height,.17f,.34f));
            if(runners) {
                height=std::clamp(height*.84f,.061f,.135f);
                if(!pages[4])pages[4]=std::make_shared<NativeGeometryPage>();
                auto patch=vegetation::grassPatch(wx,wz,std::min(.025f+1.31f*height,(clearance-.04f)*.68f),light,gx,gz);
                filaments(*pages[4],patch,{wx-x,y,wz-z},yaw,rng.seed,middle);
                // Broad runners form the basal rosette, not the top of the lawn.
                if(!middle&&kind>.25f)continue;
                height*=middle?.91f:.63f;
                width=std::min(middle?.174f:.115f,.055f+.91f*height);
            } else if(!fern) {
                width*=.55f;
                if(variation>.62f)continue;
            }
            const auto& assets=plants.flora[group]->get();
            const auto& asset=assets[(size_t(yaw*97))%assets.size()];
            if(!pages[group])pages[group]=std::make_shared<NativeGeometryPage>();
            clump(*pages[group],*asset.page,{wx-x,y,wz-z},width,height,yaw,gx,gz);
        }
    }
    for(auto& page:pages)if(page) {
        page->sphere=nativePageSphere(*page);
        // Include the swept tip, even on the windward edge of a cell.
        page->sphere[3]+=page==pages[4]?.26f:.14f;
    }
    return {pages[0],pages[1],pages[2],pages[3],pages[4]};
}
}

void MeadowCache::append(const GroundDetails& plants,NativeVoxelScene& frame,const NativeVoxelView& view,
                    const NativePlantCover& tile,const NativeTexturePage& boundary,const std::string& name,
                    unsigned width,unsigned height) {
    if(!plants.flora[0]||!tile.vegetation||tile.vegetation->width<2||tile.vegetation->height<2)return;
    const auto& eye=view.eye;
    const auto& b=tile.vegetationBounds;
    const auto& h=tile.vegetationHeight;
    auto cell=[](float x){return int(std::floor(x/2))*2;};
    std::array<uint32_t,4> charts;
    charts.fill(UINT32_MAX);
    std::optional<SupportCache> supports;
    auto band=[&](Cells& pages,bool middle,float start,float end,int radius) {
        if(eye[1]>h[1]+end||eye[1]<h[0]-end||eye[0]<b[0]-radius||eye[0]>b[2]+radius||
           eye[2]<b[1]-radius||eye[2]>b[3]+radius){pages.clear();return;}
        for(int z=cell(eye[2])-radius;z<=cell(eye[2])+radius;z+=2)
        for(int x=cell(eye[0])-radius;x<=cell(eye[0])+radius;x+=2) {
            if(x+2<=b[0]||z+2<=b[1]||x>=b[2]||z>=b[3])continue;
            if(projectedCoverage({x-.4f,h[0]-.2f,z-.4f},{x+2.4f,h[1]+.7f,z+2.4f},1,
                                 view.viewProjection,width,height).priority<=0)continue;
            if(std::hypot(x+1-eye[0],z+1-eye[2])>end+1.5f)continue;
            auto key=std::pair{x,z};
            auto found=pages.find(key);
            if(found==pages.end()) {
                if(!supports)supports.emplace();
                Patch patch{build(plants,tile,boundary,x,z,middle,*supports),{}};
                // Both blade LODs use the same ground-height texel, even
                // when the individual shoot positions differ.
                if(plants.stand&&std::any_of(patch.pages.begin(),patch.pages.end(),[](auto& p){return bool(p);})){
                    const auto& other=middle?cells:mid;
                    if(auto shared=other.find(key);shared!=other.end())patch.optics=shared->second.optics;
                    if(!patch.optics){
                        const auto& field=*tile.vegetation;
                        int i=std::clamp(int((x+1-b[0])*field.width/(b[2]-b[0])),0,int(field.width)-1);
                        int j=std::clamp(int((z+1-b[1])*field.height/(b[3]-b[1])),0,int(field.height)-1);
                        const auto* pixel=&field.rgba[4*(size_t(j)*field.width+i)];
                        float y=h[0]+(h[1]-h[0])*(256*pixel[0]+pixel[1])/65535.f;
                        patch.optics=std::make_shared<vegetation::CrownTransport>(
                            plants.groundOptics({x+1.f,y+.12f,z+1.f}));
                    }
                }
                found=pages.emplace(key,std::move(patch)).first;
            }
            float sky=1.f,beam=1.f;
            if(const auto& optics=found->second.optics){
                const auto response=optics->sample(GroundDetails::beamDirection(view));
                sky=std::lerp(1.f,optics->sky,.65f);
                beam=std::clamp(response.direct+response.scattered,0.f,1.f);
            }
            for(unsigned g=0;g<found->second.pages.size();g++)if(auto& page=found->second.pages[g]) {
                const auto& s=page->sphere;
                float distance=std::hypot(eye[0]-x-s[0],eye[1]-s[1],eye[2]-z-s[2]);
                if(distance>=end)continue;
                if(g<charts.size()&&charts[g]==UINT32_MAX) {
                    const auto& part=plants.flora[g]->get().front();
                    charts[g]=uint32_t(frame.textures.size());
                    frame.textures.push_back(part.albedo);
                    frame.textures.push_back(part.surface);
                }
                auto& draw=frame.draws.emplace_back();
                draw.object=name+(middle?"/sward/":"/meadow/")+std::to_string(x)+"/"+std::to_string(z)+"/"+std::to_string(g);
                draw.geometry=uint32_t(frame.geometry.size());
                frame.geometry.push_back(page);
                draw.pose[12]=float(x);draw.pose[14]=float(z);
                draw.detail=NativeSurfaceDraw::Detail::Wood;
                const float fade=std::clamp((distance-start)/(end-start),0.f,1.f);
                if(g==4) {
                    draw.surface={sky,beam,fade,0};
                    draw.woodyProfile={-7,0,.87f,1.f};
                    continue;
                }
                draw.texture=charts[g];draw.surfaceTexture=charts[g]+1;
                draw.surface={sky,beam,fade,.38f};
                draw.woodyProfile={-5,0,g==2?.72f:.92f,g==2?.043f:g==3?.023f:.054f};
            }
        }
        std::erase_if(pages,[&](const auto& item){
            return std::abs(item.first.first+1-eye[0])>radius+1||std::abs(item.first.second+1-eye[2])>radius+1;
        });
    };
    band(cells,false,3.8f,6.4f,8);
    if(plants.flora[3])band(mid,true,5.f,14.f,16);
}
}
